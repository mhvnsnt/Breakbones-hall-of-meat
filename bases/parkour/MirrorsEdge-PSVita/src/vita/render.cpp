#include "core/vfs.h"
#include "vita/render.h"
#include "vita/texture_layout.h"
#include "vita/pre_pool.h"
#ifdef ME_AUTO_PLAYER
#include "automation/present.h"
#endif
#include "core/vita_paths.h"
#include "vita/scene_batch.h"
#include "vita/decal.h"
#include "vita/gpu_small.h"
#include "vita/light_storage.h"
#include "core/me_beam.h"
#include "core/me_waves.h"
#ifdef ME_VITA
#include "vita/me_film_gxm.h"
#include "vita/me_hud_gxm.h"
#include "core/me_texts.h"
#include "vita/me_ui_gxm.h"
#include "vita/scene_texture_stream.h"
#include "vita/texture_pack.h"
#include <tuple>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>

#include <malloc.h>
#include <psp2/display.h>
#include <psp2/io/dirent.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>

#include "core/gxm_swizzle.h"
#include "core/test_switch.h"
#include "core/texture.h"
#include "core/thread_layout.h"

namespace amr {
namespace vita {
namespace {

constexpr int kVertexStride = 24;       // SceneVertex, and the UI vertex copy
static_assert(offsetof(AliceDrawVertex, nx) == 16 && offsetof(AliceDrawVertex, ny) == 17 &&
              offsetof(AliceDrawVertex, nz) == 18 && sizeof(AliceDrawVertex) == kVertexStride);

// Of the stencil: where a body is, and where a shadow may fall.
constexpr unsigned kBodyBit = 0x80, kShadowBit = 1;
constexpr size_t kShadowTriangles = 1000;

// The light of everybody whom no light of the levels reaches: Faith's own arms, and all without level_light.flag.
// One constant RGB term and one shared first-order direction. Fold the warm sun's mean into the cool sky/roof hemisphere
// average, and combine the oblique sun with the upward sky gradient.
constexpr CharacterLight kRooftopLight{
    {(.76f + .38f) * .5f + .15f, (.82f + .44f) * .5f + .125f, (.89f + .51f) * .5f + .075f},
    {.48f, -.36f, .80f}, .28f};

// Bound both extrema of the shader's wrapped dot product for every normal.
static_assert([] {
    const auto& l = kRooftopLight;
    const auto& d = l.direction;
    const float len2 = d[0]*d[0] + d[1]*d[1] + d[2]*d[2];
    for (float a : l.ambient)
        if (!(a * (1.f - l.strength) > .5f && a * (1.f + l.strength) < 1.f)) return false;
    return len2 > .999f && len2 < 1.001f && d[2] > 0 && l.strength > 0;
}());
constexpr int kMaxUiQuads = 512;
constexpr size_t kPatcherBufferBytes = 128 * 1024;  // 118 programs and more: the particles come last
constexpr size_t kPatcherVertexUsseBytes = 64 * 1024;
constexpr size_t kPatcherFragmentUsseBytes = 128 * 1024;
constexpr float kSkyR = 0.12f, kSkyG = 0.14f, kSkyB = 0.10f;
constexpr float kPi = 3.14159265358979323846f;

struct DisplayData {
    void* address;
    bool vsync;
    unsigned frame, buffer;
    PresentTiming* timing;
    bool cadence = false;
    unsigned vsync_interval = 1;
    DeviceRecord::Shown device{};
};

void display_callback(const void* callback_data) {
    const DisplayData* data = static_cast<const DisplayData*>(callback_data);
    // GXM owns this thread and starts it on a core of its choice.
    static int placed = 0;
    const int self = sceKernelGetThreadId();
    if (placed != self) { placed = self; adopt_thread(ThreadRole::Display); }
    SceDisplayFrameBuf framebuffer{};
    framebuffer.size = sizeof framebuffer;
    framebuffer.base = data->address;
    framebuffer.pitch = 960;
    framebuffer.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    framebuffer.width = 960;
    framebuffer.height = 544;
    // NEXTFRAME schedules a flip; it does not block. Wait relative to that
    // framebuffer update, including when this callback runs inside vblank.
    const int set_rc = sceDisplaySetFrameBuf(&framebuffer, data->vsync ?
        SCE_DISPLAY_SETBUF_NEXTFRAME : SCE_DISPLAY_SETBUF_IMMEDIATE);
    const int wait_rc = (set_rc == 0 && data->vsync)
        ? (data->vsync_interval > 1 ? sceDisplayWaitSetFrameBufMulti(data->vsync_interval)
                                    : sceDisplayWaitSetFrameBuf())
        : 0;
    // The picture is on the screen and the GPU has done with it. This thread owns it until it returns.
    if (data->device.record && !set_rc) {
        const auto now = sceKernelGetProcessTimeWide();
        data->device.record->present(data->device, uint32_t(now / 1000), data->address, 960, 960, 544);
        data->device.record->spent(uint32_t(sceKernelGetProcessTimeWide() - now));
    }
#ifdef ME_AUTO_PLAYER
    if (!set_rc && !wait_rc) route_present(unsigned(sceKernelGetProcessTimeWide()));
#endif
    if (data->timing) {
        const unsigned vcount = unsigned(sceDisplayGetVcount());
        const auto us = data->cadence ? sceKernelGetProcessTimeWide() : 0;
        data->timing->record(data->frame, data->buffer, vcount, data->vsync, set_rc, wait_rc, us);
    }
}

// IEEE half bits for a float; the scene file stores UVs as half floats and the
// GXM F16 attribute stream takes the same representation.
uint16_t half_bits(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof x);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = int32_t((x >> 23) & 0xff) - 127;
    uint32_t mant = x & 0x7fffffu;
    if (exp > 15) return uint16_t(sign | 0x7c00u);          // overflow
    if (exp < -24) return uint16_t(sign);                    // underflow
    if (exp < -14) {
        // Subnormal: shift the implicit bit in and round to the 10-bit field.
        mant |= 0x800000u;
        const int shift = -14 - exp;
        uint32_t h = mant >> (13 + shift);
        if ((mant >> (12 + shift)) & 1u) ++h;
        return uint16_t(sign | h);
    }
    uint32_t h = (uint32_t(exp + 15) << 10) | (mant >> 13);
    if ((mant >> 12) & 1u) ++h;
    return uint16_t(sign | h);
}

void* patcher_host_alloc(void* user_data, unsigned int size) {
    (void)user_data;
    return std::malloc(size);
}

void patcher_host_free(void* user_data, void* mem) {
    (void)user_data;
    std::free(mem);
}

uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }


// 5x7 pixel font for the debug overlay. One byte per row, low five bits are
// the columns left to right. ASCII 32..90 is stored; lower case is folded to
// upper case by the caller.
struct Glyph {
    uint8_t rows[7];
};

const Glyph kGlyphs[] = {
    {{0, 0, 0, 0, 0, 0, 0}},                             // space
    {{0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},        // !
    {{0, 0, 0, 0, 0, 0, 0}},                             // " (unused)
    {{0, 0, 0, 0, 0, 0, 0}},                             // # (unused)
    {{0, 0, 0, 0, 0, 0, 0}}, {{0, 0, 0, 0, 0, 0, 0}}, {{0, 0, 0, 0, 0, 0, 0}},
    {{0, 0, 0, 0, 0, 0, 0}}, {{0, 0, 0, 0, 0, 0, 0}}, {{0, 0, 0, 0, 0, 0, 0}},
    {{0, 0, 0, 0, 0, 0, 0}},                             // * unused
    {{0, 0, 0, 0, 0, 0, 0}},                             // + unused
    {{0, 0, 0, 0, 0, 0, 0}},                             // , unused
    {{0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},        // -
    {{0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},        // .
    {{0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},        // /
    {{0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},        // 0
    {{0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},        // 1
    {{0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},        // 2
    {{0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},        // 3
    {{0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},        // 4
    {{0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},        // 5
    {{0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},        // 6
    {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},        // 7
    {{0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},        // 8
    {{0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},        // 9
    {{0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},        // :
    {{0, 0, 0, 0, 0, 0, 0}},                             // ; unused
    {{0, 0, 0, 0, 0, 0, 0}},                             // < unused
    {{0, 0, 0, 0, 0, 0, 0}},                             // = unused
    {{0, 0, 0, 0, 0, 0, 0}},                             // > unused
    {{0, 0, 0, 0, 0, 0, 0}},                             // ? unused
    {{0, 0, 0, 0, 0, 0, 0}},                             // @ unused
    {{0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},        // A
    {{0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},        // B
    {{0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},        // C
    {{0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},        // D
    {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},        // E
    {{0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},        // F
    {{0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},        // G
    {{0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},        // H
    {{0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},        // I
    {{0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},        // J
    {{0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},        // K
    {{0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},        // L
    {{0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},        // M
    {{0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},        // N
    {{0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},        // O
    {{0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},        // P
    {{0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},        // Q
    {{0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},        // R
    {{0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},        // S
    {{0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},        // T
    {{0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},        // U
    {{0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},        // V
    {{0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},        // W
    {{0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},        // X
    {{0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},        // Y
    {{0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},        // Z
};

constexpr int kGlyphFirst = 32;
constexpr int kGlyphLast = 90;
constexpr int kBannerCell = '"';  // these cells have no sign of their own and hold kMeBannerLetters
constexpr int kAtlasCols = 16;
constexpr int kAtlasRows = 4;
constexpr int kAtlasW = kAtlasCols * 8;
constexpr int kAtlasH = kAtlasRows * 8;

struct UiVertex {
    float x, y, z;
    uint16_t u, v;
    uint8_t nx, ny, nz, reserved;
    uint16_t u2, v2;
};
static_assert(sizeof(UiVertex) == 24, "UI vertex shares the scene vertex layout");

SceGxmTextureFormat vtex_format(uint8_t format, bool* known) {
    *known = true;
    switch (format) {
        case 1: return SCE_GXM_TEXTURE_FORMAT_UBC1;
        case 2: return SCE_GXM_TEXTURE_FORMAT_UBC2;
        case 3: return SCE_GXM_TEXTURE_FORMAT_UBC3;
        // A8R8G8B8 in the container is the 32-bit word ARGB (memory A,R,G,B):
        // the GXM format with the same byte order is named BGRA.
        case 4: return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_BGRA;
        // B8G8R8A8 is the word ABGR (memory B,G,R,A), GXM's ARGB alias.
        case 5: return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB;
        case 6: return SCE_GXM_TEXTURE_FORMAT_L8;
        case 7: return SCE_GXM_TEXTURE_FORMAT_F16F16F16F16_ABGR;
        case 8: return SCE_GXM_TEXTURE_FORMAT_SE5M9M9M9_BGR;
        default:
            *known = false;
            return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR;
    }
}

// Straight alpha blending, shared by the UI pipeline and the scene families.
SceGxmBlendInfo alpha_blend_info() {
    SceGxmBlendInfo blend{};
    blend.colorFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    blend.colorSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    blend.colorDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    blend.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorMask = SCE_GXM_COLOR_MASK_ALL;
    return blend;
}

}  // namespace

bool Renderer::alloc_block(MemBlock* block, size_t size, SceKernelMemBlockType type,
                           unsigned int attribs, const char* name, LogFn log) {
    const bool cdram = (type == SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW);
    const uint32_t aligned = uint32_t(surface_bytes(size, cdram));
    block->uid = sceKernelAllocMemBlock(name, type, aligned, nullptr);
    if (block->uid < 0) {
        char line[160];
        std::snprintf(line, sizeof line, "render: %s alloc %u B failed 0x%08X", name,
                      unsigned(aligned), unsigned(block->uid));
        if (log) log(line);
        block->uid = -1;
        return false;
    }
    if (sceKernelGetMemBlockBase(block->uid, &block->base) < 0) {
        if (log) log("render: memblock base failed");
        sceKernelFreeMemBlock(block->uid);
        block->uid = -1;
        return false;
    }
    block->size = aligned;
    block->cdram = cdram;
    if (attribs != 0) {
        if (sceGxmMapMemory(block->base, aligned, static_cast<SceGxmMemoryAttribFlags>(attribs)) < 0) {
            if (log) log("render: sceGxmMapMemory failed");
            sceKernelFreeMemBlock(block->uid);
            block->uid = -1;
            block->base = nullptr;
            return false;
        }
        block->mapped = true;
    }
    return true;
}

bool Renderer::alloc_surface(MemBlock& block, size_t bytes, bool prefer_video, const char* name, LogFn log) {
    return allocate_surface(bytes, prefer_video, [&](size_t size, bool video) {
        const auto type = video ? SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
        if (!alloc_block(&block, size, type, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, name, log))
            return false;
        if (log && prefer_video) {
            char line[128];
            std::snprintf(line, sizeof line, "render: %s %s %u B", name, video ? "cdram" : "user", unsigned(block.size));
            log(line);
        }
        return true;
    });
}

void Renderer::free_block(MemBlock* block) {
    if (block->uid < 0) return;
    if (block->mapped) sceGxmUnmapMemory(block->base);
    sceKernelFreeMemBlock(block->uid);
    *block = MemBlock{};
}

void Renderer::log_gxm(int rc, const char* what, LogFn log) {
    if (rc < 0) {
        char line[160];
        std::snprintf(line, sizeof line, "render: %s failed 0x%08X", what, unsigned(rc));
        if (log) log(line);
    }
}

bool Renderer::init(int width, int height, LogFn log, LoadingFrame* frame, bool streamed) {
    log_ = log;
    width_ = width;
    height_ = height;
    if (width != 960 || height != 544) error_ = "unsupported display size";
    if (!error_.empty()) return false;

    SceGxmInitializeParams init_params{};
    init_params.flags = 0;
    init_params.displayQueueMaxPendingCount = display_buffers_ - 1;
    init_params.displayQueueCallback = display_callback;
    init_params.displayQueueCallbackDataSize = sizeof(DisplayData);
    init_params.parameterBufferSize = SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE;
    int rc = sceGxmInitialize(&init_params);
    log_gxm(rc, "sceGxmInitialize", log);
    if (rc < 0) return false;
    gxm_initialized_ = true;

    for (int i = 0; i < display_buffers_; ++i) {
        const bool adopt = i == front_ && frame && frame->ready();
        if (adopt) {
            rc = sceGxmMapMemory(frame->base_, frame->size_,
                                 static_cast<SceGxmMemoryAttribFlags>(SCE_GXM_MEMORY_ATTRIB_READ |
                                                                      SCE_GXM_MEMORY_ATTRIB_WRITE));
            if (rc < 0) {
                log_gxm(rc, "loading frame remap", log);
                return false;
            }
            display_mem_[i] = {frame->uid_, frame->base_, frame->size_, true, true};
            frame->uid_ = -1;
#ifdef ME_VITA
            loading_film_ = std::move(frame->playing_);
#endif
        } else if (!alloc_block(&display_mem_[i], size_t(width) * height * 4,
                         SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                         SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE,
                         "amr_display", log))
            return false;
        display_buffer_[i] = display_mem_[i].base;
        if (!adopt) std::memset(display_buffer_[i], 0, size_t(width) * height * 4);
        rc = sceGxmColorSurfaceInit(&color_surface_[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                                    SCE_GXM_COLOR_SURFACE_LINEAR,
                                    SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                                    SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, width, height, width,
                                    display_buffer_[i]);
        log_gxm(rc, "sceGxmColorSurfaceInit", log);
        rc = sceGxmSyncObjectCreate(&display_sync_[i]);
        log_gxm(rc, "sceGxmSyncObjectCreate", log);
        if (rc < 0) return false;
    }

    SceGxmRenderTargetParams rt_params{};
    rt_params.flags = 0;
    rt_params.width = width;
    rt_params.height = height;
    rt_params.scenesPerFrame = 1;
    rt_params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    rt_params.multisampleLocations = 0;
    rt_params.driverMemBlock = -1;
    rc = sceGxmCreateRenderTarget(&rt_params, &render_target_);
    log_gxm(rc, "sceGxmCreateRenderTarget", log);
    if (rc < 0) return false;

    const uint32_t aligned_w = align_up(uint32_t(width), SCE_GXM_TILE_SIZEX);
    const uint32_t aligned_h = align_up(uint32_t(height), SCE_GXM_TILE_SIZEY);
    const size_t depth_samples = size_t(aligned_w) * aligned_h;
    // The pipeline alternates scene depth with the display depth allocation.
#ifdef ME_VITA
    const bool light_depth = video_depth(sun_haze, bloom, grade_mode_ == "post" && post_impl_ == "lut" &&
                                         (post_lut_.me_curves || post_volume_ == PostVolume::W1Combat));
#else
    constexpr bool light_depth = false;
#endif
    const bool alternate = streamed && gpu_pipeline && !gpu_frames_ &&
                           present_options_.sync != PresentationOptions::Sync::Queue;
    if (!alloc_surface(depth_mem_, depth_samples * 4, light_depth && alternate, "amr_depth", log))
        return false;
    // Packed S8D24 has its stencil in depthData, just like create_second().
    // Keep the separate allocations for the non-streaming renderer.
    if (!streamed && !alloc_block(&stencil_mem_, depth_samples * 4,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                     SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, "amr_stencil",
                     log))
        return false;
    rc = sceGxmDepthStencilSurfaceInit(&depth_surface_, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
                                       SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, aligned_w,
                                       depth_mem_.base, stencil_mem_.base);
    log_gxm(rc, "sceGxmDepthStencilSurfaceInit", log);
    if (rc < 0) return false;
    sceGxmDepthStencilSurfaceSetBackgroundDepth(&depth_surface_, 1.0f);
    sceGxmDepthStencilSurfaceSetBackgroundStencil(&depth_surface_, 0);

    // Render scale (run.cfg `render_scale`, an opt-in A/B for the GPU cost): the
    // 3D scene goes into a smaller linear colour target with its own depth, and
    // one textured quad upscales it to the display. At 1.0 nothing here is
    // allocated and the frame is the direct path, unchanged.
    if ((render_scale_ > 0.0f && render_scale_ < 0.999f) || grade_mode_ == "post") {
        const int sw = std::max(1, int(float(width) * render_scale_ + 0.5f));
        const int sh = std::max(1, int(float(height) * render_scale_ + 0.5f));
        scene_width_ = sw;
        scene_height_ = sh;
        if (!alloc_block(&scene_color_mem_, size_t(sw) * size_t(sh) * 4,
                         SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                         SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE,
                         "amr_scene", log))
            return false;
        stats_.cdram_bytes += scene_color_mem_.size;
        std::memset(scene_color_mem_.base, 0, scene_color_mem_.size);
        rc = sceGxmColorSurfaceInit(&scene_color_, SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                                    SCE_GXM_COLOR_SURFACE_LINEAR,
                                    SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                                    SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, unsigned(sw),
                                    unsigned(sh), unsigned(sw), scene_color_mem_.base);
        log_gxm(rc, "sceGxmColorSurfaceInit(scene)", log);
        if (rc < 0) return false;
        rc = sceGxmTextureInitLinear(&scene_texture_, scene_color_mem_.base,
                                     SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, unsigned(sw),
                                     unsigned(sh), 1);
        log_gxm(rc, "sceGxmTextureInitLinear(scene)", log);
        if (rc < 0) return false;
        sceGxmTextureSetMinFilter(&scene_texture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&scene_texture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
        SceGxmRenderTargetParams scene_params{};
        scene_params.flags = 0;
        scene_params.width = unsigned(sw);
        scene_params.height = unsigned(sh);
        scene_params.scenesPerFrame = 1;
        scene_params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
        scene_params.multisampleLocations = 0;
        scene_params.driverMemBlock = -1;
        rc = sceGxmCreateRenderTarget(&scene_params, &scene_target_);
        log_gxm(rc, "sceGxmCreateRenderTarget(scene)", log);
        if (rc < 0) return false;
        const uint32_t saligned_w = align_up(uint32_t(sw), SCE_GXM_TILE_SIZEX);
        const uint32_t saligned_h = align_up(uint32_t(sh), SCE_GXM_TILE_SIZEY);
        const size_t sdepth = depth_bytes(saligned_w, saligned_h);
        if (!alloc_surface(scene_depth_mem_, sdepth, light_depth, "amr_scene_depth", log) ||
            (!streamed && !alloc_block(&scene_stencil_mem_, sdepth,
                         SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE,
                         "amr_scene_stencil", log)))
            return false;
        rc = sceGxmDepthStencilSurfaceInit(&scene_depth_, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
                                           SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, saligned_w,
                                           scene_depth_mem_.base, scene_stencil_mem_.base);
        log_gxm(rc, "sceGxmDepthStencilSurfaceInit(scene)", log);
        if (rc < 0) return false;
        sceGxmDepthStencilSurfaceSetBackgroundDepth(&scene_depth_, 1.0f);
        sceGxmDepthStencilSurfaceSetBackgroundStencil(&scene_depth_, 0);
        if (log) {
            char scale_line[224];
            std::snprintf(scale_line, sizeof scale_line,
                          "render: render scale %.2f, scene target %dx%d (%u B colour, %u B "
                          "depth+stencil), display %dx%d, overlay at display resolution; "
                          "linear upscale",
                          double(render_scale_), sw, sh, unsigned(scene_color_mem_.size),
                          unsigned(scene_depth_mem_.size + scene_stencil_mem_.size), width,
                          height);
            log(scale_line);
        }
    } else if (log) {
        char scale_line[192];
        std::snprintf(scale_line, sizeof scale_line,
                      "render: render scale 1.00, drawing straight to the %dx%d display "
                      "(no scene target, no upscale)", width, height);
        log(scale_line);
    }

    if (!alloc_block(&vdm_ring_, SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
                     "amr_vdm", log) ||
        !alloc_block(&vertex_ring_, SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
                     "amr_vring", log) ||
        !alloc_block(&fragment_ring_, SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
                     "amr_fring", log))
        return false;

    // The context's fragment USSE ring needs USSE mapping, not sceGxmMapMemory.
    if (!alloc_block(&fragment_usse_ring_, SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, 0, "amr_fusse", log))
        return false;
    unsigned int fragment_usse_offset = 0;
    rc = sceGxmMapFragmentUsseMemory(fragment_usse_ring_.base, fragment_usse_ring_.size,
                                     &fragment_usse_offset);
    log_gxm(rc, "sceGxmMapFragmentUsseMemory(ring)", log);
    if (rc < 0) return false;

    SceGxmContextParams ctx_params{};
    ctx_params.hostMem = std::malloc(SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE);
    ctx_params.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
    ctx_params.vdmRingBufferMem = vdm_ring_.base;
    ctx_params.vdmRingBufferMemSize = vdm_ring_.size;
    ctx_params.vertexRingBufferMem = vertex_ring_.base;
    ctx_params.vertexRingBufferMemSize = vertex_ring_.size;
    ctx_params.fragmentRingBufferMem = fragment_ring_.base;
    ctx_params.fragmentRingBufferMemSize = fragment_ring_.size;
    ctx_params.fragmentUsseRingBufferMem = fragment_usse_ring_.base;
    ctx_params.fragmentUsseRingBufferMemSize = fragment_usse_ring_.size;
    ctx_params.fragmentUsseRingBufferOffset = fragment_usse_offset;
    rc = sceGxmCreateContext(&ctx_params, &context_);
    log_gxm(rc, "sceGxmCreateContext", log);
    if (rc < 0) return false;

    // The optional post pass adds up to 26 fragment programs. The six reflection
    // variants add ten patches over the original opaque and blended pair.
#ifdef ME_VITA
    const size_t extra = (uber_post ? 64 * 1024 : 0) + (reflections ? 16 * 1024 : 0);
#else
    constexpr size_t extra = 0;
#endif
    if (!alloc_block(&patcher_buffer_, kPatcherBufferBytes + extra,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                     SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, "amr_patch",
                     log))
        return false;
    if (!alloc_block(&patcher_vertex_usse_, kPatcherVertexUsseBytes,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, 0, "amr_patch_v", log))
        return false;
    if (!alloc_block(&patcher_fragment_usse_, kPatcherFragmentUsseBytes + extra,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, 0, "amr_patch_f", log))
        return false;
    unsigned int patcher_v_offset = 0, patcher_f_offset = 0;
    rc = sceGxmMapVertexUsseMemory(patcher_vertex_usse_.base, patcher_vertex_usse_.size,
                                   &patcher_v_offset);
    log_gxm(rc, "sceGxmMapVertexUsseMemory(patcher)", log);
    if (rc < 0) return false;
    rc = sceGxmMapFragmentUsseMemory(patcher_fragment_usse_.base, patcher_fragment_usse_.size,
                                     &patcher_f_offset);
    log_gxm(rc, "sceGxmMapFragmentUsseMemory(patcher)", log);
    if (rc < 0) return false;

    SceGxmShaderPatcherParams patcher_params{};
    patcher_params.userData = nullptr;
    patcher_params.hostAllocCallback = patcher_host_alloc;
    patcher_params.hostFreeCallback = patcher_host_free;
    patcher_params.bufferAllocCallback = nullptr;
    patcher_params.bufferFreeCallback = nullptr;
    patcher_params.bufferMem = patcher_buffer_.base;
    patcher_params.bufferMemSize = patcher_buffer_.size;
    patcher_params.vertexUsseAllocCallback = nullptr;
    patcher_params.vertexUsseFreeCallback = nullptr;
    patcher_params.vertexUsseMem = patcher_vertex_usse_.base;
    patcher_params.vertexUsseMemSize = patcher_vertex_usse_.size;
    patcher_params.vertexUsseOffset = patcher_v_offset;
    patcher_params.fragmentUsseAllocCallback = nullptr;
    patcher_params.fragmentUsseFreeCallback = nullptr;
    patcher_params.fragmentUsseMem = patcher_fragment_usse_.base;
    patcher_params.fragmentUsseMemSize = patcher_fragment_usse_.size;
    patcher_params.fragmentUsseOffset = patcher_f_offset;
    rc = sceGxmShaderPatcherCreate(&patcher_params, &patcher_);
    log_gxm(rc, "sceGxmShaderPatcherCreate", log);
    if (rc < 0) return false;

    stats_.cdram_bytes = scene_color_mem_.size;
    for (int i = 0; i < display_buffers_; ++i) stats_.cdram_bytes += display_mem_[i].size;
    stats_.user_bytes = scene_stencil_mem_.size + stencil_mem_.size + vdm_ring_.size +
                        vertex_ring_.size + fragment_ring_.size +
                        fragment_usse_ring_.size + patcher_buffer_.size +
                        patcher_vertex_usse_.size + patcher_fragment_usse_.size;
    for (const auto* depth : {&scene_depth_mem_, &depth_mem_})
        (depth->cdram ? stats_.cdram_bytes : stats_.user_bytes) += depth->size;
    char line[160];
    std::snprintf(line, sizeof line, "render: gxm init %dx%d, cdram %u B, user %u B", width,
                  height, unsigned(stats_.cdram_bytes), unsigned(stats_.user_bytes));
    if (log) log(line);
    std::snprintf(line, sizeof line, "render: vsync %u interval %u display_buffers %d maxQueuedSwaps %d",
                  unsigned(vsync_), vsync_interval_, display_buffers_, display_buffers_ - 1);
    if (log) log(line);
    if (present_options_.log == PresentationOptions::Log::Deferred)
        deferred_presents_.reserve(kDeferredPresents);
    if (present_options_.log == PresentationOptions::Log::Cadence)
        cadence_.reserve(cadence_frames_);
    std::snprintf(line, sizeof line, "render: present_sync %s present_log %s (final-scene fragment sync retained)",
                  present_options_.sync_name(), present_options_.log_name());
    if (log) log(line);
    if (gpu_frames_) {
        const bool ready = gpu_scenes_.init(gpu_frames_) && (!empty_.wanted || create_empty_scene(log));
        std::string names;
        for (int i = 0; i < GpuScene::Count; ++i) names += (i ? "," : "") + std::string(GpuScene::name(i));
        std::snprintf(line, sizeof line, "render: gpu_measure %s, scene target %dx%d, screen %dx%d, vsync %d", ready ? "on" : "REFUSED",
                      scene_target_ ? scene_width_ : width_, scene_target_ ? scene_height_ : height_, width_, height_, int(vsync_));
        if (log) log(line), log(("ME gpu_measure=1 scenes=" + names).c_str());
    }
    const bool timing_ready = !gpu_frames_ && gpu_timing_.init();
    if (log) log(timing_ready ?
        "render: GPU notification observer enabled; submit-start to vertex/fragment completion (CPU observed, scheduling upper bound; not GPU execution duration)" :
        "render: GPU notification observer unavailable");
    // The loading banner and the native UI must work before upload_scene():
    // the font atlas, clear quad, UI streams (build_ui adds them to user_bytes)
    // and the unlit tex_v/tex_f pipeline are created here, once.
    // Anything allocated before a failure is released by shutdown().
    if (!create_ui_pipeline(log) || !build_ui(log, streamed)) {
        if (error_.empty()) error_ = "UI pipeline/resources init failed";
        return false;
    }
    std::snprintf(line, sizeof line, "render: UI/banner resources ready at init (%u B user)",
                  unsigned(ui_mem_.size));
    if (log) log(line);
    return true;
}

bool Renderer::create_ui_pipeline(LogFn log) {
    if (vertex_program_ && fragment_opaque_ && fragment_blend_) return true;
    if ((!prog_tex_v_.id && !load_program("tex_v", "app0:shaders", true, &prog_tex_v_, log)) ||
        (!prog_tex_f_.id && !load_program("tex_f", "app0:shaders", false, &prog_tex_f_, log)))
        return false;
    const SceGxmProgramParameter* pos =
        sceGxmProgramFindParameterByName(prog_tex_v_.gxm, "aPosition");
    const SceGxmProgramParameter* uv =
        sceGxmProgramFindParameterByName(prog_tex_v_.gxm, "aTexcoord");
    wvp_param_ = sceGxmProgramFindParameterByName(prog_tex_v_.gxm, "wvp");
    tint_param_ = sceGxmProgramFindParameterByName(prog_tex_f_.gxm, "uTint");
    alpha_param_ = sceGxmProgramFindParameterByName(prog_tex_f_.gxm, "uAlphaCutoff");
    texture_param_ = sceGxmProgramFindParameterByName(prog_tex_f_.gxm, "tex");
    if (texture_param_)
        texture_unit_ = sceGxmProgramParameterGetResourceIndex(texture_param_);
    if (!pos || !uv || !wvp_param_ || !tint_param_ || !texture_param_ || !alpha_param_) {
        error_ = "shader parameter missing (aPosition/aTexcoord/wvp/uTint/tex)";
        if (log) log(error_.c_str());
        return false;
    }
    int rc = 0;
    if (!vertex_program_) {
        SceGxmVertexAttribute attributes[2]{};
        attributes[0].streamIndex = 0;
        attributes[0].offset = 0;
        attributes[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
        attributes[0].componentCount = 3;
        attributes[0].regIndex = sceGxmProgramParameterGetResourceIndex(pos);
        attributes[1].streamIndex = 0;
        attributes[1].offset = 12;
        attributes[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
        attributes[1].componentCount = 2;
        attributes[1].regIndex = sceGxmProgramParameterGetResourceIndex(uv);
        SceGxmVertexStream stream{};
        stream.stride = kVertexStride;
        stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        rc = sceGxmShaderPatcherCreateVertexProgram(patcher_, prog_tex_v_.id, attributes, 2,
                                                    &stream, 1, &vertex_program_);
        log_gxm(rc, "CreateVertexProgram(tex)", log);
        if (rc < 0) {
            vertex_program_ = nullptr;
            return false;
        }
    }
    if (!fragment_opaque_) {
        rc = sceGxmShaderPatcherCreateFragmentProgram(
            patcher_, prog_tex_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_v_.gxm, &fragment_opaque_);
        log_gxm(rc, "CreateFragmentProgram(opaque)", log);
        if (rc < 0) {
            fragment_opaque_ = nullptr;
            return false;
        }
    }
    if (!fragment_blend_) {
        const SceGxmBlendInfo blend = alpha_blend_info();
        rc = sceGxmShaderPatcherCreateFragmentProgram(
            patcher_, prog_tex_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, &blend, prog_tex_v_.gxm, &fragment_blend_);
        log_gxm(rc, "CreateFragmentProgram(blend)", log);
        if (rc < 0) {
            fragment_blend_ = nullptr;
            return false;
        }
    }
    return true;
}

bool Renderer::load_program(const char* name, const std::string& shader_dir, bool vertex,
                            Program* out, LogFn log) {
#ifdef ME_VITA
    // Each consumer of the compact table must use its 256 column coordinates.
    std::string compact;
    if (uber_post && !vertex) {
        for (const char* direct : {"grade_light_direct_f", "grade_light_fog_f", "light_speed_direct_f",
                                  "light_speed3_direct_f", "light_speed_fog_f", "light_speed3_fog_f", "over_fall_light_f"})
            if (!std::strcmp(name, direct)) {
                compact = std::string("uber_") + name;
                name = compact.c_str();
                break;
            }
    }
#endif
    std::string paths[2] = {shader_dir + "/" + name + ".gxp",
                            std::string(AMR_VITA_DATA_ROOT "/shaders/") + name + ".gxp"};
    std::FILE* f = nullptr;
    std::string path;
    for (const std::string& p : paths) {
        f = amr::vfs::open_stdio(p.c_str());
        if (f) {
            path = p;
            break;
        }
    }
    if (!f) {
        error_ = std::string("shader not found: ") + name + ".gxp";
        if (log) log(error_.c_str());
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::rewind(f);
    if (size <= 0 || size > 64 * 1024) {
        std::fclose(f);
        error_ = std::string("bad shader size: ") + path;
        if (log) log(error_.c_str());
        return false;
    }
    void* data = memalign(16, size_t(size));
    if (!data || std::fread(data, 1, size_t(size), f) != size_t(size)) {
        std::fclose(f);
        std::free(data);
        error_ = std::string("cannot read shader: ") + path;
        if (log) log(error_.c_str());
        return false;
    }
    std::fclose(f);
    out->data = data;
    out->size = uint32_t(size);
    out->gxm = static_cast<const SceGxmProgram*>(data);
    int rc = sceGxmProgramCheck(out->gxm);
    if (rc < 0) {
        error_ = std::string("sceGxmProgramCheck failed: ") + name;
        if (log) log(error_.c_str());
        return false;
    }
    const SceGxmProgramType type = sceGxmProgramGetType(out->gxm);
    if ((vertex && type != SCE_GXM_VERTEX_PROGRAM) ||
        (!vertex && type != SCE_GXM_FRAGMENT_PROGRAM)) {
        error_ = std::string("wrong shader stage: ") + name;
        if (log) log(error_.c_str());
        return false;
    }
    char line[192];
    std::snprintf(line, sizeof line, "render: shader %-10s %u B, discard %s", name,
                  out->size, sceGxmProgramIsDiscardUsed(out->gxm) ? "yes" : "no");
    if (log) log(line);
    stats_.shader_bytes += int(out->size);
    rc = sceGxmShaderPatcherRegisterProgram(patcher_, out->gxm, &out->id);
    if (rc < 0) {
        error_ = std::string("register shader failed: ") + name;
        if (log) log(error_.c_str());
        return false;
    }
    return true;
}

bool Renderer::create_pipelines(LogFn log) {
    // Normally already created by init(); a no-op then.
    if (!create_ui_pipeline(log)) return false;
    // The level's lit pair samples a second texture (the cooked lightmap) at
    // the second UV set. It is one draw per material, not a second pass.
    if (!load_program("tex_lit_v", "app0:shaders", true, &prog_tex_lit_v_, log) ||
        !load_program(!grade_ || grade_mode_ == "off" ? "tex_lit_f_nograde" : grade_mode_ == "post" ? "tex_lit_f_post" : grade_mode_ == "fragment_lean" ? "tex_lit_f_lean" : "tex_lit_f", "app0:shaders", false, &prog_tex_lit_f_, log))
        return false;
    // FLightMap1D uses the same position/UV stride as atlas-lit sections.
    if (!load_program("tex_vc_v", "app0:shaders", true, &prog_tex_vc_v_, log)) return false;
    // Characters (Alice, the outfit and the placed skeletal actors) read the
    // baked-irradiance probe light from a vertex uniform and apply the same
    // Xbox transfer as the level pass.
    if (!load_program("tex_char_v", "app0:shaders", true, &prog_tex_char_v_, log) ||
        !load_program(!grade_ || grade_mode_ == "off" ? "tex_char_f_nograde" : grade_mode_ == "post" ? "tex_char_f_post" : grade_mode_ == "fragment_lean" ? "tex_char_f_lean" : "tex_char_f", "app0:shaders", false, &prog_tex_char_f_, log))
        return false;

    if (grade_mode_ == "post") {
        // The separable LUT shader only reads our table; it has no level constants.
        const bool independent = post_lut_.me_curves || post_volume_ == PostVolume::W1Combat;
        const bool table = post_impl_ == "lut";
#ifdef ME_VITA
        post_direct_ = table_shift && post_lut_.me_curves && table && scene_width_ == width_ && scene_height_ == height_;
        if (log) log(post_direct_ ? "render: last pass reads a table of 256 levels" : "render: last pass scales the colour");
#endif
        const char* program = post_direct_ ? "grade_direct_f" : independent ? (table ? "grade_w1_lut_f" : "grade_w1_f")
                                 : (table ? "grade_post_lut_f" : "grade_post_f");
        if (!load_program(program, "app0:shaders", false, &prog_grade_post_, log)) return false;
        const auto* tex = sceGxmProgramFindParameterByName(prog_grade_post_.gxm, "tex");
        post_gamma_param_ = sceGxmProgramFindParameterByName(prog_grade_post_.gxm, "uInverseDisplayGamma");
        if (!tex || (!(independent && table) && !post_gamma_param_)) {
            error_ = "post sampler/gamma missing"; return false;
        }
        post_texture_unit_ = sceGxmProgramParameterGetResourceIndex(tex);
        if (post_impl_ == "lut") {
            const auto* lut=sceGxmProgramFindParameterByName(prog_grade_post_.gxm,"postLut");
            if (!lut) { error_="post LUT sampler missing"; return false; }
            post_lut_unit_=sceGxmProgramParameterGetResourceIndex(lut);
            post_slots_ = {};
#ifdef ME_VITA
            if (bloom && effects_cheap) post_levels_ = std::make_unique<PostLut::Levels>();
#endif
            if (!alloc_block(&post_lut_mem_, PostSlots::count * post_stride, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                             SCE_GXM_MEMORY_ATTRIB_READ, "postLut", log)) return false;
            if (!post_lut_.me_curves) post_lut_.rebuild(display_gamma_, post_volume_);
            place_small_table();
            upload_post_lut();
            const auto table_texture = [](SceGxmTexture& out, const void* pixels, unsigned width) {
                if (sceGxmTextureInitLinear(&out, pixels, SCE_GXM_TEXTURE_FORMAT_F16F16F16F16_ABGR, width, 1, 1) < 0) return false;
                sceGxmTextureSetMinFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
                sceGxmTextureSetMagFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
                sceGxmTextureSetUAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
                sceGxmTextureSetVAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
                return true;
            };
            if (!table_texture(post_lut_texture_, post_lut_mem_.base, PostLut::size) ||
                !table_texture(post_direct_texture_, post_direct_rows(), PostLut::direct_size)) return false;
            post_small_texture_ = post_direct_texture_;
            if (post_small_) {
                if (sceGxmTextureInitLinear(&post_small_texture_, post_small_, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, SmallTable::size, 1, 1) < 0)
                    return false;
                sceGxmTextureSetMinFilter(&post_small_texture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
                sceGxmTextureSetMagFilter(&post_small_texture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
                sceGxmTextureSetUAddrMode(&post_small_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
                sceGxmTextureSetVAddrMode(&post_small_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
            }
            if (log && last_table) log(post_small_ ? "render: last table in video memory" : "render: last table stays, no room behind the scene");
        }
        if (log) { char line[96]; std::snprintf(line,sizeof line,"render: post_impl %s display_gamma %.6f",post_impl_.c_str(),double(display_gamma_)); log(line); }
        const int rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, prog_grade_post_.id,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, nullptr,
            prog_tex_v_.gxm, &fragment_post_);
        if (rc < 0) { error_ = "post fragment patch failed"; return false; }
#ifdef ME_VITA
        if (independent && table && (!create_fade_shader(log) || !create_death_shader(log))) return false;
        if (independent && table && speed_blur && scene_target_) create_speed_blur(log);
        if (independent && table && (sun_haze || bloom || height_fog || screen_effects) && create_light_pass(log) && effects_cheap &&
            create_cheap_light(log)) {
            if (height_fog) create_fog(log);
            if (screen_effects) create_charged(log);
        }
        if (height_fog && !fog_.ready && log) log("render: no fog, it needs effects_cheap.flag and the cheap way of the added light");
        if (independent && table && (hit_pictures || near_focus)) create_hit_pass(log);
        if (independent && table && scene_target_) create_over(log);
        if (lens_flares) create_flares(log);
        if (uber_post && cheap_.ready) create_uber(log);
        if (small_pictures) create_second(small_.picture, 32, 32, 48 * 1024, log);
        if (effects_cheap && (hit_.target || speed_.fs)) create_cheap_grade(log);
#endif
    }
    const SceGxmProgramParameter* lit_pos =
        sceGxmProgramFindParameterByName(prog_tex_lit_v_.gxm, "aPosition");
    const SceGxmProgramParameter* lit_uv =
        sceGxmProgramFindParameterByName(prog_tex_lit_v_.gxm, "aTexcoord");
    const SceGxmProgramParameter* lit_lm =
        sceGxmProgramFindParameterByName(prog_tex_lit_v_.gxm, "aLightmap");
    const SceGxmProgramParameter* lit_wvp =
        sceGxmProgramFindParameterByName(prog_tex_lit_v_.gxm, "wvp");
    lit_wvp_param_ = lit_wvp;
    const SceGxmProgramParameter* lit_tint =
        sceGxmProgramFindParameterByName(prog_tex_lit_f_.gxm, "uTint");
    lit_tint_param_ = lit_tint;
    lit_alpha_param_ = sceGxmProgramFindParameterByName(prog_tex_lit_f_.gxm, "uAlphaCutoff");
    lm_tint_param_ = sceGxmProgramFindParameterByName(prog_tex_lit_f_.gxm, "uLmTint");
    const SceGxmProgramParameter* lit_tex =
        sceGxmProgramFindParameterByName(prog_tex_lit_f_.gxm, "tex");
    lm_texture_param_ = sceGxmProgramFindParameterByName(prog_tex_lit_f_.gxm, "texLm");
    if (lm_texture_param_)
        lm_texture_unit_ = sceGxmProgramParameterGetResourceIndex(lm_texture_param_);
    dir_tint_param_ = sceGxmProgramFindParameterByName(prog_tex_lit_f_.gxm, "uDirTint");
    if (!dir_tint_param_) {
        error_ = "irradiance transfer flag missing (rebuild tex_lit_f.gxp)";
        if (log) log(error_.c_str());
        return false;
    }
    if (!lit_pos || !lit_uv || !lit_lm || !lit_wvp || !lit_tint || !lit_tex ||
        !lm_tint_param_ || !lm_texture_param_ || !lit_alpha_param_) {
        error_ = "lit shader parameter missing";
        if (log) log(error_.c_str());
        return false;
    }

    // One 24-byte stream: position, half diffuse UV and float irradiance UV.
    // Upload reuses the unused packed-normal bytes for the wider UV pair.
    SceGxmVertexAttribute lit_attributes[3]{};
    lit_attributes[0].streamIndex = 0;
    lit_attributes[0].offset = 0;
    lit_attributes[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    lit_attributes[0].componentCount = 3;
    lit_attributes[0].regIndex = sceGxmProgramParameterGetResourceIndex(lit_pos);
    lit_attributes[1].streamIndex = 0;
    lit_attributes[1].offset = 12;
    lit_attributes[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
    lit_attributes[1].componentCount = 2;
    lit_attributes[1].regIndex = sceGxmProgramParameterGetResourceIndex(lit_uv);
    lit_attributes[2].streamIndex = 0;
    lit_attributes[2].offset = 16;
    lit_attributes[2].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    lit_attributes[2].componentCount = 2;
    lit_attributes[2].regIndex = sceGxmProgramParameterGetResourceIndex(lit_lm);
    SceGxmVertexStream lit_stream{};
    lit_stream.stride = kVertexStride;
    lit_stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    int rc = sceGxmShaderPatcherCreateVertexProgram(patcher_, prog_tex_lit_v_.id, lit_attributes, 3,
                                                &lit_stream, 1, &vertex_program_lit_);
    log_gxm(rc, "CreateVertexProgram(tex_lit)", log);
    if (rc < 0) return false;

    // Keep the unlit pair's second-UV program out of the fast path; the lit
    // program above replaces it for level draws.
    vertex_program_lm_ = nullptr;

    vc_wvp_param_ = sceGxmProgramFindParameterByName(prog_tex_vc_v_.gxm, "wvp");
    vc_emission_param_ = sceGxmProgramFindParameterByName(prog_tex_vc_v_.gxm, "uEmission");
    const SceGxmProgramParameter* vc_pos =
        sceGxmProgramFindParameterByName(prog_tex_vc_v_.gxm, "aPosition");
    const SceGxmProgramParameter* vc_uv =
        sceGxmProgramFindParameterByName(prog_tex_vc_v_.gxm, "aTexcoord");
    const SceGxmProgramParameter* vc_color =
        sceGxmProgramFindParameterByName(prog_tex_vc_v_.gxm, "aColor");
    if (vc_pos && vc_uv && vc_color && vc_wvp_param_) {
        SceGxmVertexAttribute vc_attrs[3]{};
        vc_attrs[0].streamIndex = 0;
        vc_attrs[0].offset = 0;
        vc_attrs[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
        vc_attrs[0].componentCount = 3;
        vc_attrs[0].regIndex = sceGxmProgramParameterGetResourceIndex(vc_pos);
        vc_attrs[1].streamIndex = 0;
        vc_attrs[1].offset = 12;
        vc_attrs[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
        vc_attrs[1].componentCount = 2;
        vc_attrs[1].regIndex = sceGxmProgramParameterGetResourceIndex(vc_uv);
        vc_attrs[2].streamIndex = 0;
        vc_attrs[2].offset = 16;
        vc_attrs[2].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
        vc_attrs[2].componentCount = 4;
        vc_attrs[2].regIndex = sceGxmProgramParameterGetResourceIndex(vc_color);
        SceGxmVertexStream vc_stream{};
        vc_stream.stride = kVertexStride;
        vc_stream.indexSource = lit_stream.indexSource;
        rc = sceGxmShaderPatcherCreateVertexProgram(patcher_, prog_tex_vc_v_.id, vc_attrs, 3,
                                                    &vc_stream, 1, &vertex_program_vc_);
        log_gxm(rc, "CreateVertexProgram(tex_vc)", log);
        if (rc < 0) return false;
#ifdef ME_VITA
        // The base layer of an @emit1 draw has byte colours followed by the second UV.
        // Never interpret that UV as two more half-float light components.
        vc_attrs[2].format = SCE_GXM_ATTRIBUTE_FORMAT_U8N;
        if (sceGxmShaderPatcherCreateVertexProgram(patcher_, prog_tex_vc_v_.id, vc_attrs, 3,
                                                  &vc_stream, 1, &emission_.base_vs) < 0) return false;
#endif
    }

    // Character program: the same 24-byte stream as tex_v, plus the packed
    // normal word at offset 16 (x,y,z,unused) that the renderer writes from the
    // skinned triangles. One vertex uniform block carries the probe light.
    const SceGxmProgramParameter* char_pos =
        sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "aPosition");
    const SceGxmProgramParameter* char_uv =
        sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "aTexcoord");
    const SceGxmProgramParameter* char_nrm =
        sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "aNormal");
    char_wvp_param_ = sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "wvp");
    char_ambient_param_ = sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "uAmbient");
    char_dir_param_ = sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "uCharDir");
    char_lamp_param_ = sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "uCharLamp");
    char_ground_param_ = sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "uGround");
    char_sky_param_ = sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "uSky");
    char_up_param_ = sceGxmProgramFindParameterByName(prog_tex_char_v_.gxm, "uUp");
    char_tint_param_ = sceGxmProgramFindParameterByName(prog_tex_char_f_.gxm, "uTint");
    char_transfer_param_ = sceGxmProgramFindParameterByName(prog_tex_char_f_.gxm, "uTransfer");
    char_alpha_param_ = sceGxmProgramFindParameterByName(prog_tex_char_f_.gxm, "uAlphaCutoff");
    const SceGxmProgramParameter* char_tex =
        sceGxmProgramFindParameterByName(prog_tex_char_f_.gxm, "tex");
    if (!char_pos || !char_uv || !char_nrm || !char_wvp_param_ || !char_ambient_param_ ||
        !char_dir_param_ || !char_lamp_param_ || !char_ground_param_ || !char_sky_param_ || !char_up_param_ || !char_tint_param_ || !char_transfer_param_ || !char_alpha_param_ ||
        !char_tex) {
        error_ = "character shader parameter missing (rebuild tex_char_v/tex_char_f.gxp)";
        if (log) log(error_.c_str());
        return false;
    }
    char_texture_unit_ = sceGxmProgramParameterGetResourceIndex(char_tex);
    SceGxmVertexAttribute char_attributes[3]{};
    char_attributes[0].streamIndex = 0;
    char_attributes[0].offset = 0;
    char_attributes[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    char_attributes[0].componentCount = 3;
    char_attributes[0].regIndex = sceGxmProgramParameterGetResourceIndex(char_pos);
    char_attributes[1].streamIndex = 0;
    char_attributes[1].offset = 12;
    char_attributes[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
    char_attributes[1].componentCount = 2;
    char_attributes[1].regIndex = sceGxmProgramParameterGetResourceIndex(char_uv);
    char_attributes[2].streamIndex = 0;
    char_attributes[2].offset = offsetof(AliceDrawVertex, nx);
    char_attributes[2].format = SCE_GXM_ATTRIBUTE_FORMAT_U8N;
    char_attributes[2].componentCount = 4;
    char_attributes[2].regIndex = sceGxmProgramParameterGetResourceIndex(char_nrm);
    SceGxmVertexStream char_stream{};
    char_stream.stride = kVertexStride;
    char_stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    rc = sceGxmShaderPatcherCreateVertexProgram(patcher_, prog_tex_char_v_.id, char_attributes, 3,
                                                &char_stream, 1, &vertex_program_char_);
    log_gxm(rc, "CreateVertexProgram(tex_char)", log);
    if (rc < 0) return false;

    // fragment_opaque_ / fragment_blend_ come from create_ui_pipeline().
    const SceGxmBlendInfo blend = alpha_blend_info();

    SceGxmBlendInfo additive = blend;
    additive.colorSrc = SCE_GXM_BLEND_FACTOR_ONE;
    additive.colorDst = SCE_GXM_BLEND_FACTOR_ONE;
    additive.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    additive.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &additive, prog_tex_v_.gxm, &fragment_additive_);
    log_gxm(rc, "CreateFragmentProgram(additive)", log);
    if (rc < 0) return false;

    // Modulate: destination * source. Used by the lightmap pass.
    SceGxmBlendInfo modulate = blend;
    modulate.colorSrc = SCE_GXM_BLEND_FACTOR_DST_COLOR;
    modulate.colorDst = SCE_GXM_BLEND_FACTOR_ZERO;
    modulate.alphaSrc = SCE_GXM_BLEND_FACTOR_DST_ALPHA;
    modulate.alphaDst = SCE_GXM_BLEND_FACTOR_ZERO;
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &modulate, prog_tex_v_.gxm, &fragment_modulate_);
    log_gxm(rc, "CreateFragmentProgram(modulate)", log);
    if (rc < 0) return false;

    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_lit_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_lit_v_.gxm, &fragment_lit_opaque_);
    log_gxm(rc, "CreateFragmentProgram(lit opaque)", log);
    if (rc < 0) return false;
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_lit_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &blend, prog_tex_lit_v_.gxm, &fragment_lit_blend_);
    log_gxm(rc, "CreateFragmentProgram(lit blend)", log);
    if (rc < 0) return false;
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_lit_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &additive, prog_tex_lit_v_.gxm, &fragment_lit_additive_);
    log_gxm(rc, "CreateFragmentProgram(lit additive)", log);
    if (rc < 0) return false;
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_lit_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &modulate, prog_tex_lit_v_.gxm, &fragment_lit_modulate_);
    log_gxm(rc, "CreateFragmentProgram(lit modulate)", log);
    if (rc < 0) return false;
    if (vertex_program_vc_) {
        rc = sceGxmShaderPatcherCreateFragmentProgram(
            patcher_, prog_tex_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_vc_v_.gxm, &fragment_vc_);
        log_gxm(rc, "CreateFragmentProgram(vc)", log);
        if (rc < 0) return false;
    }
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_char_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_char_v_.gxm, &fragment_char_opaque_);
    log_gxm(rc, "CreateFragmentProgram(char opaque)", log);
    if (rc < 0) return false;
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, prog_tex_char_f_.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &blend, prog_tex_char_v_.gxm, &fragment_char_blend_);
    log_gxm(rc, "CreateFragmentProgram(char blend)", log);
    if (rc < 0) return false;

    if (log) log(hsr_opaque_ ? "render: hsr_opaque 1" : "render: hsr_opaque 0");
    if (hsr_opaque_) {
        const char* suffix = !grade_ || grade_mode_ == "off" ? "_nograde" :
            grade_mode_ == "post" ? "_post" : grade_mode_ == "fragment_lean" ? "_lean" : "";
        const std::string names[3] = {"tex_f_opaque", std::string("tex_lit_f") + suffix + "_opaque",
            std::string("tex_char_f") + suffix + "_opaque"};
        const SceGxmProgram* vertices[3] = {prog_tex_v_.gxm, prog_tex_lit_v_.gxm, prog_tex_char_v_.gxm};
        for (int family = 0; family < 3; ++family) {
            auto& h = hsr_[family];
            if (!load_program(names[family].c_str(), "app0:shaders", false, &h.program, log)) return false;
            if (sceGxmProgramIsDiscardUsed(h.program.gxm)) { error_ = "opaque shader uses discard"; return false; }
            h.tint = sceGxmProgramFindParameterByName(h.program.gxm, "uTint");
            h.lm = sceGxmProgramFindParameterByName(h.program.gxm, "uLmTint");
            h.direction = sceGxmProgramFindParameterByName(h.program.gxm, "uDirTint");
            h.transfer = sceGxmProgramFindParameterByName(h.program.gxm, "uTransfer");
            const auto* sampler = sceGxmProgramFindParameterByName(h.program.gxm, "tex");
            const unsigned unit = family == 2 ? char_texture_unit_ : texture_unit_;
            if (!h.tint || !sampler || sceGxmProgramParameterGetResourceIndex(sampler) != unit ||
                (family == 1 && (!h.lm || !h.direction)) || (family == 2 && !h.transfer)) {
                error_ = "opaque shader interface missing"; return false;
            }
            if (family == 1) {
                const auto* lm = sceGxmProgramFindParameterByName(h.program.gxm, "texLm");
                if (!lm || sceGxmProgramParameterGetResourceIndex(lm) != lm_texture_unit_) {
                    error_ = "opaque lightmap sampler mismatch"; return false;
                }
            }
            const SceGxmBlendInfo* blends[4] = {nullptr, &blend, &additive, &modulate};
            for (int b = 0; b < 4; ++b) {
                rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, h.program.id,
                    SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
                    blends[b], vertices[family], &h.patched[b]);
                if (rc < 0) { error_ = "opaque fragment patch failed"; return false; }
            }
        }
        const SceGxmBlendInfo* blends[4] = {nullptr, &blend, &additive, &modulate};
        if (scene_half && std::string(suffix) == "_post") create_half_scene(blends, log);
        if (scene_lamps && std::string(suffix) == "_post") create_lamp_programs(log);
    }

#ifdef ME_VITA
    if (!create_emission_programs(log)) return false;
#endif
    SceGxmBlendInfo brightens = modulate;
    brightens.colorSrc = SCE_GXM_BLEND_FACTOR_DST_COLOR;
    brightens.colorDst = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    brightens.alphaSrc = SCE_GXM_BLEND_FACTOR_ZERO;
    brightens.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, hsr_opaque_ ? hsr_[0].program.id : prog_tex_f_.id,
        SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, &brightens, prog_tex_v_.gxm, &fragment_decal_);
    log_gxm(rc, "CreateFragmentProgram(decal)", log);
    if (rc < 0) return false;
#ifdef ME_VITA
    if (moving_surfaces && !create_motion(log)) return false;
    if (decals) for (int i = 0; i < 2; ++i) {
        auto& d = decal_light_[i];
        if (!load_program(i ? "tex_decal_bright_f" : "tex_decal_f", "app0:shaders", false, &d.program, log)) break;
        const auto* sampler = sceGxmProgramFindParameterByName(d.program.gxm, "tex");
        if (!sampler || sceGxmProgramParameterGetResourceIndex(sampler) != texture_unit_) break;
        rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, d.program.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED,
            SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_v_.gxm, &d.fs);
        log_gxm(rc, "CreateFragmentProgram(decal on light)", log);
        if (rc < 0) d.fs = nullptr;
    }
#endif

    // Default uniform blocks are reserved per draw from GXM's parameter
    // buffer; these sizes are recorded for the memory accounting only.
    const unsigned int vertex_uniform_size =
        sceGxmProgramGetDefaultUniformBufferSize(prog_tex_v_.gxm);
    const unsigned int fragment_uniform_size =
        sceGxmProgramGetDefaultUniformBufferSize(prog_tex_f_.gxm);
    char line[160];
    std::snprintf(line, sizeof line,
                  "render: default uniform blocks vertex %u B, fragment %u B",
                  vertex_uniform_size, fragment_uniform_size);
    if (log) log(line);
    return true;
}

bool Renderer::init_texture(const TextureMip& mip, uint8_t container_format,
                            const uint8_t* src, size_t src_bytes, void* dst, size_t dst_size,
                            Texture* out, const char* label, LogFn log) {
    bool known = false;
    const SceGxmTextureFormat format = vtex_format(container_format, &known);
    if (!known) {
        char line[192];
        std::snprintf(line, sizeof line, "render: texture %s unsupported format %u", label,
                      unsigned(container_format));
        if (log) log(line);
        return false;
    }
    const bool compressed = container_format >= 1 && container_format <= 3;
    const uint32_t element_bytes = container_format == 1 ? 8u : 16u;
    const uint32_t block_w = unsigned((mip.width + 3) / 4);
    const uint32_t block_h = unsigned((mip.height + 3) / 4);
    const bool can_swizzle = compressed && gxm_pot_size(block_w) && gxm_pot_size(block_h);
    std::vector<uint8_t> swizzled;
    const uint8_t* upload = src;
    size_t upload_bytes = src_bytes;
    int rc = 0;
    if (can_swizzle) {
        std::string error;
        if (!gxm_swizzle_mip(src, src_bytes, block_w, block_h, element_bytes, &swizzled, &error)) {
            char line[192];
            std::snprintf(line, sizeof line, "render: texture %s swizzle failed: %s", label,
                          error.c_str());
            if (log) log(line);
            return false;
        }
        upload = swizzled.data();
        upload_bytes = swizzled.size();
    }
    if (upload_bytes > dst_size) {
        char line[192];
        std::snprintf(line, sizeof line, "render: texture %s is %llu B, arena slot %llu B", label,
                      static_cast<unsigned long long>(upload_bytes),
                      static_cast<unsigned long long>(dst_size));
        if (log) log(line);
        return false;
    }
    std::memcpy(dst, upload, upload_bytes);
    if (can_swizzle) {
        rc = sceGxmTextureInitSwizzled(&out->gxm, dst, format, unsigned(mip.width),
                                       unsigned(mip.height), 1);
        if (rc < 0) {
            char line[192];
            std::snprintf(line, sizeof line, "render: texture %s swizzled init failed 0x%08X",
                          label, unsigned(rc));
            if (log) log(line);
            return false;
        }
    } else {
        rc = sceGxmTextureInitLinear(&out->gxm, dst, format, unsigned(mip.width),
                                     unsigned(mip.height), 1);
        if (rc < 0) {
            char line[192];
            std::snprintf(line, sizeof line, "render: texture %s linear init failed 0x%08X",
                          label, unsigned(rc));
            if (log) log(line);
            return false;
        }
    }
    out->width = mip.width;
    out->height = mip.height;
    out->mips = 1;
    out->bytes = uint32_t(upload_bytes);
    return true;
}

bool Renderer::upload_texture_chain(const TextureData& data, const VitaTextureChain& chain,
                                    void* dst, size_t dst_size, size_t* used, Texture* out,
                                    const char* label, LogFn log) {
    if (used) *used = 0;
    if (!dst || !out || data.mips.empty() || chain.levels.empty()) return false;
    bool known = false;
    const SceGxmTextureFormat format = vtex_format(chain.format, &known);
    if (!known) {
        char line[192];
        std::snprintf(line, sizeof line, "render: texture %s unsupported format %u", label,
                      unsigned(chain.format));
        if (log) log(line);
        return false;
    }
    const bool compressed = chain.format >= 1 && chain.format <= 3;
    const uint32_t element_bytes = chain.format == 1 ? 8u : 16u;
    const size_t stored = std::min(data.mips.size(), chain.levels.size());
    auto level_ok = [&](size_t i) {
        const uint32_t block_w = unsigned((data.mips[i].width + 3) / 4);
        const uint32_t block_h = unsigned((data.mips[i].height + 3) / 4);
        return gxm_pot_size(block_w) && gxm_pot_size(block_h);
    };
    // GXM's swizzled layout takes power-of-two level sizes only; a container
    // that breaks that (a hand-made one) uploads the levels that fit.
    size_t levels = stored;
    if (compressed) {
        for (size_t i = 0; i < stored; ++i) {
            if (level_ok(i)) continue;
            levels = i > 0 ? i : 1;
            char line[192];
            std::snprintf(line, sizeof line,
                          "render: texture %s mip chain %u of %u levels: level %u is not a "
                          "power of two",
                          label, unsigned(levels), unsigned(stored), unsigned(i));
            if (log) log(line);
            break;
        }
    }
    bool swizzle = compressed;
    for (size_t i = 0; i < levels && swizzle; ++i) swizzle = level_ok(i);
    size_t need = 0;
    for (size_t i = 0; i < levels; ++i) {
        if (data.mips[i].data.size() != size_t(chain.levels[i].bytes)) {
            char line[192];
            std::snprintf(line, sizeof line,
                          "render: texture %s level %u is %llu B, container %u B", label,
                          unsigned(i),
                          static_cast<unsigned long long>(data.mips[i].data.size()),
                          unsigned(chain.levels[i].bytes));
            if (log) log(line);
            return false;
        }
        need += texture_mip_stride(data.mips[i].data.size(), swizzle);
    }
    if (swizzle) need = texture_chain_bytes(need);
    if (need > dst_size) {
        char line[192];
        std::snprintf(line, sizeof line, "render: texture %s is %llu B, arena slot %llu B", label,
                      static_cast<unsigned long long>(need),
                      static_cast<unsigned long long>(dst_size));
        if (log) log(line);
        return false;
    }
    uint8_t* cursor = static_cast<uint8_t*>(dst);
    std::vector<uint8_t> swizzled;
    for (size_t i = 0; i < levels; ++i) {
        const TextureMip& mip = data.mips[i];
        const uint8_t* upload = mip.data.data();
        size_t upload_bytes = mip.data.size();
        if (swizzle) {
            std::string error;
            if (!gxm_swizzle_mip(mip.data.data(), mip.data.size(),
                                 unsigned((mip.width + 3) / 4), unsigned((mip.height + 3) / 4),
                                 element_bytes, &swizzled, &error)) {
                char line[224];
                std::snprintf(line, sizeof line, "render: texture %s level %u swizzle failed: %s",
                              label, unsigned(i), error.c_str());
                if (log) log(line);
                return false;
            }
            upload = swizzled.data();
            upload_bytes = swizzled.size();
        }
        std::memcpy(cursor, upload, upload_bytes);
        const size_t padded = texture_mip_stride(upload_bytes, swizzle);
        if (padded > upload_bytes) std::memset(cursor + upload_bytes, 0, padded - upload_bytes);
        cursor += padded;
    }
    const size_t written = size_t(cursor - static_cast<uint8_t*>(dst));
    if (written < need) std::memset(cursor, 0, need - written);
    const unsigned width = unsigned(data.mips.front().width);
    const unsigned height = unsigned(data.mips.front().height);
    if (!describe_texture(out, dst, format, width, height, unsigned(levels), unsigned(need),
                          swizzle, label, log)) return false;
    if (used) *used = need;
    return true;
}

bool Renderer::set_transfer(Texture& tex, uint8_t flags) {
    // All material and batching decisions use srgb to request software decoding.
    tex.srgb = (flags & 5) == 1;
    return (flags & 5) != 5 || sceGxmTextureSetGammaMode(&tex.gxm, SCE_GXM_TEXTURE_GAMMA_BGR) >= 0;
}

bool Renderer::describe_texture(Texture* out, void* dst, SceGxmTextureFormat format, unsigned width,
                                unsigned height, unsigned levels, unsigned bytes, bool swizzle,
                                const char* label, LogFn log) {
    const int rc = swizzle ? sceGxmTextureInitSwizzled(&out->gxm, dst, format, width, height,
                                                       unsigned(levels))
                           : sceGxmTextureInitLinear(&out->gxm, dst, format, width, height,
                                                     unsigned(levels));
    if (rc < 0) {
        char line[192];
        std::snprintf(line, sizeof line, "render: texture %s %s init failed 0x%08X", label,
                      swizzle ? "swizzled" : "linear", unsigned(rc));
        if (log) log(line);
        return false;
    }
    sceGxmTextureSetMinFilter(&out->gxm, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&out->gxm, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMipFilter(&out->gxm, levels > 1 ? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED
                                                    : SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
    sceGxmTextureSetUAddrMode(&out->gxm, SCE_GXM_TEXTURE_ADDR_REPEAT);
    sceGxmTextureSetVAddrMode(&out->gxm, SCE_GXM_TEXTURE_ADDR_REPEAT);
    out->width = int(width);
    out->height = int(height);
    out->mips = int(levels);
    out->bytes = bytes;
    return true;
}

namespace {
// VTX1 payloads are 16-byte aligned, after at least a 24-byte header and
// one 16-byte table entry. Directory sizes therefore bound the whole upload
// without opening each file just to size the CDRAM arena.
class TextureBatch {
    std::unordered_map<std::string, size_t> sizes_;
    std::vector<char> buffer_;
#ifdef ME_VITA
    SceDateTime latest_{}, pack_time_{}, generation_time_{};
    static auto stamp(const SceDateTime& t) {
        return std::tie(t.year, t.month, t.day, t.hour, t.minute, t.second, t.microsecond);
    }
#endif
public:
#ifdef ME_VITA
    bool pack_current(const std::vector<std::string>& names, const TexturePack& pack,
                      const std::string& path, const std::string& dir) const {
        const bool shared = path != dir + "/textures.vtp";
        const auto& time = shared ? generation_time_ : pack_time_;
        FileVersion version{};
        const bool current = time.year ? stamp(time) >= stamp(latest_) :
            !latest_.year && vfs::packed_version(path,version);
        return current && pack.matches_sources(names, sizes_) &&
               (!shared || pack.current_generation(path, dir));
    }
#endif
    TextureBatch(const std::string& dir, const std::vector<std::string>& names,
                 const char* suffix, bool whole_chains) {
#ifdef ME_VITA
        if (!whole_chains || names.empty()) return;
        for (const auto& name : names) sizes_.emplace(name + suffix, 0);
        const auto fd = sceIoDopen(dir.c_str());
        SceIoDirent entry{};
        while (fd >= 0 && sceIoDread(fd, &entry) > 0) {
            auto it = sizes_.find(entry.d_name);
            const auto bytes = entry.d_stat.st_size;
            if (it != sizes_.end() && bytes > 48 && bytes <= 16 * 1024 * 1024) {
                it->second = size_t(bytes);
                if (stamp(latest_) < stamp(entry.d_stat.st_mtime)) latest_ = entry.d_stat.st_mtime;
            } else if (std::strcmp(entry.d_name, "textures.vtp") == 0) {
                pack_time_ = entry.d_stat.st_mtime;
            } else if (std::strcmp(entry.d_name, "textures.gen") == 0) {
                generation_time_ = entry.d_stat.st_mtime;
            }
        }
        if (fd >= 0) sceIoDclose(fd);
        for (auto& pair : sizes_) if (!pair.second) {
            FileVersion v{};
            if (vfs::packed_version(dir+"/"+pair.first,v) && v[0] > 48 && v[0] <= 16*1024*1024)
                pair.second = size_t(v[0]);
        }
        buffer_.resize(64 * 1024);
#else
        (void)dir; (void)names; (void)suffix; (void)whole_chains;
#endif
    }

    // Unknown paths, base-only uploads and qualification use the exact scan.
    bool plan(const std::string& dir, const std::string& name, VitaTextureChain* h,
              std::string* error) const {
        const auto it = sizes_.find(name);
        if (it == sizes_.end() || !it->second)
            return scan_vita_texture_chain(dir + "/" + name, h, error);
        h->file_bytes = it->second;
        h->chain_bytes = align_up(uint32_t(it->second), 16) - 48;
        return true;
    }

    bool read(const std::string& path, VitaTextureChain& h, TextureData* data,
              std::string* error) {
        if (!h.levels.empty()) return read_vita_texture(path, data, error);
        if (!h.file_bytes) return false;
        struct File { FILE* f; ~File() { if (f) std::fclose(f); } } file{amr::vfs::open_stdio(path.c_str())};
        if (!file.f) { *error = "cannot open " + path; return false; }
        std::setvbuf(file.f, buffer_.data(), _IOFBF, buffer_.size());
        *error = "invalid or truncated VTX1";
        auto read = [&](void* dst, size_t n) { return std::fread(dst, 1, n, file.f) == n; };
        auto u16 = [](const uint8_t* p) { return unsigned(p[0]) | (unsigned(p[1]) << 8); };
        auto u32 = [&](const uint8_t* p) { return u16(p) | (u16(p + 2) << 16); };
        uint8_t header[24], table[64 * 16];
        if (!read(header, sizeof header) || std::memcmp(header, "VTX1", 4) ||
            u16(header + 4) != 1 || header[6] < 1 || header[6] > 8) return false;
        const unsigned count = u16(header + 12), name_bytes = u16(header + 14);
        if (!count || count > 64) return false;
        data->name.resize(name_bytes);
        if (!read(data->name.data(), name_bytes) || !read(table, count * 16)) return false;
        data->format = TextureFormat(header[6]);
        data->srgb = (header[7] & 1) != 0;
        data->hardware_srgb = (header[7] & 5) == 5;
        data->clamp_v = (header[7] & 2) != 0;
        h.format = header[6];
        h.flags = header[7];
        size_t pos = 24 + name_bytes + count * 16;
        data->mips.reserve(count);
        for (unsigned i = 0; i < count; ++i) {
            const auto* e = table + 16 * i;
            const size_t offset = u32(e), bytes = u32(e + 4);
            const int w = int(u16(e + 8)), height = int(u16(e + 10));
            if (!bytes || offset % 16 || offset < pos || offset > h.file_bytes ||
                bytes > h.file_bytes - offset || w > 4096 || height > 4096 ||
                bytes != vita_texture_level_bytes(h.format, w, height)) return false;
            uint8_t padding[16];
            if (offset - pos < sizeof padding) {
                if (!read(padding, offset - pos)) return false;
            } else if (std::fseek(file.f, long(offset), SEEK_SET)) return false;
            auto& mip = data->mips.emplace_back();
            mip.width = w;
            mip.height = height;
            mip.data.resize(bytes);
            if (!read(mip.data.data(), bytes)) return false;
            pos = offset + bytes;
        }
        // Older containers may include a packed, all-zero tail tile.
        auto& mips = data->mips;
        while (mips.size() > 1 && std::all_of(mips.back().data.begin(), mips.back().data.end(),
                                             [](uint8_t b) { return b == 0; }))
            mips.pop_back();
        h.chain_bytes = 0;
        for (const auto& mip : mips) {
            const auto bytes = uint32_t(mip.data.size());
            h.levels.push_back({mip.width, mip.height, bytes});
            h.payload_bytes += bytes;
            h.chain_bytes += align_up(bytes, 16);
        }
        return true;
    }
};
} // namespace

#ifdef ME_VITA
bool Renderer::upload_pack(const std::string& path, const TexturePack& pack, std::string& why, LogFn log) {
    size_t lights = 0;
    for (const auto& t : pack.entries) {
        if (t.format == uint8_t(TextureFormat::RGB9E5)) {
            lights += t.bytes;
            if ((t.levels > 1 && lightmap_format_ != "rgb9e5_mip") ||
                (lightmap_format_ == "rgb9e5_mip" && lights > 30000000)) {
                why = "incompatible lightmaps";
                return false;
            }
        }
    }

    auto& common = shared_texture_mem_;
    const auto& shared = pack.spans[TexturePack::kShared];
    const auto& local = pack.spans[TexturePack::kLocal];
    if (texture_stream_) common.uid = texture_stream_->take(shared);
    if (common.uid >= 0) {
        common.size = align_up(shared.bytes, 256u * 1024u);
        if (sceKernelGetMemBlockBase(common.uid, &common.base) >= 0 &&
            sceGxmMapMemory(common.base, common.size, SCE_GXM_MEMORY_ATTRIB_READ) >= 0)
            common.mapped = true;
        else
            free_block(&common);
    }
    const bool retained = common.mapped;
    const auto* ahead = texture_stream_ ? texture_stream_->prefetched(path, local) : nullptr;
    auto load = [&](unsigned i, MemBlock& block, const void* src) {
        const auto& part = pack.spans[i];
        if (!part.bytes || block.mapped) return true;
        if (!alloc_block(&block, part.bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                         SCE_GXM_MEMORY_ATTRIB_READ, "me_tex", log)) {
            why = "cannot allocate packed texture block";
            return false;
        }
        return pack.upload(path, i, block.base, block.size, src, src ? part.stored : 0, why);
    };
    if (!load(TexturePack::kShared, common, nullptr) ||
        !load(TexturePack::kLocal, texture_mem_, ahead)) return false;

    // Share only data bytes. Descriptors, material overrides and indices
    // are always constructed for this zone, including on a warm handover.
    std::vector<Texture> textures(pack.entries.size());
    for (size_t i = 0; i < pack.entries.size(); ++i) {
        const auto& t = pack.entries[i];
        auto& tex = textures[i];
        bool known = false;
        const auto format = vtex_format(t.format, &known);
        const auto& mem = t.part == TexturePack::kShared ? common : texture_mem_;
        void* base = static_cast<uint8_t*>(mem.base) + t.offset;
        if (!known || !describe_texture(&tex, base, format, t.width, t.height, t.levels,
                                       t.bytes, t.swizzled != 0, "pack", log)) {
            why = "invalid texture descriptor";
            return false;
        }
        if (!set_transfer(tex, t.flags)) return false;
        if (t.flags & 2) sceGxmTextureSetVAddrMode(&tex.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
    }
    textures_.swap(textures);
    shared_identity_ = shared.identity;
    shared_bytes_ = shared.bytes;
    stats_.textures = int(textures_.size());
    stats_.texture_bytes += shared.bytes + local.bytes;
    stats_.cdram_bytes += common.size + texture_mem_.size;
    if (log) {
        char line[208];
        std::snprintf(line, sizeof line, "render: textures %d loaded, %u B levels, %u B arena, "
                      "0 missing, mip filter on, VTP1 retained %u B, prefetched %u B, lightmaps %u B",
                      stats_.textures, unsigned(shared.bytes + local.bytes),
                      unsigned(common.size + texture_mem_.size), retained ? shared.bytes : 0,
                      ahead ? local.stored : 0, unsigned(lights));
        log(line);
    }
    return true;
}
#endif

bool Renderer::build_textures(const SceneData& scene, const std::string& texture_dir,
                              LogFn log) {
    std::vector<std::string> names;
    for (const auto& name : scene.textures)
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    TextureBatch batch(texture_dir, names, "", scene_mips_ && !qualification_);
#ifdef ME_VITA
    if (scene_mips_ && !qualification_) {
        const std::string path = texture_stream_ && !texture_stream_->pack_path.empty()
            ? texture_stream_->pack_path : texture_dir + "/textures.vtp";
        TexturePack pack;
        std::string why;
        const bool ok = pack.open(path, why) && batch.pack_current(names, pack, path, texture_dir) &&
                        upload_pack(path, pack, why, log);
        if (texture_stream_) texture_stream_->release_prefetch();
        if (ok) {
            stats_.triangles = int(scene.triangle_count());
            std::vector<int> slots(names.size());
            for (size_t i = 0; i < slots.size(); ++i) slots[i] = int(i);
            return bind_scene_textures(scene, names, slots);
        }
        if (texture_stream_) texture_stream_->retain(-1, 0, 0);
        free_block(&shared_texture_mem_);
        free_block(&texture_mem_);
        if (log) log(("render: loose textures, " + (why.empty() ? std::string("stale pack") : why)).c_str());
    }
#endif
    std::vector<VitaTextureChain> headers(names.size());
    size_t total = 0, missing = 0, lightmap_bytes = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        auto& h = headers[i];
        std::string err;
        if (!batch.plan(texture_dir, names[i], &h, &err)) {
            ++missing;
            if (log) log(err.c_str());
            continue;
        }
        const bool atlas = h.format == uint8_t(TextureFormat::RGB9E5) && h.levels.size() > 1;
        const size_t need = h.levels.empty() || atlas ? h.chain_bytes
                                                      : vita_texture_scene_arena_bytes(h, scene_mips_);
        if (need > 128u * 1024 * 1024 - total) {
            error_ = "texture arena exceeds CDRAM";
            return false;
        }
        total += need;
    }
    if (!alloc_block(&texture_mem_, total + 16, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_tex", log))
        return false;
    stats_.cdram_bytes += texture_mem_.size;

    std::vector<int> slot_of_name(names.size(), -1);
    uint8_t* cursor = static_cast<uint8_t*>(texture_mem_.base);
    uint8_t* const end = cursor + texture_mem_.size;
    size_t scene_levels = 0, scene_uploaded = 0, scene_base = 0, scene_files = 0;
    int base_only = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        if (!headers[i].file_bytes) continue;
        TextureData data;
        std::string err;
        if (!batch.read(texture_dir + "/" + names[i], headers[i], &data, &err) ||
            data.mips.empty()) {
            ++missing;
            char line[192];
            std::snprintf(line, sizeof line, "render: texture %s read failed: %s",
                          names[i].c_str(), err.c_str());
            if (log) log(line);
            continue;
        }
        const TextureMip& mip = data.mips.front();
        const auto& h = headers[i];
        const bool atlas = h.format == uint8_t(TextureFormat::RGB9E5) && h.levels.size() > 1;
        if (atlas && lightmap_format_ != "rgb9e5_mip") {
            error_ = "mip atlas requires lightmap_format rgb9e5_mip";
            return false;
        }
        if (h.format == uint8_t(TextureFormat::RGB9E5)) lightmap_bytes += h.chain_bytes;
        if (lightmap_format_ == "rgb9e5_mip" && lightmap_bytes > 30000000) {
            error_ = "mip lightmaps exceed 30 MB budget";
            return false;
        }
        const bool chain = atlas || vita_texture_scene_chain(h, scene_mips_);
        const size_t need = chain ? headers[i].chain_bytes
                                  : align_up(headers[i].levels.front().bytes, 16);
        if (need > size_t(end - cursor)) {
            if (log) log("render: texture arena exhausted");
            break;
        }
        Texture tex;
        size_t used = 0;
        if (chain) {
            if (!upload_texture_chain(data, headers[i], cursor, need, &used, &tex,
                                      names[i].c_str(), log))
                continue;
        } else {
            ++base_only;
            const uint8_t container_format =
                data.format == TextureFormat::Unknown ? headers[i].format : uint8_t(data.format);
            if (!init_texture(mip, container_format, mip.data.data(), mip.data.size(), cursor,
                              need, &tex, names[i].c_str(), log))
                continue;
            sceGxmTextureSetMinFilter(&tex.gxm, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&tex.gxm, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMipFilter(&tex.gxm, SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
            sceGxmTextureSetUAddrMode(&tex.gxm, SCE_GXM_TEXTURE_ADDR_REPEAT);
            sceGxmTextureSetVAddrMode(&tex.gxm, SCE_GXM_TEXTURE_ADDR_REPEAT);
            used = need;
        }
        if (data.clamp_v) sceGxmTextureSetVAddrMode(&tex.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
        // Irradiance is linear HDR. Native format decode precedes bilinear
        // filtering; private chart gutters keep neighbouring scales apart.
        if (!set_transfer(tex, data.storage_flags())) return false;
        textures_.push_back(tex);
        slot_of_name[i] = int(textures_.size()) - 1;
        stats_.texture_bytes += tex.bytes;
        scene_levels += size_t(headers[i].levels.size());
        scene_uploaded += used;
        scene_base += size_t(headers[i].levels.front().bytes);
        scene_files += headers[i].file_bytes;
        cursor += align_up(uint32_t(used), 16);
    }
    if (log) {
        char line[160];
        std::snprintf(line, sizeof line, "render: lightmap_format %s lightmaps %u B",
                      lightmap_format_.c_str(), unsigned(lightmap_bytes));
        log(line);
    }
    if (qualification_ && (scene.flags & kSceneDistinctMaterials) &&
        std::find(slot_of_name.begin(), slot_of_name.end(), -1) != slot_of_name.end()) {
        error_ = "incomplete qualification texture set";
        return false;
    }
    stats_.textures = int(textures_.size());
    stats_.triangles = int(scene.triangle_count());
    {
        char chain[224];
        std::snprintf(chain, sizeof chain,
                      "render: scene texture chain %u levels, %u B uploaded, %u B base, %u B "
                      "containers, %d base-level",
                      unsigned(scene_levels), unsigned(scene_uploaded), unsigned(scene_base),
                      unsigned(scene_files), base_only);
        if (log) log(chain);
    }
    char line[192];
    std::snprintf(line, sizeof line,
                  "render: textures %d loaded, %u B levels, %u B arena, %u missing, mip filter %s",
                  stats_.textures, unsigned(stats_.texture_bytes), unsigned(texture_mem_.size),
                  unsigned(missing), scene_mips_ ? "on" : "off");
    if (log) log(line);

    return bind_scene_textures(scene, names, slot_of_name);
}

#ifdef ME_VITA
void Renderer::bind_airliner_trail(size_t material) {
    const int slot = tables_.base(material);
    if (airliner_slot_ >= 0) {
        tables_.set_base(material, airliner_slot_);
        return;
    }
    Texture view;
    if (slot >= 0) {
        const auto& src = textures_[size_t(slot)];
        if (src.width == int(MeAirlinerTrail::width) && src.height == int(MeAirlinerTrail::height) &&
            sceGxmTextureGetFormat(&src.gxm) == SCE_GXM_TEXTURE_FORMAT_UBC1 &&
            airliner_trail_.prepare(static_cast<const uint8_t*>(sceGxmTextureGetData(&src.gxm)),
                                    src.bytes, src.mips, src.srgb) &&
            alloc_block(&airliner_alpha_, pipe_ ? 2 * align_up(uint32_t(airliner_trail_.bytes()), 4096)
                                                : airliner_trail_.bytes(), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                        SCE_GXM_MEMORY_ATTRIB_READ, "me_trail", log_) &&
            describe_texture(&view, airliner_alpha_.base, SCE_GXM_TEXTURE_FORMAT_U8_R111,
                             src.width, src.height, src.mips, unsigned(airliner_trail_.bytes()),
                             false, "airliner trail", log_)) {
            stats_.user_bytes += airliner_alpha_.size;
            tables_.set_base(material, airliner_slot_ = int(textures_.size()));
            textures_.push_back(view);
            return;
        }
    }
    // Missing or incompatible masks cannot be drawn as an opaque white quad.
    free_block(&airliner_alpha_);
    tables_.add_flags(material, kMaterialConstantOpacity);
    if (log_) log_("render: airliner opacity unavailable, skipping trail");
}

bool Renderer::show_film(int film, const void* picture, unsigned width, unsigned height) {
    auto& view = textures_[size_t(film_first_ + film)];
    Texture next = view;
    if (!describe_texture(&next, const_cast<void*>(picture), SCE_GXM_TEXTURE_FORMAT_UBC1, width, height, 1,
                          width * height / 2, true, "screen film", log_)) return false;
    view = next;
    return true;
}

// A standalone FILM tag names the authored surface. A film with scalar
// parameters belongs to that look only. Both keep their own first picture.
void Renderer::bind_screen_films() {
    films_.begin();
    film_first_ = int(textures_.size());
    const auto& materials = tables_.materials();
    for (size_t m = 0; screen_films && m < materials.size(); ++m) {
        if (materials[m].name.find("FILM=") == std::string::npos) continue;
        MeMaterialLook look;
        std::string path;
        size_t base = 0;
        if (!look.parse(materials[m].name, &path, &base) || look.film.empty() || base >= m ||
            materials[base].name != path) continue;
        if (!look.scalars.empty()) base = m;
        if (tables_.base(base) < 0) continue;
        const int film = films_.use(look.film);
        if (film_first_ + film == int(textures_.size())) textures_.push_back(Texture(textures_[size_t(tables_.base(base))]));
        tables_.set_base(base, film_first_ + film);
    }
    for (int i = 0; i < films_.count(); ++i) {
        unsigned width = 0, height = 0;
        if (const void* picture = films_.picture(i, &width, &height)) show_film(i, picture, width, height);
    }
    films_.end(log_);
}
#endif

bool Renderer::bind_scene_textures(const SceneData& scene, const std::vector<std::string>& names,
                                    const std::vector<int>& slot_of_name) {
    tables_.publish(scene, names, slot_of_name);
    return bind_material_views();
}

bool Renderer::bind_material_views() {
    const auto& materials = tables_.materials();
    for (size_t m = 0; m < materials.size(); ++m) {
        const int slot = tables_.base(m);
        // A constant Opacity pin replaces sampled alpha. Make a
        // descriptor over the same bytes so other uses of the
        // diffuse (including masked draws) keep their own alpha.
        if (slot < 0 || !(materials[m].flags & kMaterialConstantOpacity)) continue;
        Texture view = textures_[size_t(slot)];
        auto format = sceGxmTextureGetFormat(&view.gxm);
        switch (format) {
        case SCE_GXM_TEXTURE_FORMAT_UBC1: format = SCE_GXM_TEXTURE_FORMAT_UBC1_1BGR; break;
        case SCE_GXM_TEXTURE_FORMAT_UBC2: format = SCE_GXM_TEXTURE_FORMAT_UBC2_1BGR; break;
        case SCE_GXM_TEXTURE_FORMAT_UBC3: format = SCE_GXM_TEXTURE_FORMAT_UBC3_1BGR; break;
        case SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_BGRA: format = SCE_GXM_TEXTURE_FORMAT_U8U8U8X8_BGR1; break;
        case SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB: format = SCE_GXM_TEXTURE_FORMAT_X8U8U8U8_1RGB; break;
        default: break;
        }
        if (sceGxmTextureSetFormat(&view.gxm, format) < 0) {
            error_ = "could not bind constant opacity: " + materials[m].name;
            return false;
        }
        tables_.set_base(m, int(textures_.size()));
        textures_.push_back(view);
    }
#ifdef ME_VITA
    for (size_t m = 0; m < materials.size(); ++m)
        if (MeAirlinerTrail::matches(materials[m])) bind_airliner_trail(m);
    for (size_t m = 0; m < materials.size(); ++m)
        if (materials[m].name.find(",FADE=") != std::string::npos && !create_screen_shader(log_)) return false;
    bind_screen_films();
    bind_mirrors();
#endif
    return true;
}

bool Renderer::build_ui(LogFn log, bool streamed) {
    if (ui_mem_.base && clear_vertices_) return true;
    const size_t font_bytes = size_t(kAtlasW) * kAtlasH * 4;
    const size_t ui_vertices = size_t(kMaxUiQuads) * 4 * sizeof(UiVertex) * 2;
    const size_t ui_indices = size_t(kMaxUiQuads) * 6 * sizeof(uint16_t);
    const size_t clear_indices = 6 * sizeof(uint16_t);
    const size_t clear_vertices = 4 * sizeof(UiVertex);
    const size_t upscale_vertices = 4 * sizeof(UiVertex);
    const size_t white_bytes = 8 * 8 * 4;
    const size_t contact_bytes = kContactSize * kContactSize * 4 +
                                 8 * ContactFrame::capacity * sizeof(UiVertex);
    const size_t block = font_bytes + ui_vertices + ui_indices + clear_indices +
                         clear_vertices + upscale_vertices + white_bytes + contact_bytes + 64;
    const size_t start = texture_chain_bytes(block);
    if (!alloc_block(&ui_mem_, start + (streamed ? MarkSpace::bytes : 0), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_ui", log))
        return false;
    stats_.user_bytes += ui_mem_.size;
    uint8_t* cursor = static_cast<uint8_t*>(ui_mem_.base);
    mark_space_ = streamed ? cursor + start : nullptr;
    font_data_ = cursor;
    cursor += align_up(font_bytes, 16);
    ui_vertices_[0] = cursor;
    cursor += align_up(ui_vertices / 2, 16);
    ui_vertices_[1] = cursor;
    cursor += align_up(ui_vertices / 2, 16);
    ui_indices_ = reinterpret_cast<uint16_t*>(cursor);
    cursor += align_up(ui_indices, 16);
    clear_indices_ = reinterpret_cast<uint16_t*>(cursor);
    cursor += align_up(clear_indices, 16);
    clear_vertices_ = cursor;
    cursor += align_up(clear_vertices, 16);
    upscale_vertices_ = cursor;
    cursor += align_up(upscale_vertices, 16);
    white_data_ = cursor;
    std::memset(white_data_, 255, white_bytes);
    cursor += white_bytes;
    contact_vertices_ = cursor;
    cursor += 8 * ContactFrame::capacity * sizeof(UiVertex);
    auto* contact_map = reinterpret_cast<uint32_t*>(cursor);
    for (int y = 0; y < kContactSize; ++y)
        for (int x = 0; x < kContactSize; ++x)
            contact_map[y*kContactSize+x] = uint32_t(contact_alpha(x, y)) << 24;

    // Font atlas: one 8x8 cell per ASCII 32..90, 5x7 glyph at +1,+0.
    uint8_t* atlas = static_cast<uint8_t*>(font_data_);
    std::memset(atlas, 0, font_bytes);
    for (int ch = kGlyphFirst; ch <= kGlyphLast; ++ch) {
        const int index = ch - kGlyphFirst;
        if (index >= int(sizeof kGlyphs / sizeof kGlyphs[0])) break;
        const int cx = (index % kAtlasCols) * 8;
        const int cy = (index / kAtlasCols) * 8;
        const size_t own = size_t(ch - kBannerCell);
        const auto& rows = ch >= kBannerCell && own < std::size(amr::kMeBannerLetters) ? amr::kMeBannerLetters[own].rows
                                                                                       : kGlyphs[index].rows;
        for (int row = 0; row < 7; ++row) {
            for (int col = 0; col < 5; ++col) {
                if (rows[row] & (1u << (4 - col))) {
                    uint8_t* p = atlas + ((cy + row) * kAtlasW + cx + 1 + col) * 4;
                    p[0] = p[1] = p[2] = p[3] = 255;
                }
            }
        }
    }
    // A failed texture init leaves nothing half-built: the block is released and
    // every pointer into it cleared, so a later build_ui() retries from scratch
    // and shutdown() never sees a dangling stream.
    auto release = [&] {
        stats_.user_bytes -= ui_mem_.size;
        mark_space_ = nullptr;
        free_block(&ui_mem_);
        font_data_ = white_data_ = clear_vertices_ = upscale_vertices_ = nullptr;
        contact_vertices_ = nullptr;
        ui_vertices_[0] = ui_vertices_[1] = nullptr;
        ui_indices_ = clear_indices_ = nullptr;
    };
    int rc = sceGxmTextureInitLinear(&font_texture_, font_data_,
                                     SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, kAtlasW, kAtlasH, 1);
    log_gxm(rc, "sceGxmTextureInitLinear(font)", log);
    if (rc < 0) {
        release();
        return false;
    }
    sceGxmTextureSetMinFilter(&font_texture_, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetMagFilter(&font_texture_, SCE_GXM_TEXTURE_FILTER_POINT);
    sceGxmTextureSetUAddrMode(&font_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&font_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);

    rc = sceGxmTextureInitLinear(&white_texture_, white_data_,
                                 SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, 8, 8, 1);
    log_gxm(rc, "sceGxmTextureInitLinear(white)", log);
    if (rc < 0) {
        release();
        return false;
    }

    rc = sceGxmTextureInitLinear(&contact_texture_, contact_map, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8,
                                 kContactSize, kContactSize, 1);
    if (rc < 0) {
        log_gxm(rc, "sceGxmTextureInitLinear(contact)", log);
        release();
        return false;
    }
    sceGxmTextureSetMinFilter(&contact_texture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&contact_texture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&contact_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&contact_texture_, SCE_GXM_TEXTURE_ADDR_CLAMP);

    UiVertex* clear = static_cast<UiVertex*>(clear_vertices_);
    const float z = 1.0f;
    clear[0] = {-1, -1, z, 0, 1, 0, 0, 0, 0, 0, 0};
    clear[1] = {1, -1, z, 1, 1, 0, 0, 0, 0, 0, 0};
    clear[2] = {1, 1, z, 1, 0, 0, 0, 0, 0, 0, 0};
    clear[3] = {-1, 1, z, 0, 0, 0, 0, 0, 0, 0, 0};
    // Render-scale upscale quad: NDC corners, one texture coordinate each, so
    // the scene target covers the display exactly (v0 is the target's top row
    // at the screen's top row). Built once; the UI stream is never touched.
    UiVertex* up = static_cast<UiVertex*>(upscale_vertices_);
    up[0] = {-1, 1, z, half_bits(0.0f), half_bits(0.0f), 0, 0, 0, 0, 0, 0};
    up[1] = {1, 1, z, half_bits(1.0f), half_bits(0.0f), 0, 0, 0, 0, 0, 0};
    up[2] = {1, -1, z, half_bits(1.0f), half_bits(1.0f), 0, 0, 0, 0, 0, 0};
    up[3] = {-1, -1, z, half_bits(0.0f), half_bits(1.0f), 0, 0, 0, 0, 0, 0};
    clear_indices_[0] = 0;
    clear_indices_[1] = 1;
    clear_indices_[2] = 2;
    clear_indices_[3] = 0;
    clear_indices_[4] = 2;
    clear_indices_[5] = 3;
    for (int q = 0; q < kMaxUiQuads; ++q) {
        uint16_t* idx = ui_indices_ + q * 6;
        idx[0] = uint16_t(q * 4 + 0);
        idx[1] = uint16_t(q * 4 + 1);
        idx[2] = uint16_t(q * 4 + 2);
        idx[3] = uint16_t(q * 4 + 0);
        idx[4] = uint16_t(q * 4 + 2);
        idx[5] = uint16_t(q * 4 + 3);
    }
    return true;
}

bool Renderer::make_material_shaders(const SceneData& scene, LogFn log) {
    const auto any = [&](auto test) { return std::any_of(scene.materials.begin(), scene.materials.end(), test); };
    if (!vertex_program_vc_ && any([](const SceneMaterial& m) { return m.flags & kMaterialVertexLight; })) {
        error_ = "missing vertex lighting program";
        return false;
    }
#ifdef ME_VITA
    const bool water = any([](const SceneMaterial& m) { return m.surface && m.surface->water; });
    if (water) {
        // The switches of the card, moving_surfaces and distortion, are for the other materials: water works without them.
        if ((!water_.vs && !create_water(log)) || !water_.fs[0] || !water_.fs[1]) {
            error_ = "missing water programs";
            return false;
        }
    }
    const bool fields = distortion && any([](const SceneMaterial& m) { return m.surface && m.surface->bends(); });
    if (fields || (water && water_bends)) {
        // Publish programs and both banks here. Drawing only selects a retired bank.
        if (scene_target_ && !bend_.attempted && create_distortion() && pipe_)
            bend_.use.spare = create_distortion_bank(bend_.bank[1]);
        // A streamed publication contains tables only. Its draws come from
        // the visible chunks later, when the LOD streams are uploaded.
        size_t draws = scene.draws.size();
        if (levels_) {
            for (const auto* chunk : levels_->visible()) draws += chunk->stream.draws().capacity();
            scene_draws_.reserve(draws);
            draw_centroid_.reserve(3 * draws);
        }
        bend_.draws.reserve(draws);
    }
    if (any([](const SceneMaterial& m) { return m.has_depth_gain(); }) &&
        !create_haze_shader(log)) return false;
    if (any([](const SceneMaterial& m) { return m.has_added_light(); }) &&
        !create_light_shaders(log)) return false;
#else
    (void)log;
#endif
    return true;
}

void Renderer::synchronize_scene(World& world, const StreamingState* streaming) {
    tables_.set_movers(sync_scene_bindings(tables_.bindings(), world, streaming));
}

#ifdef ME_VITA
namespace {
struct LevelAllocator final : levels::Allocator {
    size_t contiguous_free() const override {
        SceKernelFreeMemorySizeInfo mem{};
        mem.size = sizeof mem;
        return sceKernelGetFreeMemorySize(&mem) < 0 ? 0 : mem.size_phycont;
    }
    bool take(levels::Block& b) override {
        using namespace levels;
        const bool gpu = b.pool != Lod;
        const bool phy = b.memory == Memory::Contiguous;
        const bool video = b.memory == Memory::Video;
        const auto type = video ? SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW :
            phy ? (gpu ? SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW :
                         SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW) :
                  (gpu ? SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW);
        const auto size = b.reserved();
        b.id = sceKernelAllocMemBlock("me_levels", type, size, nullptr);
        if (b.id < 0) return false;
        void* base = nullptr;
        if (sceKernelGetMemBlockBase(b.id, &base) < 0 ||
            (gpu && sceGxmMapMemory(base, size, SCE_GXM_MEMORY_ATTRIB_READ) < 0)) {
            sceKernelFreeMemBlock(b.id);
            return false;
        }
        b.base = static_cast<uint8_t*>(base);
        return true;
    }
    void give(levels::Block& b) override {
        if (b.pool != levels::Lod) sceGxmUnmapMemory(b.base);
        sceKernelFreeMemBlock(b.id);
    }
};
} // namespace

bool Renderer::begin_levels(const SceneLodOptions& options, const std::string& texture_dir, LogFn log) {
    log_ = log;
    lod_options_ = options;
    if (!create_pipelines(log) || !build_ui(log)) return false;
    // Streaming has no fixed draw list. Reserve the standard mirror budget.
    if (mirror_lines && grade_mode_ == "post" && !create_mirror(log)) release_mirror();
    // Any level can bring these materials. Made here, their shaders never stop a frame of the game.
    if (!create_haze_shader(log) || !create_light_shaders(log)) return false;
    std::string ignored;
    if (!probes_.load(texture_dir + "/irradiance.probes", &ignored)) probes_ = LightProbeGrid{};
    return true;
}

void Renderer::mark_publication(int from, int to) {
    zone_timings_.publish(frame_index_ + 1, from, to, sceKernelGetProcessTimeWide());
    publications_.push_back({frame_index_ + 1, from, to});
}

bool Renderer::open_levels(const std::string& path, size_t video_limit, bool phy_lights) {
    films_.folder = path.substr(0, path.find_last_of('/')) + "/screens";
    level_allocator_ = std::make_unique<LevelAllocator>();
    levels_ = std::make_unique<levels::Resident>(*level_allocator_);
    if (!levels_->open(path, video_limit, phy_lights, lod_options_, log_, error_)) return false;
    level_views_.reset(levels_->directory().images.size());
    vertex_base_ = levels_->pools().address(levels::Vertex, {0, 1});
    index_base_ = reinterpret_cast<uint16_t*>(levels_->pools().address(levels::Index, {0, 1}));
    if (reflections) create_mirrors(path.substr(0, path.rfind('/') + 1) + "levels.mirror", levels_->directory().sources, log_);
    return vertex_base_ && index_base_;
}

// The owner has retired the previous display list. Only descriptors and
// offsets change here. Shared texture pages stay in place across a reveal.
bool Renderer::bind_levels(SceneData&& scene, const std::vector<unsigned>& ids) {
    const auto start = sceKernelGetProcessTimeWide();
    if (!make_material_shaders(scene, log_)) return false;
    const auto shaded = sceKernelGetProcessTimeWide();
    free_block(&airliner_alpha_);
    airliner_slot_ = -1;
    const auto describe = [&](unsigned id, void* base, Texture& tex) {
        const auto& t = levels_->directory().images[id].desc;
        bool known = false;
        const auto format = vtex_format(t.format, &known);
        if (!known || !describe_texture(&tex, base, format, t.width, t.height, t.levels,
                                        t.bytes, t.swizzled != 0, "levels", log_)) return false;
        if (!set_transfer(tex, t.flags)) return false;
        if (t.flags & 2) sceGxmTextureSetVAddrMode(&tex.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
        return true;
    };
    if (!level_views_.bind(ids, textures_, [&](unsigned id) { return levels_->image_data(id); },
                           [](const Texture& t) { return sceGxmTextureGetData(&t.gxm); }, describe)) {
        error_ = "invalid level texture descriptor";
        return false;
    }
    stats_.textures = int(textures_.size());
    const auto described = sceKernelGetProcessTimeWide();
    if (levels::bind_slow) {
        std::vector<int> slots(ids.size());
        std::iota(slots.begin(), slots.end(), 0);
        if (!bind_scene_textures(scene, scene.textures, slots)) return false;
    } else {
        tables_.publish_levels(std::move(scene), ids.size());
        if (!bind_material_views()) return false;
    }
    place_mirrors();
    bind_times_ = {shaded - start, described - shaded, sceKernelGetProcessTimeWide() - described};
#ifdef AMR_TEST_SWITCHES
    if (test_switch::streamed_zone_without_looks) tables_.lose_looks();
#endif
    return true;
}
#endif

bool Renderer::upload_scene(SceneData input, const std::string& texture_dir,
                            LogFn log) {
    const auto upload_start = sceKernelGetProcessTimeWide();
    SceneData scene;
    if (!batch_irradiance_scene(std::move(input), &scene, &error_, lod_options_.enabled || (qualification_ && !global_batch_))) {
        if (log) log(error_.c_str());
        return false;
    }
    log_ = log;
    if (std::FILE* marker = amr::vfs::open_stdio(AMR_VITA_DATA_ROOT "/render-audit")) {
        audit_enabled_ = true;
        std::fclose(marker);
    }
    audit_frame_ = 0;
    scene_draws_ = scene.draws;
    scene_bounds_.clear();
    if(qualification_
#ifdef ME_VITA
       || ((distortion || std::any_of(scene.materials.begin(), scene.materials.end(), [](const SceneMaterial& m) {
               return m.surface && m.surface->water; })) && !lod_options_.enabled)
#endif
    ) for(const auto& d:scene.draws) scene_bounds_.push_back(scene_draw_bounds(scene,d));
    const auto pipeline_start = sceKernelGetProcessTimeWide();
    if (!create_pipelines(log) || !make_material_shaders(scene, log)) return false;
#ifdef ME_VITA
    // Size the second view from the uploaded draws before binding the materials.
    if (mirror_lines && grade_mode_ == "post" && !create_mirror(log)) release_mirror();
#endif
    const auto buffers_start = sceKernelGetProcessTimeWide();
    stats_.vertex_bytes = scene.vertices.size() * sizeof(SceneVertex);
    stats_.index_bytes = scene.indices.size() * (lod_options_.enabled && !lod_options_.index16?sizeof(uint32_t):sizeof(uint16_t));
    // PC keeps the linked script graph resident during upload. The texture
    // and vertex arenas together fit CDRAM without a second user RAM copy.
    const bool vertex_cdram = lod_options_.vertex_cdram;
    const auto vertex_pool = vertex_cdram ? SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW
                                          : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
    if (!alloc_block(&vertex_mem_, stats_.vertex_bytes, vertex_pool,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_vertices", log))
        return false;
    // The extended W1 scene leaves little room for new kernel allocations.
    // Its 16-bit LOD stream fits in the video memory left after the textures.
    const bool index_cdram = lod_options_.enabled && lod_options_.index_cdram;
    const auto index_pool = index_cdram ? SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW
                                        : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
    if (!alloc_block(&index_mem_, stats_.index_bytes, index_pool,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_indices", log))
        return false;
    if (vertex_cdram) stats_.cdram_bytes += vertex_mem_.size;
    else stats_.user_bytes += vertex_mem_.size;
    if (index_cdram) {
        stats_.cdram_bytes += index_mem_.size;
        if (log) log("render: LOD index buffer in CDRAM");
    } else {
        stats_.user_bytes += index_mem_.size;
    }
    vertex_base_ = vertex_mem_.base;
    index_base_ = static_cast<uint16_t*>(index_mem_.base);
    const auto copy_start = sceKernelGetProcessTimeWide();
    std::memcpy(vertex_base_, scene.vertices.data(), stats_.vertex_bytes);
    if(!lod_options_.enabled) std::memcpy(index_base_, scene.indices.data(), stats_.index_bytes);
    SceneArray<uint16_t>().swap(scene.indices);
    const auto centroids_start = sceKernelGetProcessTimeWide();
    draw_centroid_.assign(scene.draws.size() * 3, 0.0f);
    for (size_t d = 0; d < scene.draws.size(); ++d) {
        const SceneDraw& draw = scene.draws[d];
        double x = 0, y = 0, z = 0;
        for (uint32_t k = 0; k < draw.vertex_count; ++k) {
            const SceneVertex& v = scene.vertices[size_t(draw.first_vertex) + k];
            x += v.x;
            y += v.y;
            z += v.z;
        }
        if (draw.vertex_count) {
            draw_centroid_[d * 3 + 0] = float(x / draw.vertex_count);
            draw_centroid_[d * 3 + 1] = float(y / draw.vertex_count);
            draw_centroid_[d * 3 + 2] = float(z / draw.vertex_count);
        }
    }
    lod_selected_ = false;
    lod_select_us_ = 0;
    // The GPU already owns the geometry. Release both host arrays before
    // opening textures so the staging buffer cannot overlap their peak.
    SceneArray<SceneVertex>().swap(scene.vertices);
    const auto texture_start = sceKernelGetProcessTimeWide();
    if (!build_textures(scene, texture_dir, log)) return false;
    const auto lod_start = sceKernelGetProcessTimeWide();
    stats_.textures_us = lod_start - texture_start;
    if (lod_options_.enabled &&
        !lod_stream_.reset(lods_, scene.draws, &draw_centroid_, lod_options_,
                           index_mem_.base, stats_.index_bytes)) {
        error_ = "LOD slices exceed the index arena or a triangle exceeds the native index range";
        if (log) log(error_.c_str());
        return false;
    }
    prepare_scene_order(lod_options_.enabled ? lod_stream_.draws() : scene_draws_);
    if (log) {
        char phases[224];
        std::snprintf(phases, sizeof phases,
                      "scene upload_ms batch=%.3f pipelines=%.3f buffers=%.3f copy=%.3f centroids=%.3f lod_reset=%.3f",
                      (pipeline_start - upload_start) / 1000., (buffers_start - pipeline_start) / 1000.,
                      (copy_start - buffers_start) / 1000., (centroids_start - copy_start) / 1000.,
                      (texture_start - centroids_start) / 1000., (sceKernelGetProcessTimeWide() - lod_start) / 1000.);
        log(phases);
    }
    if(log){char line[160];std::snprintf(line,sizeof line,"render: lod_merge %d lod_index16 %d lod_merge_extent %.3f",lod_options_.merge,lod_options_.index16,double(lod_options_.merge_extent));log(line);}
    if(log) { char line[192];std::snprintf(line,sizeof line,"render: lod %d bias %.3f clusters %u groups %u sidecar %u B",lod_options_.enabled,double(lod_options_.bias),unsigned(lods_.clusters.size()),unsigned(lods_.groups.size()),unsigned(lods_.file_bytes));log(line); }
    // Normally created by init() (the loading banner needs it first); no-op then.
    if (!build_ui(log)) return false;
    // Mirror's Edge exterior packs may ship without a probe grid.
    {
        const std::string probe_path = texture_dir + "/irradiance.probes";
        std::string perr;
        char line[224];
        if (probes_.load(probe_path, &perr)) {
            std::snprintf(line, sizeof line,
                          "render: character probes %s: %u samples, %u occupied cells, cell %.1f "
                          "uu, %u B",
                          probe_path.c_str(), unsigned(probes_.samples),
                          unsigned(probes_.occupied()), double(probes_.cell),
                          unsigned(probes_.bytes()));
        } else {
            probes_ = LightProbeGrid{};
            std::snprintf(line, sizeof line,
                          "render: character probes none (%s); %s", perr.c_str(),
                          me_post_enabled_ && char_light_ ? "using rooftop character light"
                                                         : "characters stay unlit");
        }
        if (log) log(line);
    }

    char line[192];
    std::snprintf(line, sizeof line,
                  "render: scene upload vertices %u B, indices %u B, draws %u, triangles %u",
                  unsigned(stats_.vertex_bytes), unsigned(stats_.index_bytes),
                  unsigned(scene.draws.size()), unsigned(scene.triangle_count()));
    if (log) log(line);
    return true;
}

bool Renderer::upload_character(const AliceMesh& mesh, const std::string& texture_dir,
                                LogFn log) {
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        error_ = "character mesh is empty";
        return false;
    }
    const size_t vertex_bytes = align_up(uint32_t(mesh.vertices.size() * sizeof(AliceDrawVertex)), 16);
    const size_t index_bytes = mesh.indices.size() * sizeof(uint16_t);
    if (!alloc_block(&character_mem_, vertex_bytes + index_bytes,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
                     "amr_alice", log))
        return false;
    stats_.user_bytes += character_mem_.size;
    uint8_t* cursor = static_cast<uint8_t*>(character_mem_.base);
    auto* indices = reinterpret_cast<uint16_t*>(cursor + vertex_bytes);
    std::memcpy(indices, mesh.indices.data(), index_bytes);

    // One CDRAM block holds every stored mip level of every .vtex the mesh names.
    std::vector<std::string> names;
    for (const std::string& name : mesh.textures) {
        if (name.empty()) continue;
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    size_t total = 16;
    TextureBatch batch(texture_dir, names, ".vtex", !qualification_);
    std::vector<VitaTextureChain> headers(names.size());
    int missing = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        std::string err;
        if (!batch.plan(texture_dir, names[i] + ".vtex", &headers[i], &err)) {
            ++missing;
            char line[192];
            std::snprintf(line, sizeof line, "render: alice texture %s skipped: %s",
                          names[i].c_str(), err.c_str());
            if (log) log(line);
            continue;
        }
        total += headers[i].chain_bytes;
    }
    if (!alloc_block(&character_tex_mem_, total, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_alice_tex", log)) {
        // The caller can immediately try the .vsk fallback on this owner.
        stats_.user_bytes -= character_mem_.size;
        free_block(&character_mem_);
        return false;
    }
    stats_.cdram_bytes += character_tex_mem_.size;
    character_sections_ = mesh.sections;
    character_materials_ = mesh.materials;
    character_vertex_count_ = mesh.vertices.size();
    character_vertex_base_ = cursor;
    character_index_base_ = indices;
    cursor = static_cast<uint8_t*>(character_tex_mem_.base);
    uint8_t* const end = cursor + character_tex_mem_.size;
    std::vector<int> slot_of_name(names.size(), -1);
    size_t alice_tex_bytes = 0;
    size_t alice_base_bytes = 0;
    size_t alice_levels = 0;
    size_t alice_file_bytes = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        if (!headers[i].file_bytes) continue;
        TextureData data;
        std::string err;
        if (!batch.read(texture_dir + "/" + names[i] + ".vtex", headers[i], &data, &err) ||
            data.mips.empty()) {
            char line[192];
            std::snprintf(line, sizeof line, "render: alice texture %s read failed: %s",
                          names[i].c_str(), err.c_str());
            if (log) log(line);
            continue;
        }
        if (size_t(headers[i].chain_bytes) > size_t(end - cursor)) break;
        Texture tex;
        size_t used = 0;
        if (!upload_texture_chain(data, headers[i], cursor, size_t(end - cursor), &used, &tex,
                                  names[i].c_str(), log))
            continue;
        // Kept for the character transfer flag (uTransfer.w).
        if (!set_transfer(tex, data.storage_flags())) return false;
        character_textures_.push_back(tex);
        slot_of_name[i] = int(character_textures_.size()) - 1;
        alice_tex_bytes += used;
        alice_base_bytes += size_t(headers[i].levels.front().bytes);
        alice_levels += size_t(headers[i].levels.size());
        alice_file_bytes += headers[i].file_bytes;
        cursor += align_up(uint32_t(used), 16);
    }
    {
        char chain[192];
        std::snprintf(chain, sizeof chain,
                      "render: alice texture chain %u levels, %u B uploaded, %u B base, %u B "
                      "containers",
                      unsigned(alice_levels), unsigned(alice_tex_bytes),
                      unsigned(alice_base_bytes), unsigned(alice_file_bytes));
        if (log) log(chain);
    }
    character_material_texture_.assign(character_materials_.size(), -1);
    for (size_t m = 0; m < character_materials_.size(); ++m) {
        const int ti = character_materials_[m].texture;
        if (ti < 0 || size_t(ti) >= mesh.textures.size()) continue;
        for (size_t n = 0; n < names.size(); ++n)
            if (names[n] == mesh.textures[size_t(ti)]) {
                character_material_texture_[m] = slot_of_name[n];
                break;
            }
    }
    int slots = 0;
    for (int slot : character_material_texture_) slots += slot >= 0 ? 1 : 0;
    char line[224];
    std::snprintf(line, sizeof line,
                  "render: alice upload vertices %u B (%u), indices %u B (%u), sections %u, "
                  "textures %u (%u B), textured materials %d, missing %d",
                  unsigned(vertex_bytes), unsigned(character_vertex_count_),
                  unsigned(index_bytes), unsigned(mesh.indices.size()),
                  unsigned(character_sections_.size()),
                  unsigned(character_textures_.size()), unsigned(alice_tex_bytes), slots,
                  missing);
    if (log) log(line);
    return true;
}

AliceDrawVertex* Renderer::character_vertices() {
    return static_cast<AliceDrawVertex*>(character_vertex_base_);
}

bool Renderer::upload_character_parts(const std::vector<AliceMesh>& meshes,
                                      const std::string& texture_dir, LogFn log) {
    if (meshes.empty()) return true;
    size_t vertex_bytes = 0;
    size_t index_bytes = 0;
    for (const AliceMesh& mesh : meshes) {
        vertex_bytes += align_up(uint32_t(mesh.vertices.size() * sizeof(AliceDrawVertex)), 16);
        index_bytes += align_up(uint32_t(mesh.indices.size() * sizeof(uint16_t)), 16);
    }
    if (!alloc_block(&character_parts_mem_, vertex_bytes + index_bytes,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
                     "amr_alice_parts", log))
        return false;
    stats_.user_bytes += character_parts_mem_.size;
    uint8_t* cursor = static_cast<uint8_t*>(character_parts_mem_.base);

    std::vector<std::string> names;
    for (const AliceMesh& mesh : meshes) {
        for (const std::string& name : mesh.textures) {
            if (name.empty()) continue;
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
    }
    TextureBatch batch(texture_dir, names, ".vtex", !qualification_);
    std::vector<VitaTextureChain> headers(names.size());
    size_t total = 16;
    for (size_t i = 0; i < names.size(); ++i) {
        std::string err;
        if (!batch.plan(texture_dir, names[i] + ".vtex", &headers[i], &err)) {
            char line[192];
            std::snprintf(line, sizeof line, "render: outfit texture %s skipped: %s",
                          names[i].c_str(), err.c_str());
            if (log) log(line);
            continue;
        }
        total += headers[i].chain_bytes;
    }
    if (!alloc_block(&character_parts_tex_mem_, total, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_alice_parts_tex", log)) {
        stats_.user_bytes -= character_parts_mem_.size;
        free_block(&character_parts_mem_);
        return false;
    }
    stats_.cdram_bytes += character_parts_tex_mem_.size;
    uint8_t* tcur = static_cast<uint8_t*>(character_parts_tex_mem_.base);
    uint8_t* const tend = tcur + character_parts_tex_mem_.size;
    std::vector<int> slot_of_name(names.size(), -1);
    size_t tex_bytes = 0;
    size_t base_bytes = 0;
    size_t levels = 0;
    size_t file_bytes = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        if (!headers[i].file_bytes) continue;
        TextureData data;
        std::string err;
        if (!batch.read(texture_dir + "/" + names[i] + ".vtex", headers[i], &data, &err) ||
            data.mips.empty())
            continue;
        if (size_t(headers[i].chain_bytes) > size_t(tend - tcur)) break;
        Texture tex;
        size_t used = 0;
        if (!upload_texture_chain(data, headers[i], tcur, size_t(tend - tcur), &used, &tex,
                                  names[i].c_str(), log))
            continue;
        // Kept for the character transfer flag (uTransfer.w).
        if (!set_transfer(tex, data.storage_flags())) return false;
        character_textures_.push_back(tex);
        slot_of_name[i] = int(character_textures_.size()) - 1;
        tex_bytes += used;
        base_bytes += size_t(headers[i].levels.front().bytes);
        levels += size_t(headers[i].levels.size());
        file_bytes += headers[i].file_bytes;
        tcur += align_up(uint32_t(used), 16);
    }
    {
        char chain[192];
        std::snprintf(chain, sizeof chain,
                      "render: outfit texture chain %u levels, %u B uploaded, %u B base, %u B "
                      "containers",
                      unsigned(levels), unsigned(tex_bytes), unsigned(base_bytes),
                      unsigned(file_bytes));
        if (log) log(chain);
    }

    character_parts_.clear();
    character_parts_.reserve(meshes.size());
    for (const AliceMesh& mesh : meshes) {
        CharacterPart part;
        part.vertex_count = mesh.vertices.size();
        part.vertices = reinterpret_cast<AliceDrawVertex*>(cursor);
        cursor += align_up(uint32_t(mesh.vertices.size() * sizeof(AliceDrawVertex)), 16);
        part.indices = reinterpret_cast<uint16_t*>(cursor);
        std::memcpy(part.indices, mesh.indices.data(), mesh.indices.size() * sizeof(uint16_t));
        cursor += align_up(uint32_t(mesh.indices.size() * sizeof(uint16_t)), 16);
        part.sections = mesh.sections;
        part.materials = mesh.materials;
        part.material_texture.assign(mesh.materials.size(), -1);
        for (size_t m = 0; m < mesh.materials.size(); ++m) {
            const int ti = mesh.materials[m].texture;
            if (ti < 0 || size_t(ti) >= mesh.textures.size()) continue;
            for (size_t n = 0; n < names.size(); ++n)
                if (names[n] == mesh.textures[size_t(ti)]) {
                    part.material_texture[m] = slot_of_name[n];
                    break;
                }
        }
        character_parts_.push_back(std::move(part));
    }
    char line[224];
    std::snprintf(line, sizeof line,
                  "render: outfit upload pieces %u, vertices %u B, indices %u B, textures %u "
                  "(%u B)",
                  unsigned(character_parts_.size()), unsigned(vertex_bytes),
                  unsigned(index_bytes), unsigned(names.size()), unsigned(tex_bytes));
    if (log) log(line);
    return true;
}

AliceDrawVertex* Renderer::character_part_vertices(size_t part) {
    return part < character_parts_.size() ? character_parts_[part].vertices : nullptr;
}

size_t Renderer::character_part_capacity(size_t part) const {
    return part < character_parts_.size() ? character_parts_[part].vertex_count : 0;
}

#ifdef ME_VITA
bool Renderer::create_paint_shader(LogFn log) {
    auto& p = paint_;
    if (p.fs) return true;
    if (!load_program("tex_paint_v", "app0:shaders", true, &p.vertex, log) ||
        !load_program("tex_paint_f", "app0:shaders", false, &p.fragment, log)) return false;
    const auto vertex = [&](const char* name) { return sceGxmProgramFindParameterByName(p.vertex.gxm,name); };
    const auto fragment = [&](const char* name) { return sceGxmProgramFindParameterByName(p.fragment.gxm,name); };
    const char* attributes[] = {"aPosition","aTexcoord","aNormal","aTangent"};
    SceGxmVertexAttribute attr[4]{};
    for (unsigned i = 0; i < 4; ++i) {
        const auto* param = vertex(attributes[i]);
        if (!param) return false;
        attr[i].offset = i == 0 ? 0 : 8 + 4*i;
        attr[i].format = i == 0 ? SCE_GXM_ATTRIBUTE_FORMAT_F32 : i == 1 ? SCE_GXM_ATTRIBUTE_FORMAT_F16 : SCE_GXM_ATTRIBUTE_FORMAT_U8N;
        attr[i].componentCount = i == 0 ? 3 : i == 1 ? 2 : 4;
        attr[i].regIndex = sceGxmProgramParameterGetResourceIndex(param);
    }
    const char* uniforms[] = {"wvp","uEye","uAmbient","uCharDir","uCharLamp","uGround","uSky","uUp"};
    for (unsigned i = 0; i < 8; ++i) {
        p.matrices[i] = vertex(uniforms[i]);
        if (!p.matrices[i]) return false;
    }
    p.colour = fragment("uPaint");
    p.scale = fragment("uScale");
    if (!p.colour || !p.scale) return false;
    const char* textures[] = {"diffuseMap","normalMap","specMap","envMap"};
    for (unsigned i = 0; i < 4; ++i) {
        const auto* param = fragment(textures[i]);
        if (!param) return false;
        p.sampler[i] = sceGxmProgramParameterGetResourceIndex(param);
    }
    SceGxmVertexStream stream{};
    stream.stride = sizeof(AliceDrawVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    if (sceGxmShaderPatcherCreateVertexProgram(patcher_,p.vertex.id,attr,4,&stream,1,&p.vs) < 0) return false;
    return sceGxmShaderPatcherCreateFragmentProgram(patcher_,p.fragment.id,SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE,nullptr,p.vertex.gxm,&p.fs) >= 0;
}

bool Renderer::bind_paint(const NpcMesh& mesh, const float* view, const Camera& eye, const CharacterShade& shade, float strength) {
    const auto& p = paint_;
    sceGxmSetVertexProgram(context_,p.vs);
    sceGxmSetFragmentProgram(context_,p.fs);
    void *vs = nullptr, *fs = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_,&vs) < 0 || !vs ||
        sceGxmReserveFragmentDefaultUniformBuffer(context_,&fs) < 0 || !fs) return false;
    const auto light = vertex_shade(shade,{});
    const float camera[] = {eye.x,eye.y,eye.z};
    const float* inputs[] = {view,camera,light.ambient,light.direction,light.lamp,light.ground,light.sky,light.up};
    for (unsigned i = 0; i < 8; ++i)
        sceGxmSetUniformDataF(vs,p.matrices[i],0,i == 0 ? 16 : i == 1 ? 3 : 4,inputs[i]);
    const uint32_t flags = mesh.materials[0].flags;
    const float colour[] = {loi_tint_channel(flags,0,1),loi_tint_channel(flags,1,1),loi_tint_channel(flags,2,1),strength};
    sceGxmSetUniformDataF(fs,p.colour,0,4,colour);
    sceGxmSetUniformDataF(fs,p.scale,0,1,&light.scale);
    for (unsigned i = 0; i < 3; ++i)
        sceGxmSetFragmentTexture(context_,p.sampler[i],&npc_textures_[size_t(mesh.material_texture[i])].gxm);
    return sceGxmSetFragmentTexture(context_,p.sampler[3],&mesh.paint_cube) >= 0;
}

bool Renderer::create_screen_shader(LogFn log) {
    if (screen_.fs) return true;
    auto& program = screen_.fragment;
    if (!load_program("tex_screen_f", "app0:shaders", false, &program, log)) return false;
    const auto find = [&](const char* key) { return sceGxmProgramFindParameterByName(program.gxm, key); };
    const auto *a = find("first"), *b = find("second");
    screen_.tint = find("uMix");
    if (!a || !b || !screen_.tint) { error_ = "missing screen crossfade parameters"; return false; }
    screen_.first = sceGxmProgramParameterGetResourceIndex(a);
    screen_.second = sceGxmProgramParameterGetResourceIndex(b);
    const int rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, program.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_lit_v_.gxm, &screen_.fs);
    log_gxm(rc, "CreateFragmentProgram(tex_screen)", log);
    return rc >= 0;
}

bool Renderer::create_eye_shadow_shader(LogFn log) {
    if (eye_shadow_.fs) return true;
    auto& program = eye_shadow_.fragment;
    if (!load_program("tex_eye_shadow_f", "app0:shaders", false, &program, log)) return false;
    const auto* tex = sceGxmProgramFindParameterByName(program.gxm, "tex");
    if (!tex) { error_ = "missing eye shadow sampler"; return false; }
    eye_shadow_.sampler = sceGxmProgramParameterGetResourceIndex(tex);
    const auto blend = alpha_blend_info();
    const int rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, program.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
        &blend, char_light_ ? prog_tex_char_v_.gxm : prog_tex_v_.gxm, &eye_shadow_.fs);
    log_gxm(rc, "CreateFragmentProgram(tex_eye_shadow)", log);
    return rc >= 0;
}

bool Renderer::create_fade_shader(LogFn log) {
    if (!load_program("grade_w1_lut_fade_f", "app0:shaders", false, &fade_.fragment, log)) return false;
    auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(fade_.fragment.gxm, name); };
    const auto *scene = find("tex"), *table = find("postLut");
    fade_.color = find("uFade");
    fade_.gain = find("uFadeGain");
    if (!scene || !table || !fade_.color || !fade_.gain) { error_ = "missing fade parameter"; return false; }
    fade_.scene = sceGxmProgramParameterGetResourceIndex(scene);
    fade_.table = sceGxmProgramParameterGetResourceIndex(table);
    const int rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, fade_.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
        nullptr, prog_tex_v_.gxm, &fade_.fs);
    if (rc < 0) error_ = "fade fragment patch failed";
    return rc >= 0;
}

bool Renderer::create_death_shader(LogFn log) {
    // A depth buffer with the size of the scene is read at the place of the pixel. Another size has no such texture.
    const bool reads_depth = !death_flat && scene_width_ % SCE_GXM_TILE_SIZEX == 0 &&
                             scene_height_ % SCE_GXM_TILE_SIZEY == 0;
    const char* program = reads_depth ? "grade_w1_lut_death_f" : "grade_w1_lut_death_flat_f";
    if (!load_program(program, "app0:shaders", false, &death_.fragment, log)) return false;
    auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(death_.fragment.gxm, name); };
    const auto *scene = find("tex"), *table = find("postLut"), *depth = find("depth");
    death_.terms = find("uDeath");
    death_.depth_terms = find("uDepth");
    if (!scene || !table || !death_.terms || (reads_depth && (!depth || !death_.depth_terms))) {
        error_ = "missing death parameter";
        return false;
    }
    death_.scene = sceGxmProgramParameterGetResourceIndex(scene);
    death_.table = sceGxmProgramParameterGetResourceIndex(table);
    if (reads_depth) {
        death_.depth = sceGxmProgramParameterGetResourceIndex(depth);
        if (sceGxmTextureInitTiled(&death_.depth_texture, scene_depth_mem_.base, SCE_GXM_TEXTURE_FORMAT_X8U24_SD,
                                   unsigned(scene_width_), unsigned(scene_height_), 1) < 0) {
            error_ = "scene depth texture failed";
            return false;
        }
        sceGxmTextureSetMinFilter(&death_.depth_texture, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&death_.depth_texture, SCE_GXM_TEXTURE_FILTER_POINT);
    }
    const int rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, death_.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
        nullptr, prog_tex_v_.gxm, &death_.fs);
    if (rc < 0) error_ = "death fragment patch failed";
    if (log) log(reads_depth ? "render: the picture of a death reads the depth"
                             : "render: the picture of a death is flat");
    return rc >= 0;
}

// The rectangles of ui::UiVertex with the programs that are there already: tex_vc_v and tex_f, now mixed with the frame.
// The column and the veil have programs of their own; without them the rest is still drawn.
bool Renderer::create_me_ui_programs() {
    auto& ui = me_ui_;
    if (ui.pictures) return true;
    if (!create_ui_pipeline(log_) || (!ui.vertex.id && !load_program("tex_vc_v", "app0:shaders", true, &ui.vertex, log_))) return false;
    const auto find = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm, name); };
    ui.wvp = find(ui.vertex, "wvp"), ui.emission = find(ui.vertex, "uEmission");
    const struct { const char* name; unsigned offset; SceGxmAttributeFormat format; uint8_t count; } inputs[] = {
        {"aPosition", 0, SCE_GXM_ATTRIBUTE_FORMAT_F32, 3},  // x, y, and what the matrix of MeUiGxm drops
        {"aTexcoord", offsetof(ui::UiVertex, u), SCE_GXM_ATTRIBUTE_FORMAT_F32, 2},
        {"aColor", offsetof(ui::UiVertex, color), SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4}};
    SceGxmVertexAttribute a[3]{};
    for (int i = 0; i < 3; ++i) {
        const auto* p = find(ui.vertex, inputs[i].name);
        if (!p || !ui.wvp) { error_ = "missing parameter of tex_vc_v"; return false; }
        a[i].offset = uint16_t(inputs[i].offset), a[i].format = inputs[i].format, a[i].componentCount = inputs[i].count;
        a[i].regIndex = sceGxmProgramParameterGetResourceIndex(p);
    }
    SceGxmVertexStream stream{};
    stream.stride = sizeof(ui::UiVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    int rc = ui.vs ? 0 : sceGxmShaderPatcherCreateVertexProgram(patcher_, ui.vertex.id, a, 3, &stream, 1, &ui.vs);
    log_gxm(rc, "CreateVertexProgram(interface)", log_);
    if (rc < 0) return false;
    const auto blend = alpha_blend_info();
    const auto there = [](const char* name) {
        for (const char* folder : {"app0:shaders/", AMR_VITA_DATA_ROOT "/shaders/"})
            if (std::FILE* f = amr::vfs::open_stdio((std::string(folder) + name + ".gxp").c_str())) return std::fclose(f), true;
        return false;
    };
    if (!ui.column_fs && there("ui_column_f") && load_program("ui_column_f", "app0:shaders", false, &ui.column, log_)) {
        static const char* const values[] = {"uEdges", "uField", "uSelect", "uStick"};
        static const char* const masks[] = {"tex", "texRight", "texShadow"};
        bool good = true;
        for (int i = 0; i < 4; ++i) good &= (ui.values[i] = find(ui.column, values[i])) != nullptr;
        for (int i = 0; i < 3; ++i) {
            const auto* p = find(ui.column, masks[i]);
            good &= p != nullptr;
            if (p) ui.units[i] = sceGxmProgramParameterGetResourceIndex(p);
        }
        rc = !good ? -1 : sceGxmShaderPatcherCreateFragmentProgram(patcher_, ui.column.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, &blend, ui.vertex.gxm, &ui.column_fs);
        log_gxm(rc, "CreateFragmentProgram(ui_column)", log_);
        if (rc < 0) ui.column_fs = nullptr;
    }
    if (!ui.veil_fs && there("ui_veil_f") && load_program("ui_veil_f", "app0:shaders", false, &ui.veil, log_)) {
        rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, ui.veil.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED,
            SCE_GXM_MULTISAMPLE_NONE, nullptr, prog_tex_v_.gxm, &ui.veil_fs);
        log_gxm(rc, "CreateFragmentProgram(ui_veil)", log_);
        if (rc < 0) ui.veil_fs = nullptr;
    }
    ui.tint = tint_param_, ui.cutoff = alpha_param_;
    const Program* pictures = &prog_tex_f_;
    if (open_ui && (ui.open.id || (there("tex_f_opaque") && load_program("tex_f_opaque", "app0:shaders", false, &ui.open, log_)))) {
        const auto *tint = find(ui.open, "uTint"), *tex = find(ui.open, "tex");
        if (tint && tex && sceGxmProgramParameterGetResourceIndex(tex) == texture_unit_)
            pictures = &ui.open, ui.tint = tint, ui.cutoff = nullptr;
    }
    rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, pictures->id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
        SCE_GXM_MULTISAMPLE_NONE, &blend, ui.vertex.gxm, &ui.pictures);
    log_gxm(rc, "CreateFragmentProgram(interface)", log_);
    if (rc < 0) ui.pictures = nullptr;
    return rc >= 0;
}

Renderer::MeUiResources Renderer::me_ui_resources() const {
    const auto& ui = me_ui_;
    return {context_, ui.vs, ui.pictures, ui.column_fs, ui.wvp, ui.emission, ui.tint, ui.cutoff,
            {ui.values[0], ui.values[1], ui.values[2], ui.values[3]}, &white_texture_, ui_indices_, texture_unit_,
            {ui.units[0], ui.units[1], ui.units[2]}, finished_frames_ == frame_index_};
}

bool Renderer::draw_me_ui_veil() const {
    if (!me_ui_.veil_fs) return false;
    static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    void* to = nullptr;
    sceGxmSetVertexProgram(context_, vertex_program_);
    sceGxmSetFragmentProgram(context_, me_ui_.veil_fs);
    return sceGxmReserveVertexDefaultUniformBuffer(context_, &to) >= 0 && to &&
        sceGxmSetUniformDataF(to, wvp_param_, 0, 16, identity) >= 0 &&
        sceGxmSetVertexStream(context_, 0, clear_vertices_) >= 0 &&
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, clear_indices_, 6) >= 0;
}

bool Renderer::create_haze_shader(LogFn log) {
    if (haze_.fs) return true;
    if (!load_program("tex_haze_v", "app0:shaders", true, &haze_.vertex, log) ||
        !load_program("tex_haze_f", "app0:shaders", false, &haze_.fragment, log)) return false;
    const auto* pos = sceGxmProgramFindParameterByName(haze_.vertex.gxm, "aPosition");
    haze_.wvp = sceGxmProgramFindParameterByName(haze_.vertex.gxm, "wvp");
    haze_.gain = sceGxmProgramFindParameterByName(haze_.vertex.gxm, "uGain");
    if (!pos || !haze_.wvp || !haze_.gain) { error_ = "missing haze vertex parameter"; return false; }
    SceGxmVertexAttribute a{};
    a.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    a.componentCount = 3;
    a.regIndex = sceGxmProgramParameterGetResourceIndex(pos);
    SceGxmVertexStream stream{};
    stream.stride = kVertexStride;
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    int rc = sceGxmShaderPatcherCreateVertexProgram(patcher_, haze_.vertex.id, &a, 1, &stream, 1, &haze_.vs);
    log_gxm(rc, "CreateVertexProgram(tex_haze)", log);
    if (rc < 0) return false;
    auto blend = alpha_blend_info();
    blend.colorSrc = SCE_GXM_BLEND_FACTOR_DST_COLOR;
    blend.colorDst = SCE_GXM_BLEND_FACTOR_ONE;
    blend.alphaSrc = SCE_GXM_BLEND_FACTOR_ZERO;
    blend.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    rc = sceGxmShaderPatcherCreateFragmentProgram(
        patcher_, haze_.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE,
        &blend, haze_.vertex.gxm, &haze_.fs);
    log_gxm(rc, "CreateFragmentProgram(tex_haze)", log);
    return rc >= 0;
}

bool Renderer::create_light_shaders(LogFn log) {
    static const char* const constants[] = {"wvp", "uCamera", "uLight", "uFade", "uScroll", "uGain",
                                             "uFirst", "uSecond"};
    const struct { const char *vertex, *fragment; unsigned needs; } programs[] = {
        {"tex_beam_v", beam_slow ? "tex_beam_slow_f" : "tex_beam_f", 0xf},
        {beam_slow ? "tex_beam_v" : "tex_beam_noise_v", beam_slow ? "tex_beam_noise_slow_f" : "tex_beam_noise_f",
         beam_slow ? 0x1fu : 0x3fu},
        {nullptr, "tex_add_f", 0x4}, {nullptr, "tex_waves_f", 0xc4},
        {"tex_beam_noise_v", "tex_beam_plane_f", 0x3f}};
    static_assert(std::size(programs) == sizeof(added_) / sizeof(added_[0]));
    const struct { const char* name; unsigned offset; SceGxmAttributeFormat format; uint8_t count; } inputs[] = {
        {"aPosition", 0, SCE_GXM_ATTRIBUTE_FORMAT_F32, 3}, {"aRoom", 12, SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4},
        {"aFrame", 16, SCE_GXM_ATTRIBUTE_FORMAT_S8N, 4}, {"aWalls", 20, SCE_GXM_ATTRIBUTE_FORMAT_U8N, 4}};
    const auto param = [](const Program& p, const char* name) { return sceGxmProgramFindParameterByName(p.gxm, name); };
    for (size_t i = 0; i < std::size(programs); ++i) {
        auto& kind = added_[i];
        if (kind.fs) continue;
        const auto& names = programs[i];
        if ((names.vertex && !load_program(names.vertex, "app0:shaders", true, &kind.vertex, log)) ||
            !load_program(names.fragment, "app0:shaders", false, &kind.fragment, log)) return false;
        for (int k = 0; k < LightShaders::kConstants; ++k) {
            if (names.vertex) kind.in[0][k] = param(kind.vertex, constants[k]);
            kind.in[1][k] = param(kind.fragment, constants[k]);
            if ((names.needs >> k & 1) && !kind.in[0][k] && !kind.in[1][k]) {
                error_ = std::string("missing ") + constants[k] + " in " + names.fragment;
                return false;
            }
        }
        const auto* tex = param(kind.fragment, "tex");
        if (!tex) { error_ = std::string("missing texture in ") + names.fragment; return false; }
        kind.sampler = sceGxmProgramParameterGetResourceIndex(tex);
        int rc = 0;
        if (names.vertex && !kind.vs) {
            SceGxmVertexAttribute a[4]{};
            for (int j = 0; j < 4; ++j) {
                const auto* p = param(kind.vertex, inputs[j].name);
                if (!p) { error_ = "missing beam vertex attribute"; return false; }
                a[j].offset = uint16_t(inputs[j].offset);
                a[j].format = inputs[j].format;
                a[j].componentCount = inputs[j].count;
                a[j].regIndex = sceGxmProgramParameterGetResourceIndex(p);
            }
            SceGxmVertexStream stream{};
            stream.stride = kVertexStride;
            stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
            rc = sceGxmShaderPatcherCreateVertexProgram(patcher_, kind.vertex.id, a, 4, &stream, 1, &kind.vs);
            log_gxm(rc, "CreateVertexProgram(added light)", log);
            if (rc < 0) return false;
        }
        // These programs read the frame and write the sum in its own format, so there is no blend unit in them.
        rc = sceGxmShaderPatcherCreateFragmentProgram(
            patcher_, kind.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED, SCE_GXM_MULTISAMPLE_NONE, nullptr,
            names.vertex ? kind.vertex.gxm : prog_tex_v_.gxm, &kind.fs);
        log_gxm(rc, "CreateFragmentProgram(added light)", log);
        if (rc < 0) return false;
    }
    return true;
}

// Programs, uniforms and texture of an additive surface. `delta` moves it with its actor, or is null.
bool Renderer::bind_added_light(const SceneMaterial& material, int slot, const float* wvp, const float* delta,
                                const Camera& camera, double seconds) {
    const bool beam = material.is_beam();
    const auto light = me::beam::unpack(material.flags);
    const bool plane = beam && me::beam::plane(light.kind);
    if (beam_planes_off && plane) return false;
    const auto sheet = beam || slot < 0 ? std::nullopt : me::waves::read(material.name);
    const auto& kind = added_[sheet ? 3 : !beam ? 2 : light.kind == me::beam::Kind::Cone ? 0 :
                              plane ? 4 : 1];
    if (!kind.fs) return false;
    float moved[16];
    if (delta) scene_matrix_multiply(wvp, delta, moved);
    void* buffer[2] = {};
    const bool moving=moving_surfaces && !beam && !sheet && material.surface && material.surface->motion.active();
    sceGxmSetVertexProgram(context_, beam ? kind.vs : moving ? motion_[0].vs : vertex_program_);
    sceGxmSetFragmentProgram(context_, kind.fs);
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer[0]) < 0 || !buffer[0] ||
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer[1]) < 0 || !buffer[1]) return false;
    const auto set = [&](LightShaders::Constant constant, unsigned count, const float* value) {
        for (int stage = 0; stage < 2; ++stage)
            if (kind.in[stage][constant]) sceGxmSetUniformDataF(buffer[stage], kind.in[stage][constant], 0, count, value);
    };
    if (beam) set(LightShaders::kMatrix, 16, delta ? moved : wvp);
    else if (moving) {
        ++surface_counts_.moving;
        ++surface_counts_.move_uploads;
        const auto rows=material.surface->motion.rows(surface_time_);
        sceGxmSetUniformDataF(buffer[0],motion_[0].matrix,0,16,delta ? moved : wvp);
        sceGxmSetUniformDataF(buffer[0],motion_[0].u,0,4,rows.data());
        sceGxmSetUniformDataF(buffer[0],motion_[0].v,0,4,rows.data()+4);
    } else sceGxmSetUniformDataF(buffer[0], wvp_param_, 0, 16, delta ? moved : wvp);
    float tint[4] = {0, 0, 0, light.strength};
    if (plane) tint[3] = float(light.kind == me::beam::Kind::AnimatedPlane);
    for (int k = 0; k < 3; ++k) tint[k] = material.loi_color[k] * exposure_;
    set(LightShaders::kLight, 4, tint);
    if (sheet) {
        set(LightShaders::kFirst, 4, me::waves::placed(sheet->first, seconds).data());
        set(LightShaders::kSecond, 4, me::waves::placed(sheet->second, seconds).data());
    }
    if (beam) {
        me::beam::V3 eye{camera.x, camera.y, camera.z};
        if (delta) eye = me::beam::eye_before(delta, eye);
        const float place[4] = {eye[0], eye[1], eye[2], me::beam::room_span};
        // Both planes use the card vertex path (real U, not the shaft's
        // constant 1/2). Only the animated plane pans and uses both samples.
        auto fade = me::beam::fades(light);
        if (plane) fade[2] = 1.f;
        const float gain = plane ? light.strength : me::beam::shaft_gain(light);
        set(LightShaders::kCamera, 4, place);
        set(LightShaders::kFade, 4, fade.data());
        const double time = plane ? (tint[3] ? surface_time_ : 0.) : seconds;
        set(LightShaders::kScroll, 4, me::beam::scroll(time).data());
        set(LightShaders::kGain, 1, &gain);
    }
    sceGxmSetFragmentTexture(context_, kind.sampler, slot >= 0 ? &textures_[size_t(slot)].gxm : &white_texture_);
    return true;
}

// The red of a weapon that she can take. The PC adds it in the material; here the same triangles add it to the
// picture of the weapon that has just been drawn.
void Renderer::draw_loi_glow(const NpcMesh& mesh, float amount, const float* wvp, SceGxmCullMode front) {
    const auto& kind = added_[2];
    if (!kind.fs || mesh.loi_glow.empty()) return;
    sceGxmSetVertexProgram(context_, vertex_program_);
    sceGxmSetFragmentProgram(context_, kind.fs);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetCullMode(context_, front);
    for (const auto& section : mesh.sections) {
        const int row = section.material >= 0 && size_t(section.material) < mesh.loi_glow.size()
            ? mesh.loi_glow[size_t(section.material)] : -1;
        void* buffer[2] = {};
        if (row < 0 || sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer[0]) < 0 || !buffer[0] ||
            sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer[1]) < 0 || !buffer[1]) continue;
        float light[4] = {};
        for (int k = 0; k < 3; ++k)
            light[k] = loi_glow_channel(mesh.materials[size_t(row)].flags, k) * amount * exposure_;
        sceGxmSetUniformDataF(buffer[0], wvp_param_, 0, 16, wvp);
        sceGxmSetUniformDataF(buffer[1], kind.in[1][LightShaders::kLight], 0, 4, light);
        sceGxmSetFragmentTexture(context_, kind.sampler,
                                 &npc_textures_[size_t(mesh.material_texture[size_t(row)])].gxm);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                   mesh.indices + section.first_index, section.index_count);
        ++draw_calls_;
    }
    sceGxmSetVertexProgram(context_, char_light_ ? vertex_program_char_ : vertex_program_);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_ENABLED);
}

bool Renderer::create_aircraft_shaders(LogFn log) {
    if (air_.vs && air_.fs[0] && air_.fs[1]) return true;
    if (!load_program("tex_air_v", "app0:shaders", true, &air_.vertex, log) ||
        !load_program("tex_air_f", "app0:shaders", false, &air_.rotor, log) ||
        !load_program("tex_glass_f", "app0:shaders", false, &air_.glass, log)) return false;
    auto param = [&](const char* name) { return sceGxmProgramFindParameterByName(air_.vertex.gxm, name); };
    const auto* pos = param("aPosition");
    const auto* uv = param("aTexcoord");
    const auto* normal = param("aNormal");
    air_.wvp = param("wvp");
    air_.bone = param("uBone");
    air_.camera = param("uCamera");
    air_.motion = param("uMotion");
    if (!pos || !uv || !normal || !air_.wvp || !air_.bone || !air_.camera || !air_.motion) {
        error_ = "missing aircraft vertex parameter";
        return false;
    }
    SceGxmVertexAttribute a[3]{};
    a[0].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
    a[0].componentCount = 3;
    a[0].regIndex = sceGxmProgramParameterGetResourceIndex(pos);
    a[1].offset = offsetof(AliceDrawVertex, u);
    a[1].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
    a[1].componentCount = 2;
    a[1].regIndex = sceGxmProgramParameterGetResourceIndex(uv);
    a[2].offset = offsetof(AliceDrawVertex, nx);
    a[2].format = SCE_GXM_ATTRIBUTE_FORMAT_U8N;
    a[2].componentCount = 4;
    a[2].regIndex = sceGxmProgramParameterGetResourceIndex(normal);
    SceGxmVertexStream stream{};
    stream.stride = sizeof(AliceDrawVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    int rc = sceGxmShaderPatcherCreateVertexProgram(patcher_, air_.vertex.id, a, 3, &stream, 1, &air_.vs);
    log_gxm(rc, "CreateVertexProgram(tex_air)", log);
    if (rc < 0) return false;
    const auto blend = alpha_blend_info();
    for (int i = 0; i < 2; ++i) {
        auto& program = i ? air_.glass : air_.rotor;
        const auto* tex = sceGxmProgramFindParameterByName(program.gxm, "tex");
        if (!tex) { error_ = "missing aircraft sampler"; return false; }
        air_.sampler[i] = sceGxmProgramParameterGetResourceIndex(tex);
        rc = sceGxmShaderPatcherCreateFragmentProgram(patcher_, program.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE, &blend, air_.vertex.gxm, &air_.fs[i]);
        log_gxm(rc, i ? "CreateFragmentProgram(tex_glass)" : "CreateFragmentProgram(tex_air)", log);
        if (rc < 0) return false;
    }
    return true;
}

bool Renderer::bind_aircraft_surface(uint32_t flags, int slot, const float* wvp, const Camera& camera) {
    if (slot < 0 || !air_.vs) return false;
    const bool glass = flags & kMeAircraftGlass;
    const float view[] = {camera.x, camera.y, camera.z, 1.f};
    const float reflected[] = {0, 0, 0, 1};
    const auto* movement = glass ? reflected : aircraft_.motion(flags).data();
    sceGxmSetVertexProgram(context_, air_.vs);
    sceGxmSetFragmentProgram(context_, air_.fs[glass]);
    void* buffer = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return false;
    sceGxmSetUniformDataF(buffer, air_.wvp, 0, 16, wvp);
    sceGxmSetUniformDataF(buffer, air_.bone, 0, 16, aircraft_.glass_bone.m);
    sceGxmSetUniformDataF(buffer, air_.camera, 0, 4, view);
    sceGxmSetUniformDataF(buffer, air_.motion, 0, 4, movement);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetFragmentTexture(context_, air_.sampler[glass], &npc_textures_[size_t(slot)].gxm);
    return true;
}
#endif

// The level's skeletal actors: per-instance CPU-skinned vertex streams, one
// index buffer per converted mesh. Drawn whether or not Alice is visible.
// `turned`: the triangles turn the other way, in a mirror.
void Renderer::draw_npcs(const float* wvp, const Camera& camera, int material_pass, bool turned) {
    const SceGxmCullMode front = turned ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_CW;
    const auto cull = [&](uint32_t flags) {
#ifdef ME_VITA
        return draws_inner_faces(flags) ? SCE_GXM_CULL_NONE : front;
#else
        (void)flags;
        return SCE_GXM_CULL_NONE;
#endif
    };
    if (npc_draw_ && !npc_instance_vertices_.empty() && vertex_program_char_ && !npc_meshes_.empty()) {
        sceGxmSetVertexProgram(context_, char_light_ ? vertex_program_char_ : vertex_program_);
        sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
        sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
        for (size_t instance = 0; instance < npc_instance_vertices_.size(); ++instance) {
            if (instance >= npc_instance_mesh_.size()) break;
            if (instance >= npc_instance_visible_.size() || !npc_instance_visible_[instance])
                continue;
            const int mesh = npc_instance_mesh_[instance];
            if (mesh < 0) continue;
            const NpcMesh& nm = npc_meshes_[size_t(mesh)];
            if (!nm.indices || !npc_instance_vertices_[instance]) continue;
            // A placed actor's probe light is sampled once, on the first frame
            // it is drawn; its normals arrive with the skin (skin_workers).
            if (char_light_ && !probes_.empty() && instance < npc_lights_ready_.size() &&
                !npc_lights_ready_[instance]) {
                update_npc_light(instance);
            }
            const CharacterLight& light =
                instance < npc_lights_.size() ? npc_lights_[instance] : character_light_;
            sceGxmSetVertexStream(context_, 0, npc_instance_vertices_[instance]);
            float moved[16];
            const float* view = wvp;
            Camera eye = camera;
            CharacterShade shade = npc_shades_[instance].second;
            if (npc_carry_[instance].first) {
                // The vertices are where the skin was made: bring the picture and the eye there.
                const float* c = npc_carry_[instance].second.m;
                scene_matrix_multiply(wvp, c, moved);
                view = moved;
                const float d[] = {camera.x - c[12], camera.y - c[13], camera.z - c[14]};
                eye.x = c[0] * d[0] + c[1] * d[1] + c[2] * d[2];
                eye.y = c[4] * d[0] + c[5] * d[1] + c[6] * d[2];
                eye.z = c[8] * d[0] + c[9] * d[1] + c[10] * d[2];
                for (Vec3* way : {&shade.direction, &shade.up}) {
                    const Vec3 l = *way;
                    *way = {c[0] * l.x + c[1] * l.y + c[2] * l.z, c[4] * l.x + c[5] * l.y + c[6] * l.z,
                            c[8] * l.x + c[9] * l.y + c[10] * l.z};
                }
            }
            for (int pass = 0; pass < 2; ++pass) {
                for (const AliceSection& section : nm.sections) {
                    const AliceMaterial* material = nullptr;
                    if (section.material >= 0 && size_t(section.material) < nm.materials.size())
                        material = &nm.materials[size_t(section.material)];
                    const uint32_t flags = material ? material->flags : 0;
                    const bool translucent = (flags & kAliceTranslucent) != 0;
                    if ((pass == 0) == translucent) continue;
                    if (hsr_opaque_ && material_pass != (translucent ? 2 : (flags & kAliceMasked) ? 1 : 0)) continue;
                    int slot = -1;
                    if (section.material >= 0 &&
                        size_t(section.material) < nm.material_texture.size())
                        slot = nm.material_texture[size_t(section.material)];
#ifdef ME_VITA
                    if (nm.reflective_paint && section.material == 0) {
                        if (bind_paint(nm,view,eye,npc_shades_[instance].first ? shade : character_shade(light),npc_red_[instance])) {
                            sceGxmSetCullMode(context_,cull(flags));
                            sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_ENABLED);
                            sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,
                                       nm.indices + section.first_index,section.index_count);
                            ++draw_calls_;
                        }
                        sceGxmSetVertexProgram(context_,char_light_ ? vertex_program_char_ : vertex_program_);
                        continue;
                    }
                    if (flags & (kMeAircraftGlass | kMeRotorPan | kMeRotorSpin)) {
                        if (bind_aircraft_surface(flags, slot, view, eye)) {
                            sceGxmSetCullMode(context_, cull(flags));
                            sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                                       nm.indices + section.first_index, section.index_count);
                            ++draw_calls_;
                        }
                        sceGxmSetVertexProgram(context_, char_light_ ? vertex_program_char_ : vertex_program_);
                        continue;
                    }
#endif
                    set_character_uniforms(view, light, npc_shades_[instance].first ? &shade : nullptr, material ? material->second : 0);
                    unsigned sampler = char_light_ ? char_texture_unit_ : texture_unit_;
#ifdef ME_VITA
                    const bool shadow = translucent && section.material == nm.eye_shadow;
                    if (shadow) {
                        sceGxmSetFragmentProgram(context_, eye_shadow_.fs);
                        sampler = eye_shadow_.sampler;
                        sceGxmSetCullMode(context_, front);
                    } else
#endif
                    {
                        const bool masked = flags & kAliceMasked;
                        sceGxmSetCullMode(context_, cull(flags));
                        bind_material_fragment(char_light_ ? 2 : 0, masked, translucent ? 1 : 0);
                        set_character_fragment(slot >= 0 ? 1.0f : 0.55f,
                                               slot >= 0 && npc_textures_[size_t(slot)].srgb, masked, flags,
                                               npc_red_[instance]);
                    }
                    sceGxmSetFrontDepthWriteEnable(context_, translucent ? SCE_GXM_DEPTH_WRITE_DISABLED
                                                                         : SCE_GXM_DEPTH_WRITE_ENABLED);
                    sceGxmSetFragmentTexture(context_, sampler,
                        slot >= 0 ? &npc_textures_[size_t(slot)].gxm : &white_texture_);
                    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                               nm.indices + section.first_index, section.index_count);
                    ++draw_calls_;
                }
            }
#ifdef ME_VITA
            if (npc_red_[instance] > 0.f && (!hsr_opaque_ || material_pass == 2))
                draw_loi_glow(nm, npc_red_[instance], view, front);
#endif
        }
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    }
}

bool Renderer::upload_npc_meshes(const std::vector<AliceMesh>& meshes,
                                 const std::vector<int>& instance_mesh,
                                 const std::string& texture_dir, LogFn log,
                                 const std::vector<size_t>& dynamic_capacity) {
    if (meshes.empty() || (instance_mesh.empty() && dynamic_capacity.empty())) return true;
    npc_dynamic_start_ = instance_mesh.size();
    npc_instance_capacity_.clear();
    for (int m : instance_mesh)
        npc_instance_capacity_.push_back(m >= 0 && size_t(m) < meshes.size()
            ? meshes[size_t(m)].vertices.size() : 0);
    npc_instance_capacity_.insert(npc_instance_capacity_.end(),
                                  dynamic_capacity.begin(), dynamic_capacity.end());
    size_t index_bytes = 0;
    size_t instance_bytes = 0;
    for (const AliceMesh& mesh : meshes)
        index_bytes += align_up(uint32_t(mesh.indices.size() * sizeof(uint16_t)), 16);
    std::vector<std::vector<uint16_t>> shadows(people_shadows ? meshes.size() : 0);
    for (size_t i = 0; i < shadows.size(); ++i) {
        shadows[i] = shadow_triangles(meshes[i], kShadowTriangles);
        index_bytes += align_up(uint32_t(shadows[i].size() * sizeof(uint16_t)), 16);
    }
    for (size_t count : npc_instance_capacity_)
        instance_bytes += align_up(uint32_t(count * sizeof(AliceDrawVertex)), 16);
    if (index_bytes + instance_bytes == 0) return true;
    if (!alloc_block(&npc_mem_, index_bytes + instance_bytes,
                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
                     "amr_npc", log))
        return false;
    stats_.user_bytes += npc_mem_.size;
    uint8_t* cursor = static_cast<uint8_t*>(npc_mem_.base);
    uint8_t* const end = cursor + npc_mem_.size;

    // All of the scene's NPC textures share one CDRAM block; a name that two
    // meshes use is uploaded once.
    std::vector<std::string> names;
#ifdef ME_VITA
    // Put the six swizzled chains first in the existing NPC arena. The g30
    // material table, not the file or texture dictionary order, defines XYZ.
    for (const AliceMesh& mesh : meshes) {
        if (mesh.tangents.empty()) continue;
        if (mesh.materials.size() < 9) return false;
        for (size_t face = 0; face < 6; ++face) {
            const size_t index = size_t(mesh.materials[3 + face].texture);
            if (index >= mesh.textures.size() || mesh.textures[index].empty()) return false;
            const auto& name = mesh.textures[index];
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
    }
    const size_t cube_faces = names.size();
#else
    constexpr size_t cube_faces = 0;
#endif
    for (const AliceMesh& mesh : meshes)
        for (const std::string& name : mesh.textures) {
            if (name.empty()) continue;
            if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
        }
    size_t total = 16;
    TextureBatch batch(texture_dir, names, ".vtex", !qualification_);
    std::vector<VitaTextureChain> headers(names.size());
    for (size_t i = 0; i < names.size(); ++i) {
        std::string err;
        if (batch.plan(texture_dir, names[i] + ".vtex", &headers[i], &err)) {
            // GXM aligns mipmapped BC faces of 32x32 and larger to 2 KiB.
            total += i < cube_faces ? align_up(uint32_t(headers[i].chain_bytes), 2048)
                                    : headers[i].chain_bytes;
        } else {
            char line[192];
            std::snprintf(line, sizeof line, "render: npc texture %s skipped: %s",
                          names[i].c_str(), err.c_str());
            if (log) log(line);
        }
    }
    if (!alloc_block(&npc_tex_mem_, total, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_npc_tex", log))
        return false;
    stats_.cdram_bytes += npc_tex_mem_.size;
    uint8_t* tcur = static_cast<uint8_t*>(npc_tex_mem_.base);
    uint8_t* const tend = tcur + npc_tex_mem_.size;
    std::vector<int> slot_of_name(names.size(), -1);
    size_t tex_bytes = 0;
    size_t tex_base_bytes = 0;
    size_t tex_levels = 0;
    size_t tex_file_bytes = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        if (!headers[i].file_bytes) continue;
        TextureData data;
        std::string err;
        if (!batch.read(texture_dir + "/" + names[i] + ".vtex", headers[i], &data, &err) ||
            data.mips.empty())
            continue;
        if (size_t(headers[i].chain_bytes) > size_t(tend - tcur)) break;
        Texture tex;
        size_t used = 0;
        if (!upload_texture_chain(data, headers[i], tcur, size_t(tend - tcur), &used, &tex,
                                  names[i].c_str(), log))
            continue;
        // Kept for the character transfer flag (uTransfer.w).
        if (!set_transfer(tex, data.storage_flags())) return false;
        npc_textures_.push_back(tex);
        slot_of_name[i] = int(npc_textures_.size()) - 1;
        tex_bytes += used;
        tex_base_bytes += size_t(headers[i].levels.front().bytes);
        tex_levels += size_t(headers[i].levels.size());
        tex_file_bytes += headers[i].file_bytes;
        tcur += i < cube_faces ? cube_face_stride(used, tex.width, tex.mips) : used;
    }
    {
        // The fixture sums whole .vtex files; the uploaded chain leaves their
        // headers and level-start padding behind, so both are printed.
        char chain[224];
        std::snprintf(chain, sizeof chain,
                      "render: npc texture chain %u levels, %u B uploaded, %u B base, %u B "
                      "containers",
                      unsigned(tex_levels), unsigned(tex_bytes), unsigned(tex_base_bytes),
                      unsigned(tex_file_bytes));
        if (log) log(chain);
    }

    npc_meshes_.clear();
    npc_instance_vertices_.clear();
    npc_instance_mesh_.clear();
    npc_instance_visible_.clear();
    npc_vertex_bytes_ = 0;
    for (size_t m = 0; m < meshes.size(); ++m) {
        const AliceMesh& mesh = meshes[m];
        NpcMesh nm;
        nm.index_count = mesh.indices.size();
        nm.vertex_count = mesh.vertices.size();
        nm.indices = reinterpret_cast<uint16_t*>(cursor);
        std::memcpy(nm.indices, mesh.indices.data(), nm.index_count * sizeof(uint16_t));
        cursor += align_up(uint32_t(nm.index_count * sizeof(uint16_t)), 16);
        if (m < shadows.size() && !shadows[m].empty()) {
            nm.shadow = reinterpret_cast<uint16_t*>(cursor);
            nm.shadow_count = shadows[m].size();
            std::memcpy(nm.shadow, shadows[m].data(), nm.shadow_count * sizeof(uint16_t));
            cursor += align_up(uint32_t(nm.shadow_count * sizeof(uint16_t)), 16);
        }
        nm.sections = mesh.sections;
        nm.materials = mesh.materials;
        nm.material_texture.assign(mesh.materials.size(), -1);
        for (size_t mm = 0; mm < mesh.materials.size(); ++mm) {
            const int ti = mesh.materials[mm].texture;
            if (ti < 0 || size_t(ti) >= mesh.textures.size()) continue;
            for (size_t n = 0; n < names.size(); ++n)
                if (names[n] == mesh.textures[size_t(ti)]) {
                    nm.material_texture[mm] = slot_of_name[n];
#ifdef ME_VITA
                    const uint32_t flags = mesh.materials[mm].flags;
                    // Both levels store the same graph name, with different mask IDs.
                    if ((flags & kAliceTranslucent) && mesh.materials[mm].name == "CH_Celeste.alphablend") {
                        if (slot_of_name[n] < 0 || !create_eye_shadow_shader(log)) return false;
                        nm.eye_shadow = int(mm);
                    }
                    if (flags & (kMeAircraftGlass | kMeRotorPan | kMeRotorSpin)) {
                        if (slot_of_name[n] < 0 || !create_aircraft_shaders(log)) return false;
                        if (!(flags & kMeRotorPan)) {
                            auto& gxm = npc_textures_[size_t(slot_of_name[n])].gxm;
                            sceGxmTextureSetUAddrMode(&gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
                            sceGxmTextureSetVAddrMode(&gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
                        }
                    }
#endif
                    break;
                }
        }
#ifdef ME_VITA
        for (size_t mm = 0; mm < mesh.materials.size(); ++mm) {
            const int row = loi_glow_row(mesh.materials, int(mm));
            if (row < 0 || nm.material_texture[size_t(row)] < 0) continue;
            if (!create_light_shaders(log)) return false;
            nm.loi_glow.resize(mesh.materials.size(), -1);
            nm.loi_glow[mm] = row;
        }
#endif
#ifdef ME_VITA
        if (!mesh.tangents.empty()) {
            if (nm.material_texture.size() < 9 || !create_paint_shader(log)) return false;
            for (unsigned k = 0; k < 9; ++k)
                if (nm.material_texture[k] < 0) return false;
            const auto& first = npc_textures_[size_t(nm.material_texture[3])];
            const auto format = sceGxmTextureGetFormat(&first.gxm);
            auto* base = static_cast<uint8_t*>(sceGxmTextureGetData(&first.gxm));
            const unsigned stride = cube_face_stride(first.bytes, first.width, first.mips);
            if (first.width != first.height || !gxm_pot_size(unsigned(first.width)) ||
                !base || !stride || size_t(tend - base) / stride < 6) return false;
            for (unsigned k = 0; k < 6; ++k) {
                const auto& face = npc_textures_[size_t(nm.material_texture[3 + k])];
                if (face.width != first.width || face.height != first.height ||
                    face.mips != first.mips || face.bytes != first.bytes || !face.srgb ||
                    sceGxmTextureGetType(&face.gxm) != SCE_GXM_TEXTURE_SWIZZLED ||
                    sceGxmTextureGetFormat(&face.gxm) != format ||
                    sceGxmTextureGetData(&face.gxm) != base + k * stride) return false;
            }
            // Keep GAMMA_NONE to avoid double decoding with the port's pow(2.2)
            // approximation. M_Valve_01_SK.asm uses sampler sRGB decoding instead.
            auto* cube = &nm.paint_cube;
            if (sceGxmTextureInitCube(cube, base, format, first.width, first.height, first.mips) < 0 ||
                sceGxmTextureSetMinFilter(cube, SCE_GXM_TEXTURE_FILTER_LINEAR) < 0 ||
                sceGxmTextureSetMagFilter(cube, SCE_GXM_TEXTURE_FILTER_LINEAR) < 0 ||
                sceGxmTextureSetMipFilter(cube, first.mips > 1 ? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED
                                                               : SCE_GXM_TEXTURE_MIP_FILTER_DISABLED) < 0 ||
                sceGxmTextureSetUAddrMode(cube, SCE_GXM_TEXTURE_ADDR_CLAMP) < 0 ||
                sceGxmTextureSetVAddrMode(cube, SCE_GXM_TEXTURE_ADDR_CLAMP) < 0) return false;
            nm.reflective_paint = true;
        }
#endif
        npc_meshes_.push_back(std::move(nm));
    }
    for (size_t row = 0; row < npc_instance_capacity_.size(); ++row) {
        const size_t stride = align_up(
            uint32_t(npc_instance_capacity_[row] * sizeof(AliceDrawVertex)), 16);
        if (size_t(end - cursor) < stride) return false;
        npc_instance_vertices_.push_back(stride ? reinterpret_cast<AliceDrawVertex*>(cursor) : nullptr);
        npc_instance_mesh_.push_back(row < instance_mesh.size() ? instance_mesh[row] : -1);
        cursor += stride;
        npc_vertex_bytes_ += stride;
    }
    // Nothing is drawn until the game loop has skinned a row this frame.
    npc_instance_visible_.assign(npc_instance_vertices_.size(), 0);
    char line[256];
    std::snprintf(line, sizeof line,
                  "render: npc upload meshes %u, instances %u, indices %u B, vertices %u B, "
                  "textures %u (%u B)",
                  unsigned(npc_meshes_.size()), unsigned(npc_instance_vertices_.size()),
                  unsigned(index_bytes), unsigned(npc_vertex_bytes_), unsigned(names.size()),
                  unsigned(tex_bytes));
    if (log) log(line);
    npc_lights_.assign(npc_instance_vertices_.size(), CharacterLight{});
    npc_carry_.assign(npc_instance_vertices_.size(), {});
    npc_red_.assign(npc_instance_vertices_.size(), 0.f);
    npc_shades_.assign(npc_instance_vertices_.size(), {});
    npc_shadows_.assign(npc_instance_vertices_.size(), {});
    npc_lights_ready_.assign(npc_instance_vertices_.size(), 0);
    return true;
}

AliceDrawVertex* Renderer::npc_vertices(size_t instance) {
    return instance < npc_instance_vertices_.size() ? npc_instance_vertices_[instance] : nullptr;
}

size_t Renderer::npc_vertex_capacity(size_t instance) const {
    return instance < npc_instance_capacity_.size() ? npc_instance_capacity_[instance] : 0;
}

void Renderer::set_npc_dynamic_mesh(size_t instance, int mesh, bool keep_light) {
    if (instance < npc_dynamic_start_ || instance >= npc_instance_mesh_.size()) return;
    npc_instance_mesh_[instance] = mesh >= 0 && size_t(mesh) < npc_meshes_.size() &&
        npc_meshes_[size_t(mesh)].vertex_count <= npc_vertex_capacity(instance) ? mesh : -1;
    if (!keep_light) npc_lights_ready_[instance] = 0;
}

void Renderer::set_npc_visible(const std::vector<uint8_t>& visible) {
    // Rows past the supplied flags are hidden: an unskinned row is never drawn.
    npc_instance_visible_.assign(npc_instance_vertices_.size(), 0);
    const size_t n = std::min(visible.size(), npc_instance_visible_.size());
    for (size_t i = 0; i < n; ++i) npc_instance_visible_[i] = visible[i] ? 1 : 0;
}

void Renderer::set_npc_carry(size_t instance, const Mat4* carry) {
    if (instance >= npc_carry_.size()) return;
    npc_carry_[instance].first = carry != nullptr;
    if (carry) npc_carry_[instance].second = *carry;
}

void Renderer::set_npc_red(size_t instance, float amount) {
    if (instance < npc_red_.size()) npc_red_[instance] = amount;
}

void Renderer::set_npc_shadow(size_t instance, const BodyShadow* shadow, size_t body) {
    if (instance < npc_shadows_.size()) npc_shadows_[instance] = {body, shadow ? *shadow : BodyShadow{}};
}

void Renderer::set_npc_shade(size_t instance, const CharacterShade* shade) {
    if (instance >= npc_shades_.size()) return;
    npc_shades_[instance].first = shade != nullptr;
    if (shade) npc_shades_[instance].second = *shade;
}

void Renderer::set_player_shade(const CharacterShade* arms, const CharacterShade* legs) {
    arms_shade_.first = arms != nullptr;
    legs_shade_.first = legs != nullptr;
    if (arms) arms_shade_.second = *arms;
    if (legs) legs_shade_.second = *legs;
}

void Renderer::collect_presents() {
    PresentSample sample;
    while (present_timing_.take(sample)) {
#ifdef ME_VITA
        if (levels_ && sample.flip_us && !sample.set_rc && !sample.wait_rc) {
            if (previous_flip_ && sample.flip_us - previous_flip_ > longest_flip_) {
                longest_flip_ = sample.flip_us - previous_flip_;
                longest_frame_ = sample.frame;
            }
            previous_flip_ = sample.flip_us;
            ZoneTimings::Window w;
            if (zone_timings_.shown(sample.frame, sample.flip_us, w) && log_) {
                char line[320];
                std::snprintf(line, sizeof line, "stream_zone from=E%d to=E%d request=%u shown=%u "
                              "request_us=%llu shown_us=%llu request_to_shown_ms=%.3f "
                              "longest_frame=%u longest_ms=%.3f over50=%u over100=%u",
                              w.from, w.to, w.first, sample.frame, (unsigned long long)w.request,
                              (unsigned long long)sample.flip_us, (sample.flip_us-w.request)/1000.,
                              w.worst, w.longest/1000., w.slow50, w.slow100);
                log_(line);
            }
            if (publication_cursor_ < publications_.size() &&
                sample.frame >= publications_[publication_cursor_].frame) {
                const auto& p = publications_[publication_cursor_++];
                char line[160];
                std::snprintf(line, sizeof line, "stream_shown frame=%u from=E%d to=E%d "
                              "longest_frame=%u longest_ms=%.3f",
                              sample.frame, p.from, p.to, longest_frame_, longest_flip_/1000.);
                if (log_) log_(line);
                longest_flip_ = longest_frame_ = 0;
            }
        }
#endif
        ++present_count_;
        if (sample.set_rc || sample.wait_rc) ++present_errors_;
        if (sample.valid) ++present_deltas_[std::min(sample.delta, 5u)];
        if (present_options_.log == PresentationOptions::Log::Immediate) log_present(sample);
        else if (present_options_.log == PresentationOptions::Log::Deferred) {
            if (deferred_presents_.size() < kDeferredPresents &&
                deferred_presents_.size() < deferred_presents_.capacity())
                deferred_presents_.push_back(sample);
            else ++deferred_dropped_;
        } else if (present_options_.log == PresentationOptions::Log::Cadence) {
            if (cadence_.size() < cadence_frames_ && cadence_.size() < cadence_.capacity())
                cadence_.push_back({sample.frame, sample.vcount, sample.flip_us});
            else ++deferred_dropped_;
        }
    }
}

void Renderer::log_present(const PresentSample& sample) {
    if (!log_) return;
    char line[192];
    std::snprintf(line, sizeof line,
        "render present frame %u buffer %u vcount %u delta %u valid %u vsync %u set %d wait %d",
        sample.frame, sample.buffer, sample.vcount, sample.delta, sample.valid,
        sample.vsync, sample.set_rc, sample.wait_rc);
    log_(line);
}

void Renderer::report_presents() {
    // Called only after GPU/display drain at shutdown, outside all frame/run
    // measurements. Preserve the histogram tool's existing per-frame format.
    for (const auto& sample : deferred_presents_) log_present(sample);
    if (!log_) return;
    // Log in batches after the final flip. Each triple is at most 43 bytes
    // including spaces. Keep every frame ID so gaps can be rejected offline.
    for (size_t i = 0; i < cadence_.size();) {
        char batch[1152] = "render cadence";
        size_t used = std::strlen(batch);
        const size_t end = std::min(i + 24, cadence_.size());
        for (; i < end; ++i) {
            const auto& s = cadence_[i];
            const int n = std::snprintf(batch + used, sizeof batch - used, " %u,%u,%llu",
                                        s.frame, s.vcount, s.us);
            if (n <= 0 || size_t(n) >= sizeof batch - used) {
                deferred_dropped_ += unsigned(end - i);
                batch[used] = '\0';
                break;
            }
            used += size_t(n);
        }
        i = end;
        log_(batch);
    }
    char line[256];
    std::snprintf(line, sizeof line, "render present summary count %u errors %u delta 0:%u 1:%u 2:%u 3:%u 4:%u 5plus:%u",
        present_count_, present_errors_, present_deltas_[0], present_deltas_[1], present_deltas_[2],
        present_deltas_[3], present_deltas_[4], present_deltas_[5]);
    log_(line);
    std::snprintf(line, sizeof line, "render present dropped %u", present_timing_.dropped() + deferred_dropped_);
    log_(line);
    std::snprintf(line, sizeof line, "render wait accounting calls %u observer_collect_ms %.3f present_collect_ms %.3f (totals; deferred output excluded)",
                  wait_calls_, observer_collect_ms_, present_collect_ms_);
    log_(line);
}

void Renderer::reset_frame_metrics() {
    if (context_) {
        sceGxmFinish(context_);
        sceGxmDisplayQueueFinish();
    }
    waited_previous_frame_ = true;
    wait_calls_ = 0;
    observer_collect_ms_ = 0;
    present_collect_ms_ = 0;
    display_wait_ms_ = 0;
    finish_wait_ms_ = 0;
}

void Renderer::wait_previous_frame() {
    if (!context_) return;
    // A/B pre-CS queue retirement versus CS's asynchronous display queue.
    // Neither mode removes the final-scene sync: it protects both readiness
    // for display and ownership when this physical buffer is reused.
    const uint64_t start = sceKernelGetProcessTimeWide();
    if (present_options_.sync == PresentationOptions::Sync::Queue) sceGxmDisplayQueueFinish();
    const uint64_t display_done = sceKernelGetProcessTimeWide();
    sceGxmFinish(context_);
    finished_frames_ = frame_index_;
    const uint64_t finish_done = sceKernelGetProcessTimeWide();
#ifdef ME_VITA
    if (pipe_) pipe_->serial.complete(frame_index_);
    pipe_times_.finish.add(finish_done - display_done);
#endif
    display_wait_ms_ = present_options_.sync == PresentationOptions::Sync::Queue ?
        double(display_done - start) / 1000.0 : 0;
    finish_wait_ms_ = double(finish_done - display_done) / 1000.0;
    gpu_timing_.collect();
    gpu_scenes_.collect();
    if (particle_probe_pending_ && log_ && (frame_index_ <= 2 || frame_index_ % 30 == 0)) {
        char line[256];
        std::snprintf(line, sizeof line, "particle probe f%u pixels %.0f ring_bytes %u copy_us %u "
            "vertex_ms %.4f fragment_ms %.4f finish_wait_ms %.4f valid %d",
            frame_index_, particle_probe_pixels_, unsigned(particle_probe_bytes_),
            unsigned(particle_copy_us_), gpu_timing_.valid()?gpu_timing_.vertex_ms():0,
            gpu_timing_.valid()?gpu_timing_.fragment_ms():0, finish_wait_ms_, int(gpu_timing_.valid()));
        log_(line);
    }
    particle_probe_pending_ = false;
    const uint64_t observed = sceKernelGetProcessTimeWide();
    collect_presents();
    const uint64_t collected = sceKernelGetProcessTimeWide();
    ++wait_calls_;
    observer_collect_ms_ += double(observed - finish_done) / 1000.0;
    present_collect_ms_ += double(collected - observed) / 1000.0;
    waited_previous_frame_ = true;
}

bool Renderer::set_vertex_matrix(const float m[16], bool lit, bool vertex_light, float emission) {
    void* buffer = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return false;
    const auto* param = vertex_light ? vc_wvp_param_ : lit ? lit_wvp_param_ : wvp_param_;
    bool written = sceGxmSetUniformDataF(buffer, param, 0, 16, m) >= 0;
    if (vertex_light && vc_emission_param_)
        written &= sceGxmSetUniformDataF(buffer, vc_emission_param_, 0, 1, &emission) >= 0;
    return written;
}

void Renderer::create_half_scene(const SceGxmBlendInfo* const* blends, LogFn log) {
    half_ready_ = [&] {
        for (int srgb = 0; srgb < 2; ++srgb) {
            auto& h = half_[srgb];
            if (!load_program(srgb ? "tex_lit_half_srgb_f" : "tex_lit_half_f", "app0:shaders", false, &h.program, log)) return false;
            const auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(h.program.gxm, name); };
            const auto *image = find("tex"), *light = find("texLm");
            h.tint = find("uTint");
            h.direction = find("uDirTint");
            if (!h.tint || !h.direction || !image || !light || sceGxmProgramIsDiscardUsed(h.program.gxm) ||
                sceGxmProgramParameterGetResourceIndex(image) != texture_unit_ ||
                sceGxmProgramParameterGetResourceIndex(light) != lm_texture_unit_) return false;
            for (int b = 0; b < 4; ++b)
                if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, h.program.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                        SCE_GXM_MULTISAMPLE_NONE, blends[b], prog_tex_lit_v_.gxm, &h.patched[b]) < 0) return false;
        }
        return true;
    }();
    if (!half_ready_) error_.clear();
    if (log) log(half_ready_ ? "render: scene pixels in half" : "render: scene pixels in half refused, the usual program stays");
}

#ifdef ME_VITA
bool Renderer::create_emission_programs(LogFn log) {
    auto& p = emission_;
    if (!load_program("tex_emission_v", "app0:shaders", true, &p.vertex, log) ||
        !load_program("tex_emission_f", "app0:shaders", false, &p.fragment, log)) return false;
    const auto vertex = [&](const char* name) { return sceGxmProgramFindParameterByName(p.vertex.gxm, name); };
    const auto fragment = [&](const char* name) { return sceGxmProgramFindParameterByName(p.fragment.gxm, name); };
    p.wvp = vertex("wvp");
    p.control = fragment("uControl");
    p.gain = fragment("uGain");
    if (!p.wvp || !p.control || !p.gain || sceGxmProgramIsDiscardUsed(p.fragment.gxm)) return false;
    const char* names[] = {"tex", "texLm", "texExtra"};
    for (int i = 0; i < 3; ++i) {
        const auto* sampler = fragment(names[i]);
        if (!sampler) return false;
        p.sampler[i] = sceGxmProgramParameterGetResourceIndex(sampler);
    }
    const char* fields[] = {"aPosition", "aTexcoord", "aColor", "aLightmap"};
    const unsigned offsets[] = {0, 12, 16, 20}, counts[] = {3, 2, 4, 2};
    const SceGxmAttributeFormat formats[] = {SCE_GXM_ATTRIBUTE_FORMAT_F32, SCE_GXM_ATTRIBUTE_FORMAT_F16,
                                            SCE_GXM_ATTRIBUTE_FORMAT_U8N, SCE_GXM_ATTRIBUTE_FORMAT_F16};
    SceGxmVertexAttribute attributes[4]{};
    for (int i = 0; i < 4; ++i) {
        const auto* field = vertex(fields[i]);
        if (!field) return false;
        attributes[i].offset = uint16_t(offsets[i]);
        attributes[i].format = uint8_t(formats[i]);
        attributes[i].componentCount = uint8_t(counts[i]);
        attributes[i].regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(field));
    }
    SceGxmVertexStream stream{};
    stream.stride = kVertexStride;
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    return sceGxmShaderPatcherCreateVertexProgram(patcher_, p.vertex.id, attributes, 4, &stream, 1, &p.vs) >= 0 &&
           sceGxmShaderPatcherCreateFragmentProgram(patcher_, p.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
               SCE_GXM_MULTISAMPLE_NONE, nullptr, p.vertex.gxm, &p.fs) >= 0;
}

bool Renderer::bind_emission(const DepthEmission& e, int slot, const float* wvp, const float* delta) {
    const auto& p = emission_;
    const int slots[] = {slot, e.texture, e.addition >= 0 ? e.addition : slot};
    for (int s : slots) if (s < 0 || size_t(s) >= textures_.size()) return false;
    sceGxmSetVertexProgram(context_, p.vs);
    sceGxmSetFragmentProgram(context_, p.fs);
    for (int i = 0; i < 3; ++i) sceGxmSetFragmentTexture(context_, p.sampler[i], &textures_[size_t(slots[i])].gxm);
    float moved[16];
    if (delta) scene_matrix_multiply(wvp, delta, moved);
    void* buffer = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return false;
    sceGxmSetUniformDataF(buffer, p.wvp, 0, 16, delta ? moved : wvp);
    const float control[] = {e.rate, float(e.mode == DepthEmission::Shared), float(e.mode != DepthEmission::Independent)};
    const float gain[] = {e.base, e.image, e.addition >= 0 ? e.extra : 0.f, exposure_};
    buffer = nullptr;
    if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return false;
    sceGxmSetUniformDataF(buffer, p.control, 0, 3, control);
    sceGxmSetUniformDataF(buffer, p.gain, 0, 4, gain);
    return true;
}
#endif

void Renderer::create_lamp_programs(LogFn log) {
    lamp_.ready = [&] {
        for (int light = 0; light < 2; ++light) {
            auto& v = lamp_.vertex[light];
            if (!load_program(light ? "tex_vc_lamp_v" : "tex_lit_lamp_v", "app0:shaders", true, &v.program, log)) return false;
            const auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(v.program.gxm, name); };
            const SceGxmProgramParameter* fields[3] = {find("aPosition"), find("aTexcoord"), find(light ? "aColor" : "aLightmap")};
            v.wvp = find("wvp");
            v.place = find("uLampPlace");
            v.emission = find("uEmission");
            if (!fields[0] || !fields[1] || !fields[2] || !v.wvp || !v.place || (light && !v.emission)) return false;
            // The vertices of tex_lit_v and tex_vc_v.
            const SceGxmAttributeFormat formats[3] = {SCE_GXM_ATTRIBUTE_FORMAT_F32, SCE_GXM_ATTRIBUTE_FORMAT_F16,
                                                      light ? SCE_GXM_ATTRIBUTE_FORMAT_F16 : SCE_GXM_ATTRIBUTE_FORMAT_F32};
            const unsigned offsets[3] = {0, 12, 16}, counts[3] = {3, 2, light ? 4u : 2u};
            SceGxmVertexAttribute attributes[3]{};
            for (int k = 0; k < 3; ++k) {
                attributes[k].offset = uint16_t(offsets[k]);
                attributes[k].format = uint8_t(formats[k]);
                attributes[k].componentCount = uint8_t(counts[k]);
                attributes[k].regIndex = uint16_t(sceGxmProgramParameterGetResourceIndex(fields[k]));
            }
            SceGxmVertexStream stream{};
            stream.stride = kVertexStride;
            stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
            if (sceGxmShaderPatcherCreateVertexProgram(patcher_, v.program.id, attributes, 3, &stream, 1, &v.vs) < 0) return false;
        }
        const char* names[3] = {"tex_lit_lamp_f", "tex_lit_lamp_srgb_f", "tex_vc_lamp_f"};
        for (int k = 0; k < 3; ++k) {
            auto& f = lamp_.fragment[k];
            if (!load_program(names[k], "app0:shaders", false, &f.program, log)) return false;
            const auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(f.program.gxm, name); };
            const auto *image = find("tex"), *light = find("texLm");
            f.tint = find("uTint");
            f.direction = find("uDirTint");
            f.colour = find("uLampColour");
            f.cone = find("uLampCone");
            if (!f.tint || !f.colour || !f.cone || !image || sceGxmProgramIsDiscardUsed(f.program.gxm) ||
                sceGxmProgramParameterGetResourceIndex(image) != texture_unit_ ||
                (k < 2 && (!f.direction || !light || sceGxmProgramParameterGetResourceIndex(light) != lm_texture_unit_)))
                return false;
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, f.program.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                    SCE_GXM_MULTISAMPLE_NONE, nullptr, lamp_.vertex[k == 2].program.gxm, &f.fs) < 0) return false;
        }
        return true;
    }();
    if (!lamp_.ready) error_.clear();
    if (log) log(lamp_.ready ? "render: scene lamps on walls" : "render: scene lamps on walls refused, the walls keep their baked light");
}

int Renderer::lamp_for(size_t draw, uint32_t channels) {
#ifdef ME_VITA
    if (levels_) {
        const auto [stream, own] = levels_->source(draw);
        return LampChoice(scene_lamps_, *stream, own, channels).lamp;
    }
#endif
    return LampChoice(scene_lamps_, lod_stream_, draw, channels).lamp;
}

void Renderer::set_lamp(const me::PlacedLight& lamp, bool vertex_light, bool srgb, const float wvp[16], float emission,
                        const float tint[4]) {
    const LampTerms terms(lamp);
    const auto& v = lamp_.vertex[vertex_light];
    const auto& f = lamp_.fragment[vertex_light ? 2 : srgb];
    void* buffer = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) >= 0 && buffer) {
        sceGxmSetUniformDataF(buffer, v.wvp, 0, 16, wvp);
        sceGxmSetUniformDataF(buffer, v.place, 0, 4, terms.place);
        if (vertex_light) sceGxmSetUniformDataF(buffer, v.emission, 0, 1, &emission);
    }
    buffer = nullptr;
    if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return;
    const float direction[4] = {emission, 0, 0, 1};
    sceGxmSetUniformDataF(buffer, f.tint, 0, 4, tint);
    if (!vertex_light) sceGxmSetUniformDataF(buffer, f.direction, 0, 4, direction);
    sceGxmSetUniformDataF(buffer, f.colour, 0, 4, terms.colour);
    sceGxmSetUniformDataF(buffer, f.cone, 0, 4, terms.cone);
}

SceGxmFragmentProgram* Renderer::material_fragment_program(int family, bool masked, int blend) const {
    if (hsr_opaque_ && !masked) return (family == 1 ? *lit_ : hsr_[family]).patched[blend];
    SceGxmFragmentProgram* legacy[3][4] = {
        {fragment_opaque_, fragment_blend_, fragment_additive_, fragment_modulate_},
        {fragment_lit_opaque_, fragment_lit_blend_, fragment_lit_additive_, fragment_lit_modulate_},
        {fragment_char_opaque_, fragment_char_blend_, fragment_char_blend_, fragment_char_blend_}};
    return legacy[family][blend];
}

void Renderer::bind_material_fragment(int family, bool masked, int blend) {
    active_hsr_ = hsr_opaque_ && !masked;
    sceGxmSetFragmentProgram(context_, material_fragment_program(family, masked, blend));
}

void Renderer::set_fragment_tint(const float c[4], bool masked) {
    void* buffer = nullptr;
    if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return;
    sceGxmSetUniformDataF(buffer, active_hsr_ ? hsr_[0].tint : tint_param_, 0, 4, c);
    const float cutoff = masked ? 0.5f : -1.0f;
    if (!active_hsr_) sceGxmSetUniformDataF(buffer, alpha_param_, 0, 1, &cutoff);
}

void Renderer::set_character_uniforms(const float m[16], const CharacterLight& sampled, const CharacterShade* shade, uint32_t second) {
    char_scale_ = 1;  // so that no way out of here keeps that of somebody else
    if (!char_light_) { set_vertex_matrix(m, false); return; }
    void* buffer = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return;
    const VertexShade light = vertex_shade(shade ? *shade
        : character_shade(me_post_enabled_ && probes_.empty() ? kRooftopLight : sampled), second_light(second));
    char_scale_ = light.scale;
    sceGxmSetUniformDataF(buffer, char_wvp_param_, 0, 16, m);
    sceGxmSetUniformDataF(buffer, char_ambient_param_, 0, 4, light.ambient);
    sceGxmSetUniformDataF(buffer, char_dir_param_, 0, 4, light.direction);
    sceGxmSetUniformDataF(buffer, char_lamp_param_, 0, 4, light.lamp);
    sceGxmSetUniformDataF(buffer, char_ground_param_, 0, 4, light.ground);
    sceGxmSetUniformDataF(buffer, char_sky_param_, 0, 4, light.sky);
    sceGxmSetUniformDataF(buffer, char_up_param_, 0, 4, light.up);
}

void Renderer::set_character_fragment(float tint, bool srgb, bool masked, uint32_t flags, float red) {
    tint *= char_scale_;
    const float c[4] = {tint * loi_tint_channel(flags, 0, red), tint * loi_tint_channel(flags, 1, red),
                        tint * loi_tint_channel(flags, 2, red), 1.0f};
    if (!char_light_) {
        set_fragment_tint(c, masked); return;
    }
    void* buffer = nullptr;
    if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return;
    sceGxmSetUniformDataF(buffer, active_hsr_ ? hsr_[2].tint : char_tint_param_, 0, 4, c);
    const float transfer[4] = {0, 0, 0, srgb ? 1.0f : 0.0f};
    sceGxmSetUniformDataF(buffer, active_hsr_ ? hsr_[2].transfer : char_transfer_param_, 0, 4, transfer);
    const float cutoff = masked ? 0.5f : -1.0f;
    if (!active_hsr_) sceGxmSetUniformDataF(buffer, char_alpha_param_, 0, 1, &cutoff);
}

bool Renderer::character_bounds(const AliceDrawVertex* vertices, size_t count, float center[3],
                               float extent[3]) const {
    if (!vertices || count == 0) return false;
    // A strided sample is enough for a light query and costs a few dozen reads
    // of uncached memory per frame instead of a full pass.
    const size_t step = std::max<size_t>(1, count / 24);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    size_t used = 0;
    for (size_t i = 0; i < count; i += step) {
        const AliceDrawVertex& v = vertices[i];
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) continue;
        const float p[3] = {v.x, v.y, v.z};
        if (p[0] == 0.0f && p[1] == 0.0f && p[2] == 0.0f) continue;
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], p[k]);
            hi[k] = std::max(hi[k], p[k]);
        }
        ++used;
    }
    if (!used) return false;
    for (int k = 0; k < 3; ++k) {
        center[k] = 0.5f * (lo[k] + hi[k]);
        extent[k] = 0.5f * (hi[k] - lo[k]);
    }
    return true;
}

void Renderer::update_character_light(const AliceDrawVertex* vertices, size_t count) {
    float center[3], extent[3];
    if (probes_.empty()) return;
    if (!character_bounds(vertices, count, center, extent)) return;
    character_light_ = character_light_from_grid(probes_, center, extent);
}

void Renderer::update_npc_light(size_t instance) {
    if (probes_.empty() || instance >= npc_instance_vertices_.size() ||
        instance >= npc_lights_.size() || instance >= npc_instance_mesh_.size())
        return;
    const int mesh = npc_instance_mesh_[instance];
    if (mesh < 0) return;
    const NpcMesh& nm = npc_meshes_[size_t(mesh)];
    float center[3], extent[3];
    if (!character_bounds(npc_instance_vertices_[instance], nm.vertex_count, center, extent)) return;
    npc_lights_[instance] = character_light_from_grid(probes_, center, extent);
    if (instance < npc_lights_ready_.size()) npc_lights_ready_[instance] = 1;
}

// The skin path writes each vertex's position, UVs and its packed bind normal
// rotated by the same palette (alice_file.h, skin_workers.cpp), so the vertex
// buffer is only ever written. Nothing here reads it back or walks triangles.
void Renderer::set_fragment_tints(const float c[4], const float lm[4], const float direction[4], bool masked) {
    void* buffer = nullptr;
    if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return;
    sceGxmSetUniformDataF(buffer, active_hsr_ ? lit_->tint : lit_tint_param_, 0, 4, c);
    if (const auto* flags = active_hsr_ ? lit_->lm : lm_tint_param_) sceGxmSetUniformDataF(buffer, flags, 0, 4, lm);
    sceGxmSetUniformDataF(buffer, active_hsr_ ? lit_->direction : dir_tint_param_, 0, 4, direction);
    const float cutoff = masked ? 0.5f : -1.0f;
    if (!active_hsr_) sceGxmSetUniformDataF(buffer, lit_alpha_param_, 0, 1, &cutoff);
}

void Renderer::set_identity_wvp() {
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    set_vertex_matrix(identity);
}

void Renderer::set_ui_wvp() {
    const float w = float(width_), h = float(height_);
    const float ortho[16] = {
        2.0f / w, 0, 0, 0,
        0, -2.0f / h, 0, 0,
        0, 0, 1, 0,
        -1, 1, 0, 1,
    };
    set_vertex_matrix(ortho);
}

void Renderer::draw_text(float x, float y, float scale, const char* text, float r, float g,
                         float b, float center_width) {
    if (!text || !ui_vertices_[ui_frame_]) return;
    UiVertex* out = static_cast<UiVertex*>(ui_vertices_[ui_frame_]);
    // One draw for the whole block: every line shares this frame's UI stream.
    auto line_x = [&](const char* line) {
        if (center_width <= 0.0f) return x;
        size_t n = 0;
        while (line[n] && line[n] != '\n') ++n;
        return x + std::max(0.0f, (center_width - float(n) * 8.0f * scale) * 0.5f);
    };
    int quads = 0;
    float cx = line_x(text);
    float cy = y;
    for (const char* p = text; *p && quads < kMaxUiQuads; ++p) {
        char ch = *p;
        if (ch == '\n') {
            cx = line_x(p + 1);
            cy += 10.0f * scale;
            continue;
        }
        if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
        if (uint8_t(ch) - 1u < std::size(amr::kMeBannerLetters)) ch = char(kBannerCell + ch - 1);
        else if (ch < kGlyphFirst || ch > kGlyphLast || uint8_t(ch) - unsigned(kBannerCell) < std::size(amr::kMeBannerLetters)) ch = ' ';
        const int index = ch - kGlyphFirst;
        const float u0 = float((index % kAtlasCols) * 8) / kAtlasW;
        const float v0 = float((index / kAtlasCols) * 8) / kAtlasH;
        const float u1 = u0 + 8.0f / kAtlasW;
        const float v1 = v0 + 8.0f / kAtlasH;
        const float x0 = cx, x1 = cx + 8.0f * scale;
        const float y0 = cy, y1 = cy + 8.0f * scale;
        UiVertex* q = out + quads * 4;
        q[0] = {x0, y0, 0, half_bits(u0), half_bits(v0), 0, 0, 0, 0, 0, 0};
        q[1] = {x1, y0, 0, half_bits(u1), half_bits(v0), 0, 0, 0, 0, 0, 0};
        q[2] = {x1, y1, 0, half_bits(u1), half_bits(v1), 0, 0, 0, 0, 0, 0};
        q[3] = {x0, y1, 0, half_bits(u0), half_bits(v1), 0, 0, 0, 0, 0, 0};
        cx = x1;
        ++quads;
    }
    if (quads > 0) {
        const float tint[4] = {r, g, b, 1.0f};
        set_fragment_tint(tint);
        sceGxmSetFragmentTexture(context_, texture_unit_, &font_texture_);
        sceGxmSetVertexStream(context_, 0, out);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                   ui_indices_, unsigned(quads) * 6);
        ++draw_calls_;
    }
}

bool Renderer::load_ui(const std::string& path) {
    ui_staging_.reset();
    ui_pages_.clear();
    ui_resident_.clear();
    ui_sticky_.clear();
    ui_draws_.clear();
    ui_load_error_.clear();
    ui_atlas_error_logged_ = false;
    ui_hud_uploaded_ = false;
    // A new image invalidates any completed or failed prewarm: re-arm it (for
    // the last requested language) if it was ever armed, else stay Off.
    ui_prewarm_done_lang_.clear();
    if (ui_prewarm_ != UiPrewarm::Off) ui_prewarm_ = UiPrewarm::Pending;
    try {
        ui_staging_ = std::make_unique<UiStaging>(path);
        return true;
    } catch (const std::exception& e) {
        ui_load_error_ = std::string("native UI: ") + e.what();
        if (log_) log_(ui_load_error_.c_str());
        return false;
    }
}

bool Renderer::ui_ready() const {
    // Published CPU layout is not enough: every pinned HUD page must currently
    // reside in the CDRAM atlas with a bound texture (not merely once in the past).
    if (!ui_load_error_.empty() || !ui_staging_ || !ui_hud_uploaded_) return false;
    const auto* layout = ui_staging_->layout();
    if (!layout) return false;
    for (uint16_t id : layout->pinned_pages())
        if (id >= ui_pages_.size() || !ui_pages_[id].ready) return false;
    return true;
}

bool Renderer::ui_failed() const {
    // load_ui() errors and HUD CDRAM/bind failures (fail_ui()).
    if (!ui_load_error_.empty()) return true;
    // The worker publishes the layout only after the index and the pinned
    // pages staged; a failure before that point is permanent.
    return ui_staging_ && !ui_staging_->layout() && ui_staging_->error();
}

const char* Renderer::ui_error() const {
    if (!ui_load_error_.empty()) return ui_load_error_.c_str();
    if (ui_staging_)
        if (const auto* error = ui_staging_->error()) return error->c_str();
    return "";
}

void Renderer::prewarm_ui_pages(const std::string& language) {
    const std::string next = language.empty() ? std::string("INT") : language;
    const bool lang_changed = next != ui_prewarm_language_;
    ui_prewarm_language_ = next;
    // Done for this very language: nothing to do. Anything else (never armed,
    // failed, in progress, or done for another language) (re)arms it.
    if (ui_prewarm_ == UiPrewarm::Done && ui_prewarm_done_lang_ == ui_prewarm_language_) return;
    if (lang_changed && ui_staging_) {
        if (const auto* layout = ui_staging_->layout())
            ui_sticky_ = layout->pinned_pages();
        else
            ui_sticky_.clear();
    }
    ui_prewarm_ = UiPrewarm::Pending;
}

void Renderer::fail_ui(const std::string& reason) {
    ui_draws_.clear();
    if (!ui_load_error_.empty()) return;  // keep the first fatal reason
    ui_load_error_ = reason;
    if (log_) log_(ui_load_error_.c_str());
}

void Renderer::upload_ui_hud() {
    if (ui_hud_uploaded_ || !ui_load_error_.empty()) return;
    const auto* layout = ui_staging_->layout();
    if (!layout) return;
    const std::vector<uint16_t> pinned = layout->pinned_pages();
    // The worker publishes the layout only after the pinned pages staged.
    for (uint16_t id : pinned)
        if (!ui_pages_[id].ready && !ui_staging_->pixels(id)) {
            fail_ui("native UI: pinned HUD page not staged");
            return;
        }
    if (!ensure_ui_atlas()) {
        fail_ui("native UI: CDRAM arena allocation failed (HUD atlas)");
        return;
    }
    size_t uploaded = 0;
    for (uint16_t id : pinned) {
        // Sticky first: the prewarm and large menus evict from the back, so the
        // HUD pages are the last to leave.
        if (std::find(ui_sticky_.begin(), ui_sticky_.end(), id) == ui_sticky_.end())
            ui_sticky_.insert(ui_sticky_.begin(), id);
        if (ui_pages_[id].ready) continue;
        if (!place_ui_page(id, ui_staging_->pixels(id))) {
            char line[96];
            std::snprintf(line, sizeof line,
                          "native UI: HUD page %u CDRAM upload/texture bind failed", unsigned(id));
            fail_ui(line);
            return;
        }
        uploaded += layout->page(id).bytes;
    }
    ui_hud_uploaded_ = true;
    if (log_) {
        char line[128];
        std::snprintf(line, sizeof line,
                      "native UI: HUD resident, %u pinned pages, %u B uploaded to CDRAM",
                      unsigned(pinned.size()), unsigned(uploaded));
        log_(line);
    }
}

bool Renderer::ensure_ui_atlas() {
    if (ui_atlas_mem_.base) return true;
    constexpr size_t budget = 3 * 1024 * 1024;
    if (!alloc_block(&ui_atlas_mem_, budget, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_aui", log_))
        return false;
    stats_.cdram_bytes += ui_atlas_mem_.size;
    return true;
}

bool Renderer::place_ui_page(uint16_t id, const uint8_t* pixels, size_t* bytes_copied) {
    // The previous GPU use has retired (draw_frame / present_loading_banner wait
    // first), so resident ranges may move and free ranges may be rewritten.
    constexpr size_t budget = 3 * 1024 * 1024;
    const auto* layout = ui_staging_->layout();
    auto extent = [&](uint16_t page) {
        return size_t(align_up(layout->page(page).bytes, SCE_GXM_TEXTURE_ALIGNMENT));
    };
    auto& resident = ui_resident_;
    auto* arena = static_cast<uint8_t*>(ui_atlas_mem_.base);
    size_t offset = 0;
    auto slot = resident.begin();
    for (; slot != resident.end(); ++slot) {
        const size_t next = ui_pages_[*slot].offset;
        if (offset + extent(id) <= next) break;
        offset = next + extent(*slot);
    }
    if (offset + extent(id) > budget) {
        // Fragmentation can prevent a fit even within the byte budget.
        // Compact the retained GPU bytes without a second upload.
        offset = 0;
        for (uint16_t kept : resident) {
            auto& entry = ui_pages_[kept];
            if (offset != entry.offset) {
                const size_t size = layout->page(kept).bytes;
                if (const auto* source = ui_staging_->pixels(kept)) {
                    std::memcpy(arena + offset, source, size);
                    if (bytes_copied) *bytes_copied += size;
                } else {
                    std::memmove(arena + offset, arena + entry.offset, size);
                }
                entry.offset = offset;
                if (!bind_ui_page(kept)) {
                    const auto pinned = layout->pinned_pages();
                    bool lost_pinned = false;
                    for (uint16_t invalid : resident) {
                        ui_pages_[invalid].ready = false;
                        if (std::find(pinned.begin(), pinned.end(), invalid) != pinned.end())
                            lost_pinned = true;
                    }
                    resident.clear();
                    ui_sticky_.clear();
                    if (lost_pinned) {
                        ui_hud_uploaded_ = false;
                        fail_ui("native UI: CDRAM atlas compaction lost pinned HUD page");
                    }
                    return false;
                }
            }
            offset += extent(kept);
        }
        slot = resident.end();
        if (offset + extent(id) > budget) return false;
    }
    auto& page = ui_pages_[id];
    page.offset = offset;
    const size_t page_bytes = layout->page(id).bytes;
    std::memcpy(arena + offset, pixels, page_bytes);
    if (bytes_copied) *bytes_copied += page_bytes;
    if (!bind_ui_page(id)) return false;
    page.ready = true;
    resident.insert(slot, id);
    return true;
}

bool Renderer::advance_ui_prewarm(UiAsset active, size_t upload_cap) {
    if (ui_prewarm_ == UiPrewarm::Off || ui_prewarm_ == UiPrewarm::Done ||
        ui_prewarm_ == UiPrewarm::Failed)
        return false;
    const auto* layout = ui_staging_->layout();
    if (!layout) return false;
    // A real movie owns the staging slot; resume once it closes.
    if (active != UiAsset::Unknown) {
        ui_prewarm_ = UiPrewarm::Pending;
        return false;
    }
    const auto& language = ui_prewarm_language_;
    // Re-issued every frame: request() ignores a busy worker or a repeat.
    ui_staging_->request(UiAsset::WeaponFound, language);
    ui_prewarm_ = UiPrewarm::Requested;
    std::vector<uint16_t> wanted = layout->pinned_pages();
    for (uint16_t id : layout->movie_pages(UiAsset::WeaponFound, language))
        if (std::find(wanted.begin(), wanted.end(), id) == wanted.end()) wanted.push_back(id);
    for (uint16_t id : wanted)
        if (!ui_pages_[id].ready && !ui_staging_->pixels(id)) {
            if (const auto* error = ui_staging_->error()) {
                if (log_) log_(("native UI prewarm failed: " + *error).c_str());
                ui_prewarm_ = UiPrewarm::Failed;
                return false;
            }
            return true;  // still staging: keep the slot
        }
    constexpr size_t budget = 3 * 1024 * 1024;
    auto extent = [&](uint16_t id) {
        return size_t(align_up(layout->page(id).bytes, SCE_GXM_TEXTURE_ALIGNMENT));
    };
    // Make any previous language's non-pinned sticky pages evictable BEFORE the
    // budget check; since active == Unknown, only wanted pages need sticky status.
    ui_sticky_ = wanted;
    size_t total = 0;
    for (uint16_t id : ui_resident_) total += extent(id);
    for (uint16_t id : wanted)
        if (!ui_pages_[id].ready) total += extent(id);
    if (total > budget) {
        // Reclaim stale resident pages outside `wanted` (previous language chalkboard)
        // before giving up on this frame.
        ui_resident_.erase(std::remove_if(ui_resident_.begin(), ui_resident_.end(), [&](uint16_t id) {
            if (std::find(wanted.begin(), wanted.end(), id) != wanted.end()) return false;
            ui_pages_[id].ready = false;
            return true;
        }), ui_resident_.end());
        total = 0;
        for (uint16_t id : ui_resident_) total += extent(id);
        for (uint16_t id : wanted)
            if (!ui_pages_[id].ready) total += extent(id);
        if (total > budget) return false;
    }
    if (!ensure_ui_atlas()) {
        if (log_) log_("native UI prewarm failed: CDRAM arena allocation failed");
        ui_prewarm_ = UiPrewarm::Failed;
        return false;
    }
    size_t uploaded = 0;
    for (uint16_t id : wanted) {
        if (ui_pages_[id].ready) continue;
        // Hard cap on CPU->CDRAM upload bytes (including any compaction copies);
        // the first page of a frame is always allowed so one large page cannot starve prewarm.
        size_t est_bytes = layout->page(id).bytes;
        if (uploaded) {
            size_t gap_off = 0;
            for (uint16_t slot_id : ui_resident_) {
                const size_t next = ui_pages_[slot_id].offset;
                if (gap_off + extent(id) <= next) break;
                gap_off = next + extent(slot_id);
            }
            if (gap_off + extent(id) > budget) {
                size_t compact_off = 0;
                for (uint16_t kept : ui_resident_) {
                    if (compact_off != ui_pages_[kept].offset && ui_staging_->pixels(kept))
                        est_bytes += layout->page(kept).bytes;
                    compact_off += extent(kept);
                }
            }
            if (uploaded + est_bytes > upload_cap) return true;  // next frame, slot held
        }
        size_t copied = 0;
        if (!place_ui_page(id, ui_staging_->pixels(id), &copied)) {
            if (log_) log_("native UI prewarm failed: atlas placement failed");
            ui_prewarm_ = UiPrewarm::Failed;
            return false;
        }
        uploaded += copied;
    }
    size_t sticky = 0;
    for (uint16_t id : ui_sticky_) sticky += layout->page(id).bytes;
    if (log_) {
        char line[160];
        std::snprintf(line, sizeof line,
                      "native UI prewarm: %u sticky pages (HUD + weaponFound %s), %u B resident, "
                      "%u B CDRAM atlas", unsigned(ui_sticky_.size()), language.c_str(),
                      unsigned(sticky), unsigned(ui_atlas_mem_.size));
        log_(line);
    }
    ui_prewarm_ = UiPrewarm::Done;
    ui_prewarm_done_lang_ = language;
    return false;
}

bool Renderer::bind_ui_page(uint16_t id) {
    const auto& page = ui_staging_->layout()->page(id);
    auto& resident = ui_pages_[id];
    auto* dest = static_cast<uint8_t*>(ui_atlas_mem_.base) + resident.offset;
    const auto format = page.format == 1 ? SCE_GXM_TEXTURE_FORMAT_UBC1 :
        page.format == 3 ? SCE_GXM_TEXTURE_FORMAT_UBC3 : SCE_GXM_TEXTURE_FORMAT_U8_R111;
    auto& texture = resident.texture;
    if (sceGxmTextureInitSwizzled(&texture, dest, format, page.width, page.height, 1) < 0)
        return false;
    sceGxmTextureSetMinFilter(&texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&texture, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetUAddrMode(&texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(&texture, SCE_GXM_TEXTURE_ADDR_CLAMP);
    return true;
}

void Renderer::prepare_ui(const std::vector<UiView>* ui, const std::string* language,
                          size_t prewarm_cap) {
    ui_draws_.clear();
    if (!ui_staging_) return;
    if (const auto* error = ui_staging_->error(); error && !ui_atlas_error_logged_) {
        if (log_) log_(("native UI: " + *error).c_str());
        ui_atlas_error_logged_ = true;
    }
    const auto* layout = ui_staging_->layout();
    if (!layout) return;
    if (ui_pages_.empty()) {
        ui_pages_.resize(layout->page_count());
        ui_needed_.reserve(ui_pages_.size());
        ui_resident_.reserve(ui_pages_.size());
    }
    // Required for ui_ready(): the pinned HUD pages in CDRAM, before anything
    // optional (the prewarm) competes for the atlas.
    upload_ui_hud();

    UiAsset active = UiAsset::Unknown;
    if (ui && language)
        for (const auto& view : *ui)
            if (view.asset != UiAsset::Hud) active = view.asset;
    // The prewarm may hold the worker's movie slot while weaponFound stages.
    const bool hold = advance_ui_prewarm(active, prewarm_cap);
    if (ui && language) {
        if (!hold) ui_staging_->request(active, *language);
        layout->draws(*ui, *language, ui_draws_);
    }
    // Preserve a previously uploaded outgoing movie during a handoff. A
    // newly opening movie is drawn once all its sampled pages are available.
    std::array<bool, unsigned(UiAsset::Count)> unavailable{};
    for (const auto& draw : ui_draws_) {
        const auto id = draw.quad->page;
        if (!ui_pages_[id].ready && !ui_staging_->pixels(id))
            unavailable[unsigned(draw.asset)] = true;
    }
    ui_draws_.erase(std::remove_if(ui_draws_.begin(), ui_draws_.end(), [&](const UiDraw& draw) {
        return unavailable[unsigned(draw.asset)];
    }), ui_draws_.end());
    auto& needed = ui_needed_;
    needed.clear();
    for (const UiDraw& draw : ui_draws_)
        if (std::find(needed.begin(), needed.end(), draw.quad->page) == needed.end())
            needed.push_back(draw.quad->page);

    constexpr size_t budget = 3 * 1024 * 1024;
    auto extent = [&](uint16_t id) {
        return size_t(align_up(layout->page(id).bytes, SCE_GXM_TEXTURE_ALIGNMENT));
    };
    size_t bytes = 0;
    for (uint16_t id : needed) bytes += extent(id);
    auto fail = [&](const char* reason) {
        ui_draws_.clear();
        if (!ui_atlas_error_logged_ && log_) log_(reason);
        ui_atlas_error_logged_ = true;
    };
    if (bytes > budget) {
        fail("native UI: active pages exceed 3 MiB CDRAM");
        return;
    }
    if (bytes && !ensure_ui_atlas()) {
        fail_ui("native UI: CDRAM arena allocation failed");
        fail("native UI: CDRAM arena allocation failed");
        return;
    }
    auto is_needed = [&](uint16_t id) {
        return std::find(needed.begin(), needed.end(), id) != needed.end();
    };
    // Prewarmed pages stay resident while the active pages leave room. The
    // most recently added (the weaponFound movie) leave first; the prewarm
    // then re-arms and restores them once no movie is open.
    size_t sticky_bytes = 0;
    for (uint16_t id : ui_sticky_)
        if (ui_pages_[id].ready && !is_needed(id)) sticky_bytes += extent(id);
    bool dropped = false;
    const auto pinned_hud = layout->pinned_pages();
    while (bytes + sticky_bytes > budget && !ui_sticky_.empty()) {
        const uint16_t id = ui_sticky_.back();
        if (std::find(pinned_hud.begin(), pinned_hud.end(), id) != pinned_hud.end()) break;
        ui_sticky_.pop_back();
        if (ui_pages_[id].ready && !is_needed(id)) sticky_bytes -= extent(id);
        dropped = true;
    }
    if (dropped && ui_prewarm_ == UiPrewarm::Done) ui_prewarm_ = UiPrewarm::Pending;

    // draw_frame has retired the previous GPU use. Keep the pages shared
    // with this frame (and the sticky ones) in place; reclaim the rest.
    auto& resident = ui_resident_;
    resident.erase(std::remove_if(resident.begin(), resident.end(), [&](uint16_t id) {
        if (is_needed(id) ||
            std::find(ui_sticky_.begin(), ui_sticky_.end(), id) != ui_sticky_.end()) return false;
        ui_pages_[id].ready = false;
        return true;
    }), resident.end());
    size_t uploaded = 0;
    for (uint16_t id : needed) {
        if (ui_pages_[id].ready) continue;
        const auto* pixels = ui_staging_->pixels(id);
        if (!pixels) {
            ui_draws_.clear();
            return;
        }
        if (!place_ui_page(id, pixels)) {
            // A pinned HUD page that cannot be re-placed or bound makes the HUD
            // undrawable: fatal for `require_ui`. Movie pages only drop the frame.
            const auto pinned = layout->pinned_pages();
            if (std::find(pinned.begin(), pinned.end(), id) != pinned.end())
                fail_ui("native UI: HUD page CDRAM upload/texture bind failed");
            fail("native UI: atlas upload failed");
            return;
        }
        uploaded += layout->page(id).bytes;
    }
    if (uploaded && log_) {
        char line[144];
        std::snprintf(line, sizeof line, "native UI atlas: %u active pages, %u B active, %u B uploaded, %u B CDRAM",
                      unsigned(resident.size()), unsigned(bytes), unsigned(uploaded),
                      unsigned(ui_atlas_mem_.size));
        log_(line);
    }
}

void Renderer::draw_native_ui() {
    if (ui_draws_.empty() || !ui_vertices_[ui_frame_]) return;
    // Always the display scene: draw_frame ends the render_scale target first,
    // and set_ui_wvp() maps AUI screen pixels onto width_ x height_.
    if (!ui_target_logged_ && log_) {
        ui_target_logged_ = true;
        char line[160];
        std::snprintf(line, sizeof line,
                      "native UI: %u quads on the %dx%d display target (scene %dx%d, render_scale %.2f)",
                      unsigned(ui_draws_.size()), width_, height_,
                      scene_target_ ? scene_width_ : width_, scene_target_ ? scene_height_ : height_,
                      double(render_scale_));
        log_(line);
    }
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_ui_wvp();
    bind_material_fragment(0, !(open_ui && hsr_[0].patched[1]), 1);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);

    auto* vertices = static_cast<UiVertex*>(ui_vertices_[ui_frame_]);
    const size_t count = std::min(ui_draws_.size(), size_t(kMaxUiQuads));
    if (ui_draws_.size() > count && !ui_overflow_logged_) {
        ui_overflow_logged_ = true;
        if (log_) log_("native UI: display list exceeds the GXM vertex stream");
    }
    for (size_t start = 0; start < count;) {
        const UiDraw& batch = ui_draws_[start];
        const UiQuad& first = *batch.quad;
        size_t end = start;
        for (; end < count; ++end) {
            const UiDraw& draw = ui_draws_[end];
            const UiQuad& q = *draw.quad;
            if (q.page != first.page || q.tint != first.tint || draw.alpha != batch.alpha) break;
            const float x = q.x + draw.x_offset, y = q.y + draw.y_offset;
            const auto u0 = half_bits(q.u0), u1 = half_bits(q.u1);
            const auto v0 = half_bits(q.v0), v1 = half_bits(q.v1);
            UiVertex* quad = vertices + end * 4;
            quad[0] = {x, y, 0, u0, v0, 0, 0, 0, 0, 0, 0};
            quad[1] = {x + q.ux, y + q.uy, 0, u1, v0, 0, 0, 0, 0, 0, 0};
            quad[2] = {x + q.ux + q.vx, y + q.uy + q.vy, 0, u1, v1, 0, 0, 0, 0, 0, 0};
            quad[3] = {x + q.vx, y + q.vy, 0, u0, v1, 0, 0, 0, 0, 0, 0};
        }
        const float tint[] = {first.tint[0] / 255.f, first.tint[1] / 255.f,
                              first.tint[2] / 255.f, first.tint[3] * batch.alpha / 255.f};
        set_fragment_tint(tint, false);
        sceGxmSetFragmentTexture(context_, texture_unit_, &ui_pages_[first.page].texture);
        sceGxmSetVertexStream(context_, 0, vertices + start * 4);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                   ui_indices_, unsigned(end - start) * 6);
        ++draw_calls_;
        start = end;
    }
    ui_frame_ ^= 1;
}

void Renderer::upload_post_lut() {
    auto* rows = post_rows();
    std::memcpy(rows, post_lut_.data.data(), sizeof(post_lut_.data));
    if (!post_direct_) return;
    if (!post_small_) return post_lut_.direct(rows + PostLut::size);
    // Made in cached memory first: the 8 bits are read back from the rows.
    std::array<PostLut::Row, PostLut::direct_size> direct;
    post_lut_.direct(direct.data());
    std::memcpy(post_direct_rows(), direct.data(), direct.size() * sizeof(PostLut::Row));
    SmallTable::build(direct.data(), small_pixels());
}

// The original small table can use the scene tail. Later versions use
// their own reserved space and must never alias this first copy.
void Renderer::place_small_table() {
    constexpr size_t rows = PostLut::direct_size * sizeof(PostLut::Row);
    const size_t at = (size_t(scene_width_) * scene_height_ * 4 + 255) & ~size_t(255);
    post_small_ = nullptr;
    if (last_table && post_direct_ && scene_color_mem_.base && at + rows + SmallTable::bytes <= scene_color_mem_.size)
        post_small_ = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(scene_color_mem_.base) + at + rows);
}

PostLut::Row* Renderer::post_rows() const {
    auto* base = static_cast<uint8_t*>(post_lut_mem_.base);
    return reinterpret_cast<PostLut::Row*>(base + post_slots_.current() * post_stride);
}

PostLut::Row* Renderer::post_direct_rows() const {
    if (post_small_ && !post_slots_.current()) return reinterpret_cast<PostLut::Row*>(post_small_) - PostLut::direct_size;
    return post_rows() + PostLut::size;
}

uint32_t* Renderer::small_pixels() const {
    return post_slots_.current() ? reinterpret_cast<uint32_t*>(post_direct_rows() + PostLut::direct_size) : post_small_;
}

void Renderer::draw_upscale_quad() {
    if (!upscale_vertices_) return;
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_identity_wvp();
    active_hsr_ = false;
    if (fragment_post_) sceGxmSetFragmentProgram(context_, fragment_post_);
    else bind_material_fragment(0, false);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (!fragment_post_) set_fragment_tint(white, false);
    else if (post_gamma_param_) {
        void* uniforms = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
        const float inverse_gamma = 1.f / display_gamma_;
        sceGxmSetUniformDataF(uniforms, post_gamma_param_, 0, 1, &inverse_gamma);
    }
    unsigned scene_unit = fragment_post_ ? post_texture_unit_ : texture_unit_, table_unit = post_lut_unit_;
    bool direct = post_direct_;
#ifdef ME_VITA
    bool fades = fade_.fs && screen_fade_.amount > 0.f;
#ifdef AMR_TEST_SWITCHES
    fades = fades && !test_switch::fade_not_drawn;
#endif
    uber_.folded = false;
    if (uber_.ready && !fades && !death_.shows(screen_fade_) && !hit_.seen && !speed_.shows() && draw_uber_over()) {
        uber_.folded = true;
        return;
    }
    if (hit_.seen) {
        if (hit_is_cheap()) draw_cheap_hit();
        else draw_hit_grade(fades);
        return;
    }
    if (speed_.shows() && !fades && !death_.shows(screen_fade_)) {
        draw_speed_grade();
        return;
    }
    if (light_.seen) {
        bind_light_grade(fades);
        sceGxmSetVertexStream(context_, 0, upscale_vertices_);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
        ++draw_calls_;
        return;
    }
    if (fades) {
        direct = false;
        scene_unit = fade_.scene;
        table_unit = fade_.table;
        sceGxmSetFragmentProgram(context_, fade_.fs);
        void* uniforms = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
        const auto& c = screen_fade_.color;
        const float color[4] = {c[0], c[1], c[2], screen_fade_.power()}, gain = screen_fade_.gain();
        sceGxmSetUniformDataF(uniforms, fade_.color, 0, 4, color);
        sceGxmSetUniformDataF(uniforms, fade_.gain, 0, 1, &gain);
    } else if (death_.shows(screen_fade_)) {
        direct = false;
        scene_unit = death_.scene;
        table_unit = death_.table;
        sceGxmSetFragmentProgram(context_, death_.fs);
        void* uniforms = nullptr;
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
        float terms[3];
        screen_fade_.death_terms(terms);
        sceGxmSetUniformDataF(uniforms, death_.terms, 0, 3, terms);
        if (death_.depth_terms) {
            sceGxmSetUniformDataF(uniforms, death_.depth_terms, 0, 2, death_.depth_values);
            sceGxmSetFragmentTexture(context_, death_.depth, &death_.depth_texture);
        }
    }
#endif
    if (fragment_post_ && post_impl_ == "lut") {
        sceGxmSetFragmentTexture(context_, table_unit, direct ? &post_small_texture_ : &post_lut_texture_);
    }
    sceGxmSetFragmentTexture(context_, scene_unit, &scene_texture_);
    sceGxmSetVertexStream(context_, 0, upscale_vertices_);
    // The first six indices of the UI index buffer address one quad.
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
    ++draw_calls_;
}

#ifdef ME_VITA
void Renderer::end_loading_film() {
    if (!loading_film_) return;
    loading_film_->stop();
    char line[240];
    std::snprintf(line, sizeof line, "loading film: %d pictures%s%s", loading_film_->shown(),
                  loading_film_->why().empty() ? "" : ", ", loading_film_->why().c_str());
    if (log_) log_(line);
    loading_film_.reset();
}
#endif

void Renderer::show_loading(LoadingFrame& frame, const char* word) {
    if (frame.ready()) return;
    frame.start_us = sceKernelGetProcessTimeWide();
    const int previous = front_;
#ifdef ME_VITA
    // A film that this renderer has not covered yet goes on, there is nothing to draw.
    const bool goes_on = loading_film_ && loading_film_->runs();
    const std::string file = goes_on || !frame.film ? std::string() : frame.film();
    ScreenInk ink;
    if (!goes_on && frame.words) ink = frame.words();
    if (!goes_on) {
        present_loading_banner(file.empty() && !ink ? word : "");
        if (front_ == previous) return;
    }
#else
    present_loading_banner(word);
    if (front_ == previous) return;
#endif
    sceGxmFinish(context_);
    sceGxmDisplayQueueFinish();
    auto& block = display_mem_[front_];
    if (sceGxmUnmapMemory(block.base) < 0) return;
    frame.uid_ = block.uid;
    frame.base_ = block.base;
    frame.size_ = block.size;
    block = MemBlock{};
#ifdef ME_VITA
    frame.playing_ = std::move(loading_film_);
    ink.draw(static_cast<uint32_t*>(frame.base_), size_t(width_));  // until the first picture of the film, or for the whole load
    if (file.empty()) return;
    frame.playing_ = std::make_unique<MeLoadingFilm>();
    if (!frame.playing_->start(file, static_cast<uint32_t*>(frame.base_), width_, height_, std::move(ink))) frame.playing_.reset();
#endif
}

void Renderer::draw_loading_banner(const char* text) {
    sceGxmSetDefaultRegionClipAndViewport(context_, unsigned(width_), unsigned(height_));
    sceGxmSetVertexProgram(context_, vertex_program_);
    // The unlit legacy program directly: the HSR variants only exist after
    // create_pipelines(), and the clear quad must not depend on them.
    active_hsr_ = false;
    sceGxmSetFragmentProgram(context_, fragment_opaque_);
    set_identity_wvp();
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
#ifdef ME_VITA
    const float background[4] = {1.f, 1.f, 1.f, 1.f};
    constexpr float green = 0.02f, blue = 0.04f;
#else
    const float background[4] = {0.f, 0.f, 0.f, 1.f};
    constexpr float green = 1.f, blue = 1.f;
#endif
    set_fragment_tint(background);
    sceGxmSetFragmentTexture(context_, texture_unit_, &white_texture_);
    sceGxmSetVertexStream(context_, 0, clear_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, clear_indices_, 6);
    ++draw_calls_;

    if (text && text[0]) {
        unsigned lines = 1, longest = 0, run = 0;
        for (const char* p = text; *p; ++p) {
            if (*p == '\n') { ++lines; run = 0; continue; }
            longest = std::max(longest, ++run);
        }
        // The largest integer glyph scale that fits with a 32 px margin.
        float scale = 3.0f;
        while (scale > 1.0f && (float(longest) * 8.0f * scale > float(width_ - 64) ||
                                float(lines) * 10.0f * scale > float(height_ - 64)))
            scale -= 1.0f;
        const float y = std::floor((float(height_) - (float(lines) * 10.0f - 2.0f) * scale) * 0.5f);
        set_ui_wvp();
        active_hsr_ = false;  // masked text: the legacy opaque program + alpha test
        sceGxmSetFragmentProgram(context_, fragment_opaque_);
        draw_text(0.0f, y, scale, text, 1.0f, green, blue, float(width_));
        ui_frame_ ^= 1;
    }
}

void Renderer::present_loading_banner(const char* text) {
    // Everything below is created by init(); nothing here depends on
    // upload_scene() (scene programs, HSR variants, render_scale target).
    if (!context_ || !render_target_ || !clear_vertices_ || !clear_indices_ ||
        !vertex_program_ || !fragment_opaque_ || !fragment_blend_)
        return;
    if (!waited_previous_frame_) wait_previous_frame();
    waited_previous_frame_ = false;
    draw_calls_ = 0;
    // No views: uploads the pinned HUD pages, retires unused atlas pages and
    // lets the UI prewarm finish in one go while nothing else competes.
    prepare_ui(nullptr, nullptr, size_t(-1));

    auto submit_failed = [&](int rc, const char* what) {
        if (ui_banner_error_logged_) return;
        ui_banner_error_logged_ = true;
        log_gxm(rc, what, log_);
    };
    const int current = back_;
    int rc = sceGxmBeginScene(context_, 0, render_target_, nullptr, nullptr,
                              display_sync_[current], &color_surface_[current], &depth_surface_);
    if (rc < 0) {
        submit_failed(rc, "loading banner sceGxmBeginScene");
        return;  // nothing submitted: buffers and submitted_frames() unchanged
    }
    draw_loading_banner(text);

    rc = sceGxmEndScene(context_, nullptr, nullptr);
    if (rc < 0) {
        submit_failed(rc, "loading banner sceGxmEndScene");
        return;  // not queued: the same back buffer is reused next frame
    }
    end_loading_film();
    DisplayData data{display_buffer_[back_], vsync_, 0, unsigned(back_), nullptr, false, 1u};
    rc = sceGxmDisplayQueueAddEntry(display_sync_[front_], display_sync_[back_], &data);
    if (rc < 0) {
        // The scene was rendered but never queued for display: it is not a
        // presented frame. The next frame's wait retires the GPU work before
        // the same back buffer is drawn again.
        submit_failed(rc, "loading banner sceGxmDisplayQueueAddEntry");
        return;
    }
    front_ = back_;
    back_ = (back_ + 1) % display_buffers_;
    stats_.draws = draw_calls_;
}

#ifdef ME_VITA
void Renderer::present_me_hud_frame() {
    if (!context_ || !render_target_ || !clear_vertices_ || !clear_indices_ ||
        !vertex_program_ || !fragment_opaque_ || !fragment_blend_)
        return;
    if (!waited_previous_frame_) wait_previous_frame();
    waited_previous_frame_ = false;
    draw_calls_ = 0;

    const int current = back_;
    int rc = sceGxmBeginScene(context_, 0, render_target_, nullptr, nullptr,
                              display_sync_[current], &color_surface_[current], &depth_surface_);
    if (rc < 0) {
        log_gxm(rc, "me_hud sceGxmBeginScene", log_);
        return;
    }
    sceGxmSetDefaultRegionClipAndViewport(context_, unsigned(width_), unsigned(height_));
    sceGxmSetVertexProgram(context_, vertex_program_);
    active_hsr_ = false;
    sceGxmSetFragmentProgram(context_, fragment_opaque_);
    set_identity_wvp();
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    const float paper[4] = {0.9686f, 0.9686f, 0.9490f, 1.0f};
    set_fragment_tint(paper);
    sceGxmSetFragmentTexture(context_, texture_unit_, &white_texture_);
    sceGxmSetVertexStream(context_, 0, clear_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, clear_indices_, 6);
    ++draw_calls_;
    if (me_film) draw_calls_ += me_film->draw_frame(*this);
    if (me_hud) draw_calls_ += me_hud->draw_frame(*this);
    if (me_ui) draw_calls_ += me_ui->draw_frame(*this);

    rc = sceGxmEndScene(context_, nullptr, nullptr);
    if (rc < 0) {
        log_gxm(rc, "me_hud sceGxmEndScene", log_);
        return;
    }
    end_loading_film();
    DisplayData data{display_buffer_[back_], vsync_, 0, unsigned(back_), nullptr, false, vsync_interval_};
    rc = sceGxmDisplayQueueAddEntry(display_sync_[front_], display_sync_[back_], &data);
    if (rc < 0) {
        log_gxm(rc, "me_hud sceGxmDisplayQueueAddEntry", log_);
        return;
    }
    front_ = back_;
    back_ = (back_ + 1) % display_buffers_;
    ++frame_index_;
    stats_.draws = draw_calls_;
}
#endif

// People carry a bit of the stencil, which nothing else uses, so that no shadow falls on them.
void Renderer::mark_bodies(bool on) {
    if (!people_shadows) return;
    sceGxmSetFrontStencilRef(context_, kBodyBit);
    sceGxmSetFrontStencilFunc(context_, SCE_GXM_STENCIL_FUNC_ALWAYS, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP,
                              on ? SCE_GXM_STENCIL_OP_REPLACE : SCE_GXM_STENCIL_OP_KEEP, 0xff, on ? kBodyBit : 0);
}

// docs/engine/rule-people-shadows.md. First the pixels whose surface is not below the floor of the body, without a colour.
// Then those of them whose surface is not above it, each once. A wall in front, the drop behind a roof and the bodies stay as they are.
void Renderer::draw_body_shadows(const float wvp[16], const Camera& camera) {
    bool any = false;
    for (size_t body = 0; body < npc_shadows_.size(); ++body) {
        if (!npc_shadows_[body].second.on || npc_shadows_[body].first != body) continue;
        const auto each = [&](float lift) {
            for (size_t i = 0; i < npc_shadows_.size(); ++i) {
                const auto& [owner, shadow] = npc_shadows_[i];
                if (owner != body || !shadow.on || i >= npc_instance_visible_.size() || !npc_instance_visible_[i]) continue;
                const int mesh = npc_instance_mesh_[i];
                if (mesh < 0 || !npc_instance_vertices_[i] || !npc_meshes_[size_t(mesh)].shadow) continue;
                float flat[16], moved[16];
                if (!press_body(shadow, wvp, {camera.x, camera.y, camera.z}, lift, flat)) continue;
                const float* view = flat;
                if (npc_carry_[i].first) {
                    scene_matrix_multiply(flat, npc_carry_[i].second.m, moved);
                    view = moved;
                }
                sceGxmSetVertexStream(context_, 0, npc_instance_vertices_[i]);
                set_vertex_matrix(view);
                sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                           npc_meshes_[size_t(mesh)].shadow, unsigned(npc_meshes_[size_t(mesh)].shadow_count));
                ++draw_calls_;
            }
        };
        if (!any) {
            any = true;
            sceGxmSetVertexProgram(context_, vertex_program_);
            bind_material_fragment(0, false, 3);
            sceGxmSetFragmentTexture(context_, texture_unit_, &white_texture_);
            sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
            sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
            sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
        }
        const auto& frame = npc_shadows_[body].second.frame;
        const float tint[4] = {frame[0], frame[1], frame[2], 1.f};
        set_fragment_tint(tint, false);
        sceGxmSetFrontStencilRef(context_, kShadowBit);
        sceGxmSetFrontFragmentProgramEnable(context_, SCE_GXM_FRAGMENT_PROGRAM_DISABLED);
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_GREATER_EQUAL);
        sceGxmSetFrontStencilFunc(context_, SCE_GXM_STENCIL_FUNC_EQUAL, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_KEEP,
                                  SCE_GXM_STENCIL_OP_REPLACE, kBodyBit, kShadowBit);
        each(-kShadowSlack);
        sceGxmSetFrontFragmentProgramEnable(context_, SCE_GXM_FRAGMENT_PROGRAM_ENABLED);
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
        sceGxmSetFrontStencilFunc(context_, SCE_GXM_STENCIL_FUNC_EQUAL, SCE_GXM_STENCIL_OP_KEEP, SCE_GXM_STENCIL_OP_ZERO,
                                  SCE_GXM_STENCIL_OP_ZERO, kBodyBit | kShadowBit, kShadowBit);
        each(kShadowSlack);
    }
    if (any) mark_bodies(false);
}

void Renderer::draw_contacts(const ContactFrame& contacts, const float wvp[16]) {
    const bool player = alice_draw_ && character_visible_ && character_vertex_base_ &&
                        character_index_base_ && contacts.slots[0].opacity > 0.f;
    const int first = player ? 0 : 1;
    const int end = npc_draw_ ? contacts.count : 1;
    if (first >= end) return;
    // Alternate independently of HUD visibility. The frame fence protects
    // the slot before reuse, as for the skinned streams.
    auto* vertices = static_cast<UiVertex*>(contact_vertices_) +
                     4 * ContactFrame::capacity * (frame_index_ & 1);
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_vertex_matrix(wvp);
    bind_material_fragment(0, false, 1);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetFragmentTexture(context_, texture_unit_, &contact_texture_);
    for (int row = first; row < end; ++row, vertices += 4) {
        const ContactShadow& contact = contacts.slots[row];
        for (int i = 0; i < 4; ++i) {
            const float* p = contact.corners[i];
            vertices[i] = {p[0], p[1], p[2], half_bits(i == 1 || i == 2 ? 1.f : 0.f),
                           half_bits(i >= 2 ? 1.f : 0.f), 0, 0, 0, 0, 0, 0};
        }
        const float tint[4] = {1.f, 1.f, 1.f, contact.opacity};
        set_fragment_tint(tint, false);
        sceGxmSetVertexStream(context_, 0, vertices);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
        ++draw_calls_;
    }
}

// Reserve before submission. One binding can contribute multiple copies of
// each of its draws. Material replacements may change the bucket they use.
void Renderer::prepare_scene_order(const std::vector<SceneDraw>& draws) {
    size_t entries = draws.size();
    const auto& movers = tables_.movers();
    if (movers.size() > tables_.bindings().size()) {
        for (const auto& d : draws) {
            if (d.binding_index < 0 || size_t(d.binding_index) >= movers.size()) continue;
            const auto copies = movers[size_t(d.binding_index)].count;
            if (copies > 1) entries += copies - 1;
        }
    }
    const size_t room = std::min({opaque_order_.capacity(), masked_order_.capacity(), blended_order_.capacity()});
    if (entries > room) {
        const auto capacity = std::max(entries, room * 3 / 2);
        opaque_order_.reserve(capacity);
        masked_order_.reserve(capacity);
        blended_order_.reserve(capacity);
    }
#ifdef ME_VITA
    if (distortion || (water_.vs && water_bends)) bend_.draws.reserve(std::max(entries, room));
#endif
    if (qualification_ && !lod_options_.enabled) {
        qualification_order_.prepare(draws.size());
    }
}

void Renderer::prepare_lod(const Camera& camera) {
    if (!lod_options_.enabled || !context_) return;
    const uint64_t t0 = sceKernelGetProcessTimeWide();
    const int pixels = scene_target_ && post_lut_.me_curves ? scene_width_ : width_;
#ifdef ME_VITA
    if (levels_) levels_->select(camera, float(pixels), float(width_) / height_, lod_options_.bias);
    else
#endif
        lod_stream_.select(camera, float(pixels), float(width_) / height_, lod_options_.bias);
    lod_select_us_ = sceKernelGetProcessTimeWide() - t0;
    lod_selected_ = true;
}

// Render owner, after both skin workers have joined. Only the CPU lists
// and private staging change until retire has released the shared indices.
void Renderer::retire_after_lod(uint64_t* wait_start) {
    const auto retire = [this, wait_start] {
        if (wait_start) *wait_start = sceKernelGetProcessTimeWide();
#ifdef ME_VITA
        if (pipe_ && lod_selected_ && levels_) {
            if (frame_index_ > finished_frames_ && lod_writes_.overlaps([&](void* to, size_t bytes) {
                return pipe_->pages.collision(uintptr_t(to) - uintptr_t(index_base_), bytes);
            })) wait_serial(frame_index_, true);
            collect_presents();
            waited_previous_frame_ = true;
        } else
#endif
            wait_previous_frame();
    };
#ifdef ME_VITA
    if (levels_ && lod_selected_ && lod_options_.enabled) {
        if (pipe_) {
            finish_wait_ms_ = display_wait_ms_ = 0;
            if (frame_index_ > finished_frames_) {
                auto& pages = pipe_->pages;
                pages.reset(levels_->directory().header.capacity[levels::Index]);
                for (const auto& d : scene_draws_)
                    pages.read(size_t(d.first_index) * 2, size_t(d.index_count) * 2);
            }
        }
        lod_writes_.begin(retire, []() -> uint64_t { return sceKernelGetProcessTimeWide(); });
        levels_->upload(scene_draws_, draw_centroid_, &lod_writes_);
        lod_writes_.finish();
        prepare_scene_order(scene_draws_);
        pipe_times_.indices.add(lod_writes_.copy_us());
        lod_prepared_ = true;
        return;
    }
#endif
    retire();
}

#ifdef ME_VITA
// Failed submissions have no reliable notification. Drain before unwinding,
// keeping this exceptional wait separate from normal frame retirement.
[[noreturn, gnu::cold, gnu::noinline]]
static void fail_submission(SceGxmContext* context, const char* message) {
    sceGxmFinish(context);
    throw std::runtime_error(message);
}
#endif

void Renderer::draw_frame(const Camera& camera, const char* overlay_text,
                          const particles::VisualFrame* particle_frame, bool particle_probe,
                          const std::vector<UiView>* ui, const std::string* language,
                          const ContactFrame* contact) {
    if (!context_ || !render_target_) return;
    new_colours_ = new_light_table_ = false;
    if (fragment_post_ && post_impl_ == "lut") {
        float source_gain = exposure_;
#ifdef ME_VITA
        PostLut::SceneSample before{};
        if (pipe_) {
            // Read the retired bank before its next draw. Its gain and tint belong to that image too.
            if (pipe_->serial.sample(frame_index_ + 1)) {
                const auto& saved = pipe_->samples[frame_index_ & 1];
                before = saved.view;
                source_gain = saved.exposure;
            }
            rotate_surfaces();
        } else {
            before = scene_sample();
            if (finished_frames_ != frame_index_) before.pixels = nullptr;
        }
#else
        PostLut::SceneSample before{finished_frames_ == frame_index_ ? scene_color_mem_.base : nullptr, scene_width_,
                                    scene_height_};
#endif
        const bool new_colours = post_lut_.me_curves ? post_lut_.adapt_me(sceKernelGetProcessTimeWide(), display_gamma_,
            exposure_, vertex_exposure_, before, post_levels_.get(), source_gain) : post_lut_.rebuild(display_gamma_, post_volume_);
        new_colours_ = new_colours;
        post_slots_.bind(frame_index_, new_colours);
        if (new_colours) {
            upload_post_lut();
            sceGxmTextureSetData(&post_lut_texture_, post_rows());
            if (post_direct_) {
                sceGxmTextureSetData(&post_direct_texture_, post_direct_rows());
                if (post_small_) sceGxmTextureSetData(&post_small_texture_, small_pixels());
                else post_small_texture_ = post_direct_texture_;
            }
        }
#ifdef ME_VITA
        prepare_light(camera, new_colours);
        prepare_hit(camera);
#endif
    }
    draw_calls_ = 0;
    // Att14 established CW as the static scene back-face rejection convention.
    // Mirrored instances are normalized by the converter. Diagnostic flip reverses it.
    // Keep geometry, depth, shaders and camera unchanged. White samplers
    // isolate lighting first, then diffuse/alpha, for a single bounded capture.
    const unsigned audit_phase = audit_enabled_ && audit_frame_ >= 180 && audit_frame_ < 360
        ? (audit_frame_ - 180) / 60 + 1 : 0;
    const bool audit_no_lightmap = scene_audit_ == "diffuse" || scene_audit_ == "white" || audit_phase == 1 || audit_phase == 2;
    const bool audit_white_diffuse = scene_audit_ == "light" || scene_audit_ == "white" || audit_phase == 2;
    if (audit_enabled_ && audit_frame_ % 60 == 0 && audit_frame_ <= 360 && log_) {
        char line[128];
        std::snprintf(line, sizeof line, "render audit frame %u mode %s", audit_frame_,
                      audit_white_diffuse ? "white-diffuse-and-lightmap" :
                      audit_no_lightmap ? "diffuse-only" : "normal");
        log_(line);
    }
    ++audit_frame_;
    if (!waited_previous_frame_) wait_previous_frame();
    waited_previous_frame_ = false;
    const uint64_t t_draw0 = sceKernelGetProcessTimeWide();
#ifdef ME_VITA
    films_.turn(t_draw0, [&](int film, void* picture, unsigned width, unsigned height) {
        // The decoder may take the old front immediately after this callback.
        if (pipe_) wait_serial(frame_index_);
        show_film(film, picture, width, height);
    });
#endif
#ifdef ME_VITA
    if (pipe_ && airliner_slot_ >= 0) {
        auto* mask = static_cast<uint8_t*>(airliner_alpha_.base) + (frame_index_ & 1) * (airliner_alpha_.size / 2);
        if (sceGxmTextureSetData(&textures_[size_t(airliner_slot_)].gxm, mask) < 0)
            throw std::runtime_error("GPU pipeline trail binding failed");
    }
    prepare_flares(camera, double(t_draw0) / 1e6);
#endif
    uint64_t pre_select_us = 0;
    if (lod_options_.enabled) {
        // The previous scene has retired. Publish dirty slices before BeginScene.
        if (lod_selected_) {
            pre_select_us = lod_select_us_;
        } else {
            const int pixels = scene_target_ && post_lut_.me_curves ? scene_width_ : width_;
#ifdef ME_VITA
            if (levels_) levels_->select(camera, float(pixels), float(width_)/height_, lod_options_.bias);
            else
#endif
                lod_stream_.select(camera, float(pixels), float(width_)/height_, lod_options_.bias);
        }
        lod_selected_ = false;
        lod_select_us_ = 0;
#ifdef ME_VITA
        if (lod_prepared_) lod_prepared_ = false;
        else if (levels_) levels_->upload(scene_draws_, draw_centroid_);
        else
#endif
            lod_stream_.upload();
    }
    const uint64_t t_after_lod = sceKernelGetProcessTimeWide();
    bool zone_lod = lod_options_.enabled;
#ifdef ME_VITA
    if (levels_) zone_lod = false;
#endif
    const auto& scene_draws = zone_lod ? lod_stream_.draws() : scene_draws_;
    const auto& draw_centers = zone_lod ? lod_stream_.centers() : draw_centroid_;
#ifdef ME_VITA
    if (pipe_ && ui_staging_ && finished_frames_ != frame_index_) wait_previous_frame();
#endif
    prepare_ui(ui, language);

    if (particle_frame) prepare_particle_textures(*particle_frame);
#ifdef ME_VITA
    const bool looks = particle_frame && look_shaders_.ready && stage_particle_looks(*particle_frame, camera);
#endif
    if (particle_probe && particle_frame) {
        for (const auto& batch : particle_frame->batches) {
            const auto it = particle_textures_.find(batch.material->texture);
            if (it == particle_textures_.end() || !it->second.texture.width)
                throw std::runtime_error("particle probe texture unavailable: " + batch.material->texture);
        }
    }
    particle_probe_pending_ = particle_probe;
    particle_probe_pixels_ = 0;
    particle_probe_bytes_ = 0;
    particle_copy_us_ = 0;
    gpu_scenes_.begin(measured_frame_);
#ifdef ME_VITA
    // Rare mono-slot effects reuse their scratch only after their previous reader.
    if (pipe_ && (hit_.seen || (looks && !half_smoke_.plan.parts.empty())))
        wait_serial(frame_index_);
    if (!pipe_)
#endif
        gpu_timing_.begin();
#ifdef ME_VITA
    const bool small_scene=small_.asked;
    if (small_.asked) {
        const auto start = sceKernelGetProcessTimeWide();
        if (pipe_) swap_second_buffers(small_.picture, pipe_->small);
        draw_second(small_.picture, small_.view, GpuScene::Small, double(t_draw0) / 1e6);
        small_.us = unsigned(sceKernelGetProcessTimeWide() - start);
        small_.drawn = small_.id;
        small_.asked = false;
    }
    prepare_mirror(scene_draws, camera, double(t_draw0) / 1e6);
    mirror_.surfaces.begin(mirror_.shown < 0 ? -1 : mirror_.known[size_t(mirror_.shown)].base);
    if (looks) {
        float whole[16];
        camera_view_projection(camera, float(width_) / float(height_), whole);
        draw_smoke_picture(*particle_frame, whole);
    }
#endif
    const int current = back_;
    // render_scale below 1.0 sends the 3D scene to the smaller target; the
    // upscale quad and the overlay then draw on the display target.
    const bool scaled = scene_target_ != nullptr;
    float wvp[16];
    camera_view_projection(camera, float(width_) / float(height_), wvp);
    const auto begin_world=[&](bool refract) {
#ifdef ME_VITA
        const bool post_depth = keep_depth || light_reads_depth() || (hit_.seen && hit_.now.lens()) ||
                                (death_.depth_terms && death_.shows(screen_fade_));
        const auto depth = WorldDepth::choose(scaled, uber_.key != 0, bloom, post_depth, refract);
        uber_.sky_mask = depth.sky_mask;
        if (scaled) sceGxmDepthStencilSurfaceSetForceStoreMode(
            &scene_depth_, depth.store ? SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED
                                       : SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
        if (depth.store) {
            // camera_view_projection and the viewport give a buffer value of far / (far - near) (1 - near / depth).
            const float span = camera.zfar / (camera.zfar - camera.znear);
            death_.depth_values[0] = span;
            death_.depth_values[1] = span * camera.znear * screen_fade_.death / MeScreenFade::death_reach;
        }
#endif
        auto* target=scaled ? scene_target_ : render_target_;
        auto* color=scaled ? &scene_color_ : &color_surface_[current];
#ifdef ME_VITA
        if (refract) { target=bend_.target; color=&bend_.bank[bend_.active].opaque.color; }
#endif
        sceGxmBeginScene(context_, 0, target, nullptr, nullptr,
                         scaled ? nullptr : display_sync_[current], color,
                         scaled ? &scene_depth_ : &depth_surface_);
        sceGxmSetDefaultRegionClipAndViewport(context_, unsigned(scaled ? scene_width_ : width_),
                                              unsigned(scaled ? scene_height_ : height_));
        // Clear pass: a full-screen textured quad at NDC z=1 writes both the sky
        // colour and depth 1.0, which is the depth test's background value.
        sceGxmSetVertexProgram(context_, vertex_program_);
        bind_material_fragment(0, false);
        set_identity_wvp();
        sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
        sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_ENABLED);
        const float sky[4] = {kSkyR, kSkyG, kSkyB, 1.0f};
        set_fragment_tint(sky);
        sceGxmSetFragmentTexture(context_, texture_unit_, &white_texture_);
        sceGxmSetVertexStream(context_, 0, clear_vertices_);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                   clear_indices_, 6);
        ++draw_calls_;

        // Scene pass.
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
        sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_ENABLED);

    };
#ifdef ME_VITA
    static_assert(GpuFrame::kMost == 16, "review the refraction scene budget");
    const int reserved = GpuFrame::world_budget(small_scene, mirror_.shown >= 0, looks,
                                                empty_.target != nullptr, uber_.key != 0);
    const bool consider=SurfaceEffect::pass(distortion || (water_.vs && water_bends),true,scaled,reserved);
    if (consider) bend_.draws.clear();
#else
    constexpr bool consider=false;
#endif
    if (!consider) begin_world(false);
    stats_.scene_draws = stats_.scene_triangles = stats_.lamp_draws = 0;
    const unsigned char* keep = nullptr;
    if(qualification_ && !lod_options_.enabled) {
        qualification_order_.select(draw_percent_, [&](size_t i, float& distance) {
            const auto& b = scene_bounds_[i];
            if (spatial_cull_ && !scene_bounds_visible(b, wvp)) return false;
            const float q[] = {camera.x, camera.y, camera.z};
            for (int k = 0; k < 3; ++k) {
                const float d = (b.lo[k] + b.hi[k]) * .5f - q[k];
                distance += d*d;
            }
            return true;
        });
        keep = qualification_order_.keep.data();
    }
    const auto& movers = tables_.movers();
    auto visible = [&](const SceneDraw& d) {
        if ((d.flags & kSceneDecal) && !decals) return false;
        if (keep && !keep[size_t(&d - scene_draws.data())]) return false;
        if(qualification_) return d.binding_index < 0 || !(d.flags & kSceneInitiallyHidden);
        return d.binding_index < 0 || (size_t(d.binding_index) < movers.size() &&
            (movers[size_t(d.binding_index)].visible || movers[size_t(d.binding_index)].count));
    };
    auto draw_matrix = [&](int32_t mover, bool vertex_light, float emission,
                           bool& is_static, float& previous, const float* from) {
        const float vertex_emission = vertex_light ? emission : 0.f;
        int32_t uploaded = -1;
        if (mover >= 0) {
            float m[16];
            scene_matrix_multiply(from, movers[size_t(mover)].delta, m);
            if (set_vertex_matrix(m, true, vertex_light, vertex_emission)) uploaded = mover;
            is_static = false;
        } else if (!is_static || previous != vertex_emission) {
            set_vertex_matrix(from, true, vertex_light, vertex_emission);
            is_static = true;
        }
        previous = vertex_emission;
        return uploaded;
    };
    auto character_cull = [&](uint32_t material_flags) {
#ifdef ME_VITA
        return draws_inner_faces(material_flags) ? SCE_GXM_CULL_NONE : SCE_GXM_CULL_CW;
#else
        (void)material_flags;
        return SCE_GXM_CULL_NONE;
#endif
    };
    auto material_tint = [&](const SceneMaterial* m, int slot, float tint[4]) {
        const float strength = m ? m->vision_amount(runner_vision_) : 0;
        const float exposure = m && (m->flags & kMaterialVertexLight) ? vertex_exposure_ : exposure_;
        const float gain = exposure * (m ? m->diffuse_gain() : 1.f);
        for (int k = 0; k < 3; ++k) {
            const float base = m ? m->base_color(k, slot >= 0) : .1f;
            tint[k] = gain * (strength > 0 ? base + strength * (m->loi_color[k] - base) : base);
        }
        tint[3] = m ? m->opacity() : 1.f;
    };

    // Classify visible scene draws once into opaque, masked and blended buckets
    // and sort opaque/masked by GXM pipeline/texture state to avoid redundant
    // program, uniform and sampler binds on large scenes (SP01: 4310 draws).
    ++material_audit_.frames;
    const auto lacks_before = material_audit_.no_material + material_audit_.no_texture;
    effect_batches_ = 0;
    if (effect_meshes_ > 0) effect_meshes_ = 0;
    opaque_order_.clear();
    masked_order_.clear();
    blended_order_.clear();
    const bool lamps_on = lamp_.ready && lod_options_.enabled && hsr_opaque_ && !audit_no_lightmap && !scene_lamps_.empty();
    for (size_t i = 0; i < scene_draws.size(); ++i) {
        const SceneDraw& draw = scene_draws[i];
        if (!visible(draw) || tables_.off(draw)) continue;
        const auto [material, slot, lm_slot] = tables_.picture(draw);
        if (material_audit_.draw(material, slot, draw.material_index) && log_)
            log_(("scene_materials LACK " + material_audit_.first).c_str());
#ifdef ME_VITA
        if (slot >= film_first_ && slot < film_first_ + films_.count()) films_.seen(slot - film_first_);
#endif
        const uint32_t flags = material ? material->flags : 0;
        int32_t mover = qualification_ ? -1 : draw.binding_index;
        int32_t last = mover;
        const SceneBinding* body = nullptr;
        if (mover >= 0 && movers[size_t(mover)].count) {
            // One copy of a car serves all that drive with it, so many of them are behind the camera.
            const auto& wearers = movers[size_t(mover)];
            body = &tables_.bindings()[size_t(mover)];
            mover = int32_t(wearers.first);
            last = int32_t(wearers.first + wearers.count) - 1;
        }
        const auto shown = [&](int32_t state) {
            if (!body) return true;
            const auto& s = movers[size_t(state)];
            if (!s.visible) return false;
            if (!body->boxed()) return true;
            float m[16];
            scene_matrix_multiply(wvp, s.delta, m);
            SceneBounds box;
            std::copy_n(body->lo, 3, box.lo);
            std::copy_n(body->hi, 3, box.hi);
            return scene_bounds_visible(box, m);
        };
        if (flags & (kMaterialTranslucent | kMaterialAdditive | kMaterialModulate)) {
#ifdef ME_VITA
            // Clear glass can refract even when its own colour is invisible.
            if (consider && draw.index_count && material->surface &&
                ((distortion && material->surface->bends()) ||
                 (water_bends && material->surface->water && material->opacity() != 0))) {
                for (int state=mover;state<=last;++state) {
                    if (!shown(state)) continue;
                    // Loose scenes have per-draw bounds. The streams are checked below.
                    if (!levels_ && !zone_lod && i<scene_bounds_.size()) {
                        float placed[16];
                        if (state>=0) scene_matrix_multiply(wvp,movers[size_t(state)].delta,placed);
                        if (!scene_bounds_visible(scene_bounds_[i],state>=0 ? placed : wvp)) continue;
                    }
                    bend_.draws.push_back({0,uint32_t(i),state});
                }
            }
#endif
            // Straight alpha with depth writes off has no effect at zero.
            if ((flags & kMaterialConstantOpacity) && material->opacity() == 0.f) continue;
            for (; mover <= last; ++mover) {
            if (!shown(mover)) continue;
            const float* c = &draw_centers[((draw.flags & kSceneDecalOnGlass) ? glass_under(scene_draws, i) : i) * 3];
            float moved[3];
            if (mover >= 0) {
                const float* m = movers[size_t(mover)].delta;
                for (int r = 0; r < 3; ++r)
                    moved[r] = m[r] * c[0] + m[4 + r] * c[1] + m[8 + r] * c[2] + m[12 + r];
                c = moved;
            }
            const float dx = c[0] - camera.x, dy = c[1] - camera.y, dz = c[2] - camera.z;
            const bool on_wall = (draw.flags & (kSceneDecal | kSceneDecalOnGlass)) == kSceneDecal;
            blended_order_.push_back({on_wall ? INFINITY : dx * dx + dy * dy + dz * dz, uint32_t(i), mover});
            }
            continue;
        }
        const bool masked = (flags & kMaterialMasked) != 0;
        const bool vertex_light = (flags & kMaterialVertexLight) != 0;
        const bool two_sided = (flags & kMaterialTwoSided) != 0;
        const uint64_t srgb = (!audit_white_diffuse && slot >= 0 && textures_[size_t(slot)].srgb) ? 1ull : 0ull;
        const uint64_t loi = (material && material->vision_amount(runner_vision_) > 0) ? 1ull : 0ull;
        const uint64_t key =
            (uint64_t(masked ? 1 : 0) << 56) | (uint64_t(vertex_light ? 1 : 0) << 55) |
            (uint64_t(two_sided ? 1 : 0) << 54) | (srgb << 53) | (loi << 52) |
            (uint64_t(flags >> 16) << 36) |
            (uint64_t(uint32_t(lm_slot + 1) & 0xffffu) << 20) |
            (uint64_t(uint32_t(slot + 1) & 0xffffu) << 4);
        // Seven bits at the top: the lamp of the draw, after all the draws that have none. A surface without baked light
        // (a screen, a sky) takes no light at all.
        const int lamp = lamps_on && !masked && !scene_draw_moves(draw) && (vertex_light || lm_slot >= 0)
                             && !(material && material->depth_emission())
                             ? lamp_for(i, scene_draw_channels(draw, lamp_surface_)) : -1;
        const uint64_t lit_key = key | uint64_t(lamp >= 0 && lamp < 127 ? lamp + 1 : 0) << 57;
        for (; mover <= last; ++mover) {
            if (!shown(mover)) continue;
            if (hsr_opaque_ && masked) masked_order_.push_back({key, uint32_t(i), mover});
            else opaque_order_.push_back({lit_key, uint32_t(i), mover});
        }
    }
    sort_world_draws(opaque_order_);
    sort_world_draws(masked_order_);
    sort_world_draws(blended_order_);
    const uint64_t t_after_sort = sceKernelGetProcessTimeWide();

    auto same4 = [](const float a[4], const float b[4]) {
        return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
    };
    const bool use_u32_idx = lod_options_.enabled && !lod_options_.index16;
    const SceGxmIndexFormat idx_fmt = use_u32_idx ? SCE_GXM_INDEX_FORMAT_U32 : SCE_GXM_INDEX_FORMAT_U16;
    const SceGxmCullMode front_cull = !scene_cull_ ? SCE_GXM_CULL_NONE :
                                      scene_cull_flip_ ? SCE_GXM_CULL_CCW : SCE_GXM_CULL_CW;

#ifdef ME_VITA
    if (moving_surfaces || distortion || water_.vs || reflections || mirror_lines) ++surface_counts_.frames;
    if (consider && !bend_.draws.empty()) {
        const auto before = bend_.draws.size();
        if (lod_options_.enabled)
            trim_distortion(bend_.draws, [&](const auto& e) { return surface_visible(e.index, e.mover, wvp); });
        surface_counts_.panes += unsigned(before);
        surface_counts_.clipped += unsigned(before - bend_.draws.size());
    }
    const bool refract=consider && !bend_.draws.empty() && bend_.target;
    if (pipe_ && refract) {
        bend_.active = bend_.use.acquire(frame_index_ + 1, finished_frames_,
            [&](unsigned reader) { ++surface_counts_.waits; wait_serial(reader); });
    }
    if (consider) begin_world(refract);
    const auto submit_reflection = [&](MirrorState& state, const SceneDraw& draw) {
        ++surface_counts_.reflected;
        if (state.first != draw.first_vertex) {
            sceGxmSetVertexStream(context_, 1, static_cast<MirrorFrame*>(mirrors_.frames.base) + draw.first_vertex);
            sceGxmSetVertexStream(context_, 0, static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * sizeof(SceneVertex));
            state.first = draw.first_vertex;
        }
        // Only a streamed level can have a reflection table. It uses 16-bit indices.
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, idx_fmt, index_base_ + draw.first_index, draw.index_count);
        ++stats_.scene_draws;
        stats_.scene_triangles += int(draw.index_count/3);
        ++draw_calls_;
    };
    // A reflection substitutes the base shader in the existing pass. Never apply
    // a response fitted to the original surface to a different material state.
    const auto reflect_draw = [&](MirrorState& state, const MirrorLook& look, const SceneDraw& draw,
                                  const SceneMaterial* material, int slot, int lm_slot, bool glass, bool vertex_light) {
        if (!material || tables_.materials().shown(draw.material_index) != draw.material_index) return false;
        if (state.material != draw.material_index) {
            float tint[4];
            material_tint(material,slot,tint);
            const bool srgb = slot >= 0 && textures_[size_t(slot)].srgb;
            if (!bind_mirror(state,look,glass,vertex_light,wvp,camera,tint,srgb,
                             slot >= 0 ? &textures_[size_t(slot)].gxm : &white_texture_)) return false;
            state.material = draw.material_index;
        }
        if (!vertex_light) {
            const auto* light = lm_slot >= 0 ? &textures_[size_t(lm_slot)].gxm : &white_texture_;
            if (state.light != light) {
                sceGxmSetFragmentTexture(context_, state.light_unit, light);
                state.light = light;
            }
        }
        submit_reflection(state, draw);
        return true;
    };
#endif

    // Opt-in global class order, including characters. Legacy submission is unchanged.
    for (int material_pass = 0; material_pass < (hsr_opaque_ ? 3 : 1); ++material_pass) {
    // Opaque and masked, one draw per material. The lit fragment program
    // samples the cooked lightmap (or the white texel for unlit BSP/light
    // beams) in the same pass.
    if (!hsr_opaque_ || material_pass < 2) {
        const auto& bucket = (hsr_opaque_ && material_pass == 1) ? masked_order_ : opaque_order_;
        if (!bucket.empty()) {
            sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
            sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_ENABLED);
            int cur_cull = -1;
            const SceGxmVertexProgram* cur_vp = nullptr;
            const SceGxmFragmentProgram* cur_fp = nullptr;
            const SceGxmTexture* cur_tex0 = nullptr;
            const SceGxmTexture* cur_tex1 = nullptr;
            const void* cur_vstream = nullptr;
            bool cur_wvp_static = false;
            float cur_emission = 0.f;
            bool cur_frag_valid = false;
            bool cur_frag_vc = false;
            bool cur_frag_masked = false;
            float cur_tint[4] = {}, cur_lm_tint[4] = {}, cur_dir_tint[4] = {};

#ifdef ME_VITA
            MirrorState mirror_state;
            MotionUniforms motion;
#endif
            const auto submit = [&](const SceneDraw& draw) {
                const void* vstream = static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * kVertexStride;
                if (vstream != cur_vstream) {
                    sceGxmSetVertexStream(context_, 0, vstream);
                    cur_vstream = vstream;
                }
                const void* idx_ptr = use_u32_idx
                    ? static_cast<const void*>(static_cast<uint32_t*>(index_mem_.base) + draw.first_index)
                    : static_cast<const void*>(index_base_ + draw.first_index);
                sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, idx_fmt, idx_ptr, draw.index_count);
                ++stats_.scene_draws; stats_.scene_triangles += int(draw.index_count/3);
                ++draw_calls_;
            };
            const auto bind_lightmap = [&](int slot) {
                const auto* texture = !audit_no_lightmap && slot >= 0 ? &textures_[size_t(slot)].gxm : &white_texture_;
                if (texture != cur_tex1) {
                    sceGxmSetFragmentTexture(context_, lm_texture_unit_, texture);
                    cur_tex1 = texture;
                }
            };
            for (auto it = bucket.begin(); it != bucket.end();) {
                const auto& entry = *it++;
                const SceneDraw& draw = scene_draws[entry.index];
#ifdef ME_VITA
                mirror_.surfaces.visit(draw.material_index, entry.index, entry.mover);
#endif
                const auto [material, slot, lm_slot] = tables_.picture(draw);
                const uint32_t flags = material ? material->flags : 0;
                const bool two_sided = (flags & kMaterialTwoSided) != 0;
                const SceGxmCullMode cull = two_sided ? SCE_GXM_CULL_NONE : front_cull;
                if (int(cull) != cur_cull) {
                    sceGxmSetCullMode(context_, cull);
                    cur_cull = int(cull);
                }
                const bool vertex_light = (flags & kMaterialVertexLight) != 0;
                const bool masked = (flags & kMaterialMasked) != 0;
                const bool srgb = !audit_white_diffuse && slot >= 0 && textures_[size_t(slot)].srgb;
                const auto* lamp = masked || !(entry.key >> 57) ? nullptr : &scene_lamps_[size_t(entry.key >> 57) - 1];
#ifdef ME_VITA
                if (material && material->depth_emission()) {
                    cur_vp = nullptr;
                    cur_fp = nullptr;
                    cur_tex0 = cur_tex1 = nullptr;
                    cur_wvp_static = cur_frag_valid = false;
                    const float* delta = entry.mover >= 0 ? movers[size_t(entry.mover)].delta : nullptr;
                    if (bind_emission(material->surface->emission, slot, wvp, delta)) {
                        submit(draw);
                        continue;
                    }
                    // A missing binding must not remove the base layer from the draw list.
                }
                const auto* mirror = lamp || masked || audit_white_diffuse || audit_no_lightmap
                                    ? nullptr : reflection_for(reflections, mirrors_.materials, draw, entry.mover);
                if (mirror) {
                    if (cur_vp != mirror_state.vp || cur_fp != mirror_state.fp) mirror_state = {};
                    cur_vp = nullptr; cur_fp = nullptr; cur_vstream = nullptr;
                    cur_tex0 = cur_tex1 = nullptr;
                    if (reflect_draw(mirror_state,*mirror,draw,material,slot,lm_slot,false,vertex_light)) {
                        // Preserve the sorted order, including coplanar ties. Only
                        // streams and indices can change within this material run.
                        while (it != bucket.end()) {
                            const auto& next = scene_draws[it->index];
                            if (!repeat_reflection(draw, next, it->mover, it->key)) break;
                            mirror_.surfaces.visit(next.material_index, it->index, it->mover);
                            ++surface_counts_.repeated;
                            submit_reflection(mirror_state, next);
                            ++it;
                        }
                        cur_vp = mirror_state.vp;
                        cur_fp = mirror_state.fp;
                        continue;
                    }
                }
#endif
                const SceGxmVertexProgram* vp = lamp ? lamp_.vertex[vertex_light].vs : vertex_light ? vertex_program_vc_ : vertex_program_lit_;
#ifdef ME_VITA
                if (material && material->depth_emission()) vp = emission_.base_vs;
                const bool moving=moving_surfaces && !lamp && material && material->surface && material->surface->motion.active();
                if (moving) {
                    vp = motion_[vertex_light].vs;
                    if (vp != cur_vp) motion = {};
                }
#endif
                if (vp != cur_vp) {
                    sceGxmSetVertexProgram(context_, vp);
                    cur_vp = vp;
                    cur_wvp_static = false;
                }
                choose_lit(srgb, audit_no_lightmap);
                const SceGxmFragmentProgram* fp =
#ifdef ME_VITA
                    material && material->fade_texture >= 0 && material->fade_weight > 0 && !audit_white_diffuse &&
                    !lamp && !vertex_light && !masked && slot >= 0 && lm_slot < 0 ? screen_.fs :
#endif
                    lamp ? lamp_.fragment[vertex_light ? 2 : srgb].fs :
                    material_fragment_program(vertex_light ? 0 : 1, masked, 0);
                active_hsr_ = hsr_opaque_ && !masked;
                if (fp != cur_fp) {
                    sceGxmSetFragmentProgram(context_, fp);
                    cur_fp = fp;
                    cur_frag_valid = false;
                }

                const float emission = material && !audit_no_lightmap ? material->emitted_light(runner_vision_) : 0.f;
                int32_t uploaded = -1;
#ifdef ME_VITA
                if (moving) move_surface(motion,material->surface->motion,vertex_light,emission,wvp,entry.mover);
                else
#endif
                if (!lamp) uploaded = draw_matrix(entry.mover, vertex_light, emission, cur_wvp_static, cur_emission, wvp);

                float tint[4];
                material_tint(material, slot, tint);
#ifdef ME_VITA
                if (fp == screen_.fs && fp) {
                    void* buffer = nullptr;
                    if (sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) continue;
                    tint[3] = material->fade_weight;
                    sceGxmSetUniformDataF(buffer, screen_.tint, 0, 4, tint);
                    sceGxmSetFragmentTexture(context_, screen_.first, &textures_[size_t(slot)].gxm);
                    sceGxmSetFragmentTexture(context_, screen_.second, &textures_[size_t(material->fade_texture)].gxm);
                    cur_tex0 = cur_tex1 = nullptr;
                    cur_frag_valid = false;
                } else
#endif
                if (lamp) {
                    set_lamp(*lamp, vertex_light, srgb, wvp, emission, tint);
                    ++stats_.lamp_draws;
                    cur_wvp_static = cur_frag_valid = false;
                } else if (vertex_light) {
                    if (!cur_frag_valid || !cur_frag_vc || cur_frag_masked != masked || !same4(cur_tint, tint)) {
                        set_fragment_tint(tint, masked);
                        std::copy_n(tint, 4, cur_tint);
                        cur_frag_valid = true;
                        cur_frag_vc = true;
                        cur_frag_masked = masked;
                    }
                } else {
                    float lm_tint[4] = {1, 1, 1, !audit_white_diffuse && slot >= 0 && textures_[size_t(slot)].srgb ? 1.0f : 0.0f};
                    float dir_tint[4] = {emission, 0.f, 0.f, audit_no_lightmap ? 0.f : 1.f};
                    if (audit_no_lightmap) {
                        lm_tint[0] = lm_tint[1] = lm_tint[2] = 0.0f;
                    }
                    if (!cur_frag_valid || cur_frag_vc || cur_frag_masked != masked ||
                        !same4(cur_tint, tint) || !same4(cur_lm_tint, lm_tint) || !same4(cur_dir_tint, dir_tint)) {
                        set_fragment_tints(tint, lm_tint, dir_tint, masked);
                        std::copy_n(tint, 4, cur_tint);
                        std::copy_n(lm_tint, 4, cur_lm_tint);
                        std::copy_n(dir_tint, 4, cur_dir_tint);
                        cur_frag_valid = true;
                        cur_frag_vc = false;
                        cur_frag_masked = masked;
                    }
                }

#ifdef ME_VITA
                if (fp != screen_.fs)
#endif
                {
                    const SceGxmTexture* tex0 = !audit_white_diffuse && slot >= 0 ? &textures_[size_t(slot)].gxm : &white_texture_;
                    if (tex0 != cur_tex0) {
                        sceGxmSetFragmentTexture(context_, texture_unit_, tex0);
                        cur_tex0 = tex0;
                    }
                    if (!vertex_light) bind_lightmap(lm_slot);
                }
                submit(draw);

                // A material fixes cull, programs, diffuse, tint and emission
                // for this pass. Keep the matrix and lightmap per draw. The
                // sort key alone cannot identify a material or a lightmap.
                // NaNs would force the normal caches to upload again.
                if (lamp || !cur_frag_valid || std::isnan(emission) || !same4(cur_tint, tint)) continue;
#ifdef ME_VITA
                // A failed special bind must retry. A screen can also become
                // eligible when the next draw has no lightmap.
                if (mirror || moving || fp == screen_.fs ||
                    (material && (material->depth_emission() || material->fade_texture >= 0))) continue;
#endif
                while (it != bucket.end()) {
                    const auto& next = scene_draws[it->index];
                    if (next.material_index != draw.material_index || (it->key >> 57)) break;
#ifdef ME_VITA
                    if (reflection_for(reflections, mirrors_.materials, next, it->mover)) break;
                    mirror_.surfaces.visit(next.material_index, it->index, it->mover);
#endif
                    // Only a successful upload can cover another draw of
                    // the very same mover. A static draw ends that reuse.
                    if (it->mover < 0 || it->mover != uploaded)
                        uploaded = draw_matrix(it->mover, vertex_light, emission, cur_wvp_static, cur_emission, wvp);
                    if (!vertex_light) bind_lightmap(tables_.picture(next).light);
                    submit(next);
                    ++it;
                }
            }
        }
    }

#ifdef ME_VITA
    if (!hsr_opaque_ || material_pass == 2)
        draw_mirror(scene_draws, wvp, unsigned(scaled ? scene_width_ : width_), unsigned(scaled ? scene_height_ : height_));
#endif
    if (!hsr_opaque_ || material_pass == 2) draw_marks(wvp, camera.znear);
    if (people_shadows && npc_draw_ && (!hsr_opaque_ || material_pass == 2)) draw_body_shadows(wvp, camera);

#ifdef ME_VITA
    if (refract && (!hsr_opaque_ || material_pass==2)) {
        const auto start = sceKernelGetProcessTimeWide();
        draw_distortion(scene_draws,camera,wvp,front_cull,use_u32_idx);
        surface_counts_.resolve.add(sceKernelGetProcessTimeWide() - start);
    }
#endif
    // Blended materials, sorted back to front. Additive order does not matter,
    // but translucent/modulate do; sorting all three by centroid distance keeps
    // the cheap path uniform.
    if ((!hsr_opaque_ || material_pass == 2) && !blended_order_.empty()) {
        sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
        sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
        int cur_cull = -1;
        const SceGxmVertexProgram* cur_vp = nullptr;
        const SceGxmFragmentProgram* cur_fp = nullptr;
        const SceGxmTexture* cur_tex0 = nullptr;
        const SceGxmTexture* cur_tex1 = nullptr;
        const void* cur_vstream = nullptr;
        bool cur_wvp_static = false;
        float cur_emission = 0.f;
        bool cur_frag_valid = false;
        bool cur_frag_vc = false;
        bool cur_frag_masked = false;
        float cur_tint[4] = {}, cur_lm_tint[4] = {}, cur_dir_tint[4] = {};
        float decal_wvp[16];
        bool cur_decal = false;
        pull_decal(wvp, camera.znear, decal_wvp);

#ifdef ME_VITA
        // The selected bank has retired. Only refresh the mask
        // when an airliner survived streaming, visibility and LOD selection.
        bool update_trail = airliner_slot_ >= 0;
        MirrorState mirror_state;
        MotionUniforms motion;
#endif
        for (const auto& entry : blended_order_) {
#ifdef ME_VITA
            // What is behind this glass or this beam comes first. The people are in the opaque class, already drawn.
            if (looks && hsr_opaque_ && draw_particle_looks(*particle_frame, wvp, entry.distance)) {
                cur_cull = -1;
                cur_vp = nullptr; cur_fp = nullptr; cur_vstream = nullptr;
                cur_tex0 = cur_tex1 = nullptr;
                sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
                sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
            }
#endif
            const SceneDraw& draw = scene_draws[entry.index];
            const auto [material, slot, lm_slot] = tables_.picture(draw);
            const uint32_t flags = material ? material->flags : 0;
            const bool dark_behind = (draw.flags & kSceneDarkBehind) && !beam_backs && !beam_slow;
            const bool two_sided = (flags & kMaterialTwoSided) && !dark_behind;
            const SceGxmCullMode cull = two_sided ? SCE_GXM_CULL_NONE : front_cull;
            if (int(cull) != cur_cull) {
                sceGxmSetCullMode(context_, cull);
                cur_cull = int(cull);
            }
#ifdef ME_VITA
            if (material && material->has_depth_gain()) {
                float m[16];
                const bool moved = entry.mover >= 0;
                if (moved) scene_matrix_multiply(wvp, movers[size_t(entry.mover)].delta, m);
                sceGxmSetVertexProgram(context_, haze_.vs);
                sceGxmSetFragmentProgram(context_, haze_.fs);
                void* buffer = nullptr;
                if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) >= 0 && buffer) {
                    sceGxmSetUniformDataF(buffer, haze_.wvp, 0, 16, moved ? m : wvp);
                    sceGxmSetUniformDataF(buffer, haze_.gain, 0, 2, material->loi_color);
                    sceGxmSetVertexStream(context_, 0,
                        static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * kVertexStride);
                    const void* first = use_u32_idx
                        ? static_cast<const void*>(static_cast<uint32_t*>(index_mem_.base) + draw.first_index)
                        : static_cast<const void*>(index_base_ + draw.first_index);
                    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, idx_fmt, first, draw.index_count);
                    ++stats_.scene_draws; stats_.scene_triangles += int(draw.index_count/3);
                    ++draw_calls_;
                }
                cur_vp = nullptr; cur_fp = nullptr; cur_vstream = nullptr;
                continue;
            }
            const bool water = material && material->surface && material->surface->water;
            if (water || (material && material->has_added_light())) {
                const float* delta = entry.mover >= 0 ? movers[size_t(entry.mover)].delta : nullptr;
                if (water ? bind_water(*material, wvp, delta, camera, false)
                          : bind_added_light(*material, slot, wvp, delta, camera, double(t_draw0) / 1e6)) {
                    sceGxmSetVertexStream(context_, 0,
                        static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * kVertexStride);
                    const void* first = use_u32_idx
                        ? static_cast<const void*>(static_cast<uint32_t*>(index_mem_.base) + draw.first_index)
                        : static_cast<const void*>(index_base_ + draw.first_index);
                    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, idx_fmt, first, draw.index_count);
                    ++stats_.scene_draws; stats_.scene_triangles += int(draw.index_count/3);
                    ++draw_calls_;
                }
                cur_vp = nullptr; cur_fp = nullptr; cur_vstream = nullptr;
                cur_tex0 = cur_tex1 = nullptr;
                continue;
            }
#endif
            const bool vertex_light = (flags & kMaterialVertexLight) != 0;
            const bool masked = (flags & kMaterialMasked) != 0;
            const SceGxmVertexProgram* vp = vertex_light ? vertex_program_vc_ : vertex_program_lit_;
#ifdef ME_VITA
            const bool moving=moving_surfaces && material && material->surface && material->surface->motion.active();
            if (moving) vp = motion_[vertex_light].vs;
#endif
            const int blend_mode = (flags & kMaterialAdditive) ? 2 : (flags & kMaterialModulate) ? 3 : 1;
            const bool brightens = draw.flags & kSceneDecalBrightens;
            const SceGxmFragmentProgram* on_light = material && multiplies_frame(*material, draw) ? decal_light_[brightens].fs : nullptr;
#ifdef ME_VITA
            if (const auto* mirror = on_light || brightens || blend_mode != 1 || masked || audit_white_diffuse || audit_no_lightmap
                                ? nullptr : reflection_for(reflections, mirrors_.materials, draw, entry.mover)) {
                if (cur_vp != mirror_state.vp || cur_fp != mirror_state.fp) mirror_state = {};
                cur_vp = nullptr; cur_fp = nullptr; cur_vstream = nullptr;
                cur_tex0 = cur_tex1 = nullptr;
                if (reflect_draw(mirror_state,*mirror,draw,material,slot,lm_slot,true,vertex_light)) {
                    cur_vp = mirror_state.vp;
                    cur_fp = mirror_state.fp;
                    continue;
                }
            }
            if (moving && (vp != cur_vp || cur_decal != bool(draw.flags & kSceneDecal))) motion = {};
#endif
            if (vp != cur_vp) {
                sceGxmSetVertexProgram(context_, vp);
                cur_vp = vp;
                cur_wvp_static = false;
            }
            choose_lit(!audit_white_diffuse && slot >= 0 && textures_[size_t(slot)].srgb, audit_no_lightmap);
            const SceGxmFragmentProgram* fp = on_light ? on_light : brightens ? fragment_decal_ :
                material_fragment_program(vertex_light ? 0 : 1, masked, blend_mode);
            active_hsr_ = hsr_opaque_ && !masked;
            if (fp != cur_fp) {
                sceGxmSetFragmentProgram(context_, fp);
                cur_fp = fp;
                cur_frag_valid = false;
            }

            const float emission = material && !audit_no_lightmap ? material->emitted_light(runner_vision_) : 0.f;
            const bool is_decal = (draw.flags & kSceneDecal) != 0;
            if (is_decal != cur_decal) cur_wvp_static = false;
            cur_decal = is_decal;
#ifdef ME_VITA
            if (moving) move_surface(motion,material->surface->motion,vertex_light,emission,is_decal ? decal_wvp : wvp,entry.mover);
            else
#endif
            draw_matrix(entry.mover, vertex_light, emission, cur_wvp_static, cur_emission, is_decal ? decal_wvp : wvp);

            float tint[4];
            material_tint(material, slot, tint);
            if (material && multiplies_frame(*material, draw)) for (int k = 0; k < 3; ++k) tint[k] = material->loi_color[k];
            const float additive_tint[4] = {0.12f, 0.12f, 0.12f, 1.0f};
            const auto* blend_tint = (flags & kMaterialAdditive) ? additive_tint : tint;
#ifdef ME_VITA
            if (update_trail && slot == airliner_slot_) {
                auto* mask = pipe_ ? sceGxmTextureGetData(&textures_[size_t(slot)].gxm) : airliner_alpha_.base;
                airliner_trail_.update(static_cast<uint8_t*>(mask), t_draw0);
                update_trail = false;
            }
#endif
            if (on_light) {
                cur_frag_valid = false;  // no constants
            } else if (vertex_light) {
                if (!cur_frag_valid || !cur_frag_vc || cur_frag_masked != masked || !same4(cur_tint, blend_tint)) {
                    set_fragment_tint(blend_tint, masked);
                    std::copy_n(blend_tint, 4, cur_tint);
                    cur_frag_valid = true;
                    cur_frag_vc = true;
                    cur_frag_masked = masked;
                }
            } else {
                float lm_tint[4] = {1, 1, 1, !audit_white_diffuse && slot >= 0 && textures_[size_t(slot)].srgb ? 1.0f : 0.0f};
                float dir_tint[4] = {emission, 0.f, 0.f, audit_no_lightmap ? 0.f : 1.f};
                if (audit_no_lightmap) {
                    lm_tint[0] = lm_tint[1] = lm_tint[2] = 0.0f;
                }
                if (!cur_frag_valid || cur_frag_vc || cur_frag_masked != masked ||
                    !same4(cur_tint, blend_tint) || !same4(cur_lm_tint, lm_tint) || !same4(cur_dir_tint, dir_tint)) {
                    set_fragment_tints(blend_tint, lm_tint, dir_tint, masked);
                    std::copy_n(blend_tint, 4, cur_tint);
                    std::copy_n(lm_tint, 4, cur_lm_tint);
                    std::copy_n(dir_tint, 4, cur_dir_tint);
                    cur_frag_valid = true;
                    cur_frag_vc = false;
                    cur_frag_masked = masked;
                }
            }

            const SceGxmTexture* tex0 = !audit_white_diffuse && slot >= 0 ? &textures_[size_t(slot)].gxm : &white_texture_;
            if (tex0 != cur_tex0) {
                sceGxmSetFragmentTexture(context_, texture_unit_, tex0);
                cur_tex0 = tex0;
            }
            if (!vertex_light) {
                const SceGxmTexture* tex1 = !audit_no_lightmap && lm_slot >= 0 ? &textures_[size_t(lm_slot)].gxm : &white_texture_;
                if (tex1 != cur_tex1) {
                    sceGxmSetFragmentTexture(context_, lm_texture_unit_, tex1);
                    cur_tex1 = tex1;
                }
            }
            const void* vstream = static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * kVertexStride;
            if (vstream != cur_vstream) {
                sceGxmSetVertexStream(context_, 0, vstream);
                cur_vstream = vstream;
            }
            const void* idx_ptr = use_u32_idx
                ? static_cast<const void*>(static_cast<uint32_t*>(index_mem_.base) + draw.first_index)
                : static_cast<const void*>(index_base_ + draw.first_index);
            sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, idx_fmt, idx_ptr, draw.index_count);
            ++stats_.scene_draws; stats_.scene_triangles += int(draw.index_count/3);
            ++draw_calls_;
        }
    }

    if (!hsr_opaque_ || material_pass == 2) draw_shines(wvp, camera);

    // Alice: CPU-skinned vertices in a dynamic 24-byte stream, four material
    // sections, drawn with the lit character program: her probe light comes
    // from the baked irradiance around her skinned bounds (docs/NPC.md).
    mark_bodies(material_pass < 2);
    if (alice_draw_ && character_visible_ && character_vertex_base_ && character_index_base_) {
        if ((!hsr_opaque_ || material_pass == 0) && char_light_ && !probes_.empty()) update_character_light(character_vertices(), character_vertex_count_);
        // Bind both programs before reserving the per-draw default uniforms.
        sceGxmSetVertexProgram(context_, char_light_ ? vertex_program_char_ : vertex_program_);
        sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
        sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
        sceGxmSetVertexStream(context_, 0, character_vertex_base_);
        for (int pass = 0; pass < 2; ++pass) {
            for (const AliceSection& section : character_sections_) {
                const AliceMaterial* material = nullptr;
                if (section.material >= 0 &&
                    size_t(section.material) < character_materials_.size())
                    material = &character_materials_[size_t(section.material)];
                const uint32_t flags = material ? material->flags : 0;
                const bool translucent = (flags & kAliceTranslucent) != 0;
                if ((pass == 0) == translucent) continue;
                    if (hsr_opaque_ && material_pass != (translucent ? 2 : (flags & kAliceMasked) ? 1 : 0)) continue;
                int slot = -1;
                if (section.material >= 0 &&
                    size_t(section.material) < character_material_texture_.size())
                    slot = character_material_texture_[size_t(section.material)];
                const float tint = slot >= 0 ? 1.0f : 0.55f;
                sceGxmSetCullMode(context_, character_cull(flags));
                bind_material_fragment(char_light_ ? 2 : 0, (flags & kAliceMasked) != 0, translucent ? 1 : 0);
                set_character_uniforms(wvp, character_light_, arms_shade_.first ? &arms_shade_.second : nullptr, material ? material->second : 0);
                set_character_fragment(tint, slot >= 0 && character_textures_[size_t(slot)].srgb,
                                       (flags & kAliceMasked) != 0);
                sceGxmSetFrontDepthWriteEnable(
                    context_, translucent ? SCE_GXM_DEPTH_WRITE_DISABLED
                                          : SCE_GXM_DEPTH_WRITE_ENABLED);
                sceGxmSetFragmentTexture(
                    context_, char_light_ ? char_texture_unit_ : texture_unit_,
                    slot >= 0 ? &character_textures_[size_t(slot)].gxm : &white_texture_);
                sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                           character_index_base_ + section.first_index, section.index_count);
                ++draw_calls_;
            }
        }
        // The outfit pieces (skirt, bow, ribbon) share the same shader and
        // texture atlas block. They are independent 24-byte vertex streams.
        for (const CharacterPart& part : character_parts_) {
            if (!part.vertices || !part.indices) continue;
            sceGxmSetVertexStream(context_, 0, part.vertices);
            for (int pass = 0; pass < 2; ++pass) {
                for (const AliceSection& section : part.sections) {
                    const AliceMaterial* material = nullptr;
                    if (section.material >= 0 &&
                        size_t(section.material) < part.materials.size())
                        material = &part.materials[size_t(section.material)];
                    const uint32_t flags = material ? material->flags : 0;
                    const bool translucent = (flags & kAliceTranslucent) != 0;
                    if ((pass == 0) == translucent) continue;
                    if (hsr_opaque_ && material_pass != (translucent ? 2 : (flags & kAliceMasked) ? 1 : 0)) continue;
                    int slot = -1;
                    if (section.material >= 0 &&
                        size_t(section.material) < part.material_texture.size())
                        slot = part.material_texture[size_t(section.material)];
                    const float tint = slot >= 0 ? 1.0f : 0.55f;
                    sceGxmSetCullMode(context_, character_cull(flags));
                    bind_material_fragment(char_light_ ? 2 : 0, (flags & kAliceMasked) != 0, translucent ? 1 : 0);
                    set_character_uniforms(wvp, character_light_, legs_shade_.first ? &legs_shade_.second : nullptr, material ? material->second : 0);
                    set_character_fragment(tint, slot >= 0 && character_textures_[size_t(slot)].srgb,
                                           (flags & kAliceMasked) != 0);
                    sceGxmSetFrontDepthWriteEnable(
                        context_, translucent ? SCE_GXM_DEPTH_WRITE_DISABLED
                                              : SCE_GXM_DEPTH_WRITE_ENABLED);
                    sceGxmSetFragmentTexture(
                        context_, char_light_ ? char_texture_unit_ : texture_unit_,
                        slot >= 0 ? &character_textures_[size_t(slot)].gxm : &white_texture_);
                    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES,
                               SCE_GXM_INDEX_FORMAT_U16, part.indices + section.first_index,
                               section.index_count);
                    ++draw_calls_;
                }
            }
        }
        // The overlay expects no depth; restore the level pass's state below.
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    }

    draw_npcs(wvp, camera, material_pass);

    // Bodies with the opaque class, shadows with the blended one. Legacy submission has one pass for both.
    if (!crowd_groups_.empty()) {
        if (!hsr_opaque_ || material_pass == 0) draw_crowd(wvp, 0);
        if (!hsr_opaque_ || material_pass == 2) draw_crowd(wvp, 1);
    }

    mark_bodies(false);
    } // material class passes

    if (contact && contact_vertices_) draw_contacts(*contact, wvp);

    if (particle_frame && !particle_frame->vertices.empty())
        draw_particles(*particle_frame,wvp,particle_probe);
#ifdef ME_VITA
    draw_flares(wvp);
    if (uber_.sky_mask) draw_sky_mask();
#endif

    // Render scale: one linear-filtered quad takes the scene target to the
    // display in a second scene (the overlay stays at the display resolution and
    // is drawn after it). Both scenes are in the same context and frame, so the
    // scene target is flushed and the texture cache invalidated first.
    const uint64_t t_before_end = sceKernelGetProcessTimeWide();
    if (scaled) {
        if (!mid_flush_off) sceGxmMidSceneFlush(context_, SCE_GXM_MEMORY_ATTRIB_READ, nullptr, nullptr);
        end_scene(GpuScene::World, false, particle_probe ? gpu_timing_.vertex() : nullptr,
                  particle_probe ? gpu_timing_.fragment() : nullptr);
        if (empty_.target) {
            sceGxmBeginScene(context_, 0, empty_.target, nullptr, nullptr, nullptr, &empty_.surface, nullptr);
            end_scene(GpuScene::Empty);
        }
#ifdef ME_VITA
        if (light_.seen) draw_light_picture();
        if (hit_.seen) draw_hit_lens();
#endif
        sceGxmBeginScene(context_, 0, render_target_, nullptr, nullptr, display_sync_[current],
                         &color_surface_[current], nullptr);
        sceGxmSetDefaultRegionClipAndViewport(context_, unsigned(width_), unsigned(height_));
        draw_upscale_quad();
#ifdef ME_VITA
        if (!uber_.folded) draw_over();
#endif
    }

    draw_native_ui();
#ifdef ME_VITA
    if (zone_loading_) draw_loading_banner(zone_loading_);
    else {
        if (me_hud) draw_calls_ += me_hud->draw_frame(*this);
        if (me_ui) draw_calls_ += me_ui->draw_frame(*this);
    }
#endif

    // Debug overlay: no depth, no culling, point-sampled font atlas.
    if (overlay_text && overlay_text[0]) {
        sceGxmSetVertexProgram(context_, vertex_program_);
        set_ui_wvp();
        bind_material_fragment(0, true);
        sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
        sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
        draw_text(8.0f, 8.0f, 2.0f, overlay_text, 1.0f, 1.0f, 1.0f);
        ui_frame_ ^= 1;
    }

#ifdef ME_VITA
    if (pipe_) remember_sample();
#endif
    const bool notify_final = !particle_probe || !scaled;
    end_scene(scaled ? GpuScene::Last : GpuScene::World, true, notify_final ? gpu_timing_.vertex() : nullptr,
              notify_final ? gpu_timing_.fragment() : nullptr);
    gpu_timing_.submitted();
    bool timestamp = present_options_.log == PresentationOptions::Log::Cadence;
#ifdef ME_VITA
    timestamp |= bool(levels_);
#endif
    DisplayData data{display_buffer_[back_], vsync_, frame_index_ + 1, unsigned(back_), &present_timing_,
                     timestamp, vsync_interval_, std::exchange(device_frame_, {})};
    data.device.lacks = uint32_t(material_audit_.no_material + material_audit_.no_texture - lacks_before);
    data.device.sprites = effect_batches_;
    data.device.meshes = effect_meshes_;
    auto *shown = display_sync_[front_], *drawn = display_sync_[back_];
    front_ = back_;
    back_ = (back_ + 1) % display_buffers_;
    stats_.draws = draw_calls_;
    ++frame_index_;
#ifdef ME_VITA
    if (const auto next = std::exchange(drawn_, {})) next();
#endif
    end_loading_film();
#ifdef ME_VITA
    const auto queue_start = sceKernelGetProcessTimeWide();
#endif
    const int queued = sceGxmDisplayQueueAddEntry(shown, drawn, &data);
#ifdef ME_VITA
    pipe_times_.present.add(sceKernelGetProcessTimeWide() - queue_start);
    if (pipe_ && queued < 0) fail_submission(context_, "GPU pipeline display submission failed");
#else
    (void)queued;
#endif
    const uint64_t t_after_end = sceKernelGetProcessTimeWide();
    last_draw_phases_ = {pre_select_us,
                         t_after_lod - t_draw0,
                         t_after_sort > t_after_lod ? t_after_sort - t_after_lod : 0,
                         t_before_end > t_after_sort ? t_before_end - t_after_sort : 0,
                         t_after_end > t_before_end ? t_after_end - t_before_end : 0};
}

bool Renderer::create_empty_scene(LogFn log) {
    SceGxmRenderTargetParams params{};
    params.width = params.height = 16;
    params.scenesPerFrame = 1;
    params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
    params.driverMemBlock = -1;
    return alloc_block(&empty_.memory, 4096, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                       SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, "empty_scene", log) &&
           sceGxmColorSurfaceInit(&empty_.surface, SCE_GXM_COLOR_FORMAT_A8B8G8R8, SCE_GXM_COLOR_SURFACE_LINEAR,
                                  SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, 16, 16, 32, empty_.memory.base) >= 0 &&
           sceGxmCreateRenderTarget(&params, &empty_.target) >= 0;
}

// The pipeline owns the final pair. The two profiling modes run separately.
void Renderer::end_scene(GpuScene::Id id, bool last, const SceGxmNotification* vertex, const SceGxmNotification* fragment) {
#ifdef ME_VITA
    if (pipe_) {
        const unsigned serial = frame_index_ + 1, bank = serial & 1;
        auto& v = pipe_->vertex[bank];
        auto& f = pipe_->fragment[bank];
        if (last) v.value = f.value = serial;
        if (sceGxmEndScene(context_, last ? &v : nullptr, last ? &f : nullptr) < 0)
            fail_submission(context_, "GPU pipeline scene submission failed");
        if (last) {
            pipe_->serial.submit(serial);
            waited_previous_frame_ = false;
        }
        return;
    }
#endif
    if (!gpu_scenes_.on()) return void(sceGxmEndScene(context_, vertex, fragment));
    const auto* notes = gpu_scenes_.next();
    sceGxmEndScene(context_, notes ? &notes->vertex : nullptr, notes ? &notes->fragment : nullptr);
    gpu_scenes_.ended(id, last);
}

void Renderer::shutdown() {
    if (shutdown_done_) return;
    shutdown_done_ = true;
    end_loading_film();
    gpu_timing_.shutdown();
    gpu_scenes_.shutdown();
    if (context_) {
        sceGxmFinish(context_);
        sceGxmDisplayQueueFinish();
        collect_presents();
        report_presents();
    }
#ifdef ME_VITA
    report_pipeline();
    release_pipeline();
    levels_.reset();
    level_allocator_.reset();
#endif
    if (patcher_) {
#ifdef ME_VITA
        release_surfaces();
#endif
        if (fragment_decal_) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_decal_);
        for (auto& d : decal_light_) {
            if (d.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, d.fs);
            if (d.program.id) sceGxmShaderPatcherUnregisterProgram(patcher_, d.program.id);
            std::free(d.program.data);
            d = {};
        }
        for (auto* h : {&hsr_[0], &hsr_[1], &hsr_[2], &half_[0], &half_[1]}) {
            for (auto* p : h->patched) if (p) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, p);
            if (h->program.id) sceGxmShaderPatcherUnregisterProgram(patcher_, h->program.id);
        }
#ifdef ME_VITA
        if (emission_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, emission_.fs);
        if (emission_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, emission_.vs);
        if (emission_.base_vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, emission_.base_vs);
        if (emission_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, emission_.fragment.id);
        if (emission_.vertex.id) sceGxmShaderPatcherUnregisterProgram(patcher_, emission_.vertex.id);
#endif
        for (auto& f : lamp_.fragment) {
            if (f.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, f.fs);
            if (f.program.id) sceGxmShaderPatcherUnregisterProgram(patcher_, f.program.id);
        }
        for (auto& v : lamp_.vertex) {
            if (v.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, v.vs);
            if (v.program.id) sceGxmShaderPatcherUnregisterProgram(patcher_, v.program.id);
        }
        if (fragment_post_) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_post_);
        if (fragment_opaque_) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_opaque_);
        if (fragment_blend_) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_blend_);
        if (fragment_additive_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_additive_);
        if (fragment_modulate_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_modulate_);
        if (fragment_lit_opaque_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_lit_opaque_);
        if (fragment_lit_blend_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_lit_blend_);
        if (fragment_lit_additive_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_lit_additive_);
        if (fragment_lit_modulate_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_lit_modulate_);
        if (fragment_vc_) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_vc_);
#ifdef ME_VITA
        if (paint_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_,paint_.fs);
        if (paint_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_,paint_.vs);
        if (paint_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_,paint_.fragment.id);
        if (paint_.vertex.id) sceGxmShaderPatcherUnregisterProgram(patcher_,paint_.vertex.id);
        if (screen_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, screen_.fs);
        if (eye_shadow_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, eye_shadow_.fs);
        if (screen_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, screen_.fragment.id);
        if (eye_shadow_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, eye_shadow_.fragment.id);
        if (fade_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fade_.fs);
        if (fade_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, fade_.fragment.id);
        if (death_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, death_.fs);
        if (death_.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, death_.fragment.id);
        release_cheap_grade();
        release_fog();
        release_charged();
        release_over();
        release_uber();
        release_cheap_light();
        for (auto* fs : {me_ui_.pictures, me_ui_.column_fs, me_ui_.veil_fs})
            if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fs);
        if (me_ui_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, me_ui_.vs);
        for (auto* program : {&me_ui_.vertex, &me_ui_.column, &me_ui_.veil, &me_ui_.open})
            if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
        release_light_pass();
        release_hit_pass();
        release_flares();
        release_second(small_.picture);
        release_mirror();
        release_mirrors();
        if (empty_.target) sceGxmDestroyRenderTarget(empty_.target);
        free_block(&empty_.memory);
        release_speed_blur();
        if (haze_.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, haze_.fs);
        if (haze_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, haze_.vs);
        for (auto* program : {&haze_.vertex, &haze_.fragment})
            if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
        for (auto& kind : added_) {
            if (kind.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, kind.fs);
            if (kind.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, kind.vs);
            for (auto* program : {&kind.vertex, &kind.fragment})
                if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
        }
        for (auto* fragment : air_.fs)
            if (fragment) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment);
        if (air_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, air_.vs);
        for (auto* program : {&air_.vertex, &air_.rotor, &air_.glass})
            if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
#endif
        if (fragment_char_opaque_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_char_opaque_);
        if (fragment_char_blend_)
            sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fragment_char_blend_);
        if (vertex_program_char_)
            sceGxmShaderPatcherReleaseVertexProgram(patcher_, vertex_program_char_);
        if (vertex_program_) sceGxmShaderPatcherReleaseVertexProgram(patcher_, vertex_program_);
        if (vertex_program_lit_)
            sceGxmShaderPatcherReleaseVertexProgram(patcher_, vertex_program_lit_);
        if (vertex_program_lm_)
            sceGxmShaderPatcherReleaseVertexProgram(patcher_, vertex_program_lm_);
        if (vertex_program_vc_) sceGxmShaderPatcherReleaseVertexProgram(patcher_, vertex_program_vc_);
        if (prog_tex_v_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_tex_v_.id);
        if (prog_tex_lit_v_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_tex_lit_v_.id);
        if (prog_tex_lit_f_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_tex_lit_f_.id);
        if (prog_tex_vc_v_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_tex_vc_v_.id);
        if (prog_grade_post_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_grade_post_.id);
        if (prog_tex_f_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_tex_f_.id);
        if (prog_tex_char_v_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_tex_char_v_.id);
        if (prog_tex_char_f_.id) sceGxmShaderPatcherUnregisterProgram(patcher_, prog_tex_char_f_.id);
        for (const auto& variants : particle_fragment_programs_)
            for (auto* fragment : variants)
                if (fragment) sceGxmShaderPatcherReleaseFragmentProgram(patcher_,fragment);
        if (particle_vertex_program_)
            sceGxmShaderPatcherReleaseVertexProgram(patcher_,particle_vertex_program_);
#ifdef ME_VITA
        for (auto& kind : look_shaders_.fs) for (auto& pair : kind) for (auto* fs : pair)
            if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_,fs);
        for (auto& vertex : look_shaders_.vertex) {
            if (vertex.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_,vertex.vs);
            if (vertex.program.id) sceGxmShaderPatcherUnregisterProgram(patcher_,vertex.program.id);
        }
        for (auto& pair : look_shaders_.fragment) for (auto& program : pair)
            if (program.id) sceGxmShaderPatcherUnregisterProgram(patcher_,program.id);
        for (auto* fs : {half_smoke_.join,half_smoke_.clear}) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_,fs);
        if (half_smoke_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_,half_smoke_.vs);
        for (auto* program : {&half_smoke_.vertex,&half_smoke_.pixels[0],&half_smoke_.pixels[1]})
            if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_,program->id);
#endif
        for (auto& program : particle_programs_)
            if (program.id) sceGxmShaderPatcherUnregisterProgram(patcher_,program.id);
        sceGxmShaderPatcherDestroy(patcher_);
        patcher_ = nullptr;
    }
    for (auto* h : {&hsr_[0], &hsr_[1], &hsr_[2], &half_[0], &half_[1]}) { std::free(h->program.data); *h = HsrFragment{}; }
    half_ready_ = false;
#ifdef ME_VITA
    std::free(emission_.fragment.data);
    std::free(emission_.vertex.data);
    emission_ = {};
#endif
    for (auto& f : lamp_.fragment) std::free(f.program.data);
    for (auto& v : lamp_.vertex) std::free(v.program.data);
    lamp_ = {};
    lit_ = &hsr_[1];
    active_hsr_ = false;
    std::free(prog_tex_v_.data);
    std::free(prog_tex_vc_v_.data);
    std::free(prog_grade_post_.data);
    prog_grade_post_ = Program{};
    fragment_post_ = nullptr;
    std::free(prog_tex_f_.data);
#ifdef ME_VITA
    std::free(paint_.vertex.data);
    std::free(paint_.fragment.data);
    paint_ = {};
    std::free(screen_.fragment.data);
    std::free(eye_shadow_.fragment.data);
    screen_ = {};
    eye_shadow_ = {};
    std::free(fade_.fragment.data);
    fade_ = {};
    std::free(death_.fragment.data);
    death_ = {};
    std::free(haze_.vertex.data);
    std::free(haze_.fragment.data);
    haze_ = {};
    for (auto* program : {&me_ui_.vertex, &me_ui_.column, &me_ui_.veil, &me_ui_.open}) std::free(program->data);
    me_ui_ = {};
    for (auto& kind : added_) {
        std::free(kind.vertex.data);
        std::free(kind.fragment.data);
        kind = {};
    }
    std::free(air_.vertex.data);
    std::free(air_.rotor.data);
    std::free(air_.glass.data);
    air_ = {};
#endif
    std::free(prog_tex_char_v_.data);
    std::free(prog_tex_char_f_.data);
    prog_tex_v_ = Program{};
    prog_tex_vc_v_ = Program{};
    prog_tex_f_ = Program{};
    prog_tex_char_v_ = Program{};
    prog_tex_char_f_ = Program{};
    if (context_) {
        sceGxmDestroyContext(context_);
        context_ = nullptr;
    }
    if (scene_target_) {
        sceGxmDestroyRenderTarget(scene_target_);
        scene_target_ = nullptr;
    }
    post_levels_.reset();
    free_block(&post_lut_mem_);
    post_lut_.gamma = 0;
    free_block(&scene_color_mem_);
    free_block(&scene_depth_mem_);
    free_block(&scene_stencil_mem_);
    if (render_target_) {
        sceGxmDestroyRenderTarget(render_target_);
        render_target_ = nullptr;
    }
    for (int i = 0; i < display_buffers_; ++i) {
        if (display_sync_[i]) {
            sceGxmSyncObjectDestroy(display_sync_[i]);
            display_sync_[i] = nullptr;
        }
    }
    free_block(&ui_atlas_mem_);
    ui_staging_.reset();
    ui_pages_.clear();
    ui_resident_.clear();
    ui_sticky_.clear();
    ui_draws_.clear();
    ui_hud_uploaded_ = false;
    reset_marks();
    mark_space_ = nullptr;
    // ui_mem_ exists from init() whether or not upload_scene() ran or failed;
    // free_block() ignores a block that was never allocated.
    free_block(&ui_mem_);
    font_data_ = white_data_ = clear_vertices_ = upscale_vertices_ = nullptr;
    contact_vertices_ = nullptr;
    ui_vertices_[0] = ui_vertices_[1] = nullptr;
    ui_indices_ = clear_indices_ = nullptr;
    reset_character();
    reset_crowd();
    for (auto& program : particle_programs_) std::free(program.data);
#ifdef ME_VITA
    for (auto& vertex : look_shaders_.vertex) std::free(vertex.program.data);
    for (auto& pair : look_shaders_.fragment) for (auto& program : pair) std::free(program.data);
    for (auto* program : {&half_smoke_.vertex,&half_smoke_.pixels[0],&half_smoke_.pixels[1]}) std::free(program->data);
    if (half_smoke_.target) sceGxmDestroyRenderTarget(half_smoke_.target);
    free_block(&half_smoke_.memory);
#endif
    free_block(&particle_ring_);
    free_block(&particle_indices_);
    free_block(&particle_texture_mem_);
    npc_textures_.clear();
    free_block(&npc_tex_mem_);
    free_block(&npc_mem_);
    free_block(&texture_mem_);
#ifdef ME_VITA
    free_block(&airliner_alpha_);
    airliner_trail_ = {};
    airliner_slot_ = -1;
    films_.shutdown();
    // Finish and the display queue drain above precede this handover. GXM
    // context ownership ends here even if the underlying CDRAM stays live.
    if (retain_shared_ && texture_stream_ && shared_texture_mem_.mapped &&
        sceGxmUnmapMemory(shared_texture_mem_.base) >= 0) {
        texture_stream_->retain(shared_texture_mem_.uid, shared_identity_, shared_bytes_);
        shared_texture_mem_ = {};
    }
    free_block(&shared_texture_mem_);
#endif
    free_block(&index_mem_);
    free_block(&vertex_mem_);
    free_block(&patcher_fragment_usse_);
    free_block(&patcher_vertex_usse_);
    free_block(&patcher_buffer_);
    free_block(&fragment_usse_ring_);
    free_block(&fragment_ring_);
    free_block(&vertex_ring_);
    free_block(&vdm_ring_);
    free_block(&stencil_mem_);
    free_block(&depth_mem_);
    free_block(&display_mem_[0]);
    free_block(&display_mem_[1]);
    free_block(&display_mem_[2]);
    if (gxm_initialized_) {
        sceGxmTerminate();
        gxm_initialized_ = false;
    }
}

}  // namespace vita
}  // namespace amr
