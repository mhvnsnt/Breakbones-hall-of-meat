#include "frame.h"

#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>

#include <algorithm>
#include <cstdarg>
#include <cstdlib>
#include <cstring>

unsigned int _newlib_heap_size_user = 24 * 1024 * 1024;

namespace {
using namespace run;
constexpr unsigned width = 960, height = 544, mib = 1024 * 1024;
constexpr unsigned arenaSize = 32 * mib;
FILE* logfile;
unsigned mappedBytes, cdramBytes, used;
unsigned char* arena;

void report(const char* fmt, ...) {
    if (!logfile) return;
    va_list args;
    va_start(args, fmt);
    std::vfprintf(logfile, fmt, args);
    va_end(args);
    std::fputc('\n', logfile);
    std::fflush(logfile);
}

void check(int rc, int line) {
    if (rc >= 0) return;
    report("ERROR line=%d rc=%08x", line, unsigned(rc));
    sceKernelExitProcess(1);
}
#define CHECK(expr) check((expr), __LINE__)

void* take(size_t bytes) {
    unsigned start = (used + 63) & ~63u;
    if (bytes > arenaSize - start) return nullptr;
    used = start + bytes;
    return arena + start;
}

enum class Region { User, Display, VertexUsse, FragmentUsse };

// Process-lifetime blocks. Keep shader instruction memory separate from data.
void* block(unsigned bytes, Region region = Region::User, unsigned* offset = nullptr) {
    const bool display = region == Region::Display;
    unsigned align = display ? 256 * 1024 : 4096;
    bytes = (bytes + align - 1) & ~(align - 1);
    int id = sceKernelAllocMemBlock("RoofRun", display ? SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW :
                                    SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, bytes, nullptr);
    CHECK(id);
    void* ptr = nullptr;
    CHECK(sceKernelGetMemBlockBase(id, &ptr));
    if (region == Region::VertexUsse) CHECK(sceGxmMapVertexUsseMemory(ptr, bytes, offset));
    else if (region == Region::FragmentUsse) CHECK(sceGxmMapFragmentUsseMemory(ptr, bytes, offset));
    else CHECK(sceGxmMapMemory(ptr, bytes, static_cast<SceGxmMemoryAttribFlags>(
        SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE)));
    (display ? cdramBytes : mappedBytes) += bytes;
    return ptr;
}

void present(const void* data) {
    SceDisplayFrameBuf fb{};
    fb.size = sizeof(fb);
    fb.base = *static_cast<void* const*>(data);
    fb.pitch = fb.width = width;
    fb.height = height;
    fb.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    CHECK(sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME));
    CHECK(sceDisplayWaitSetFrameBuf());
}

const SceGxmProgram* shader(const char* path) {
    FILE* f = std::fopen(path, "rb");
    CHECK(f ? 0 : -1);
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    CHECK(n > 0 && n < 65536 ? 0 : -1);
    std::rewind(f);
    void* data = std::malloc(n);
    CHECK(data && std::fread(data, 1, n, f) == size_t(n) ? 0 : -1);
    std::fclose(f);
    auto program = static_cast<const SceGxmProgram*>(data);
    CHECK(sceGxmProgramCheck(program));
    return program;
}

struct Renderer {
    SceGxmContext* ctx = nullptr;
    SceGxmRenderTarget* target = nullptr;
    SceGxmColorSurface color[2]{};
    SceGxmSyncObject* sync[2]{};
    void* display[2]{};
    SceGxmDepthStencilSurface depth{};
    SceGxmVertexProgram* vertex = nullptr;
    SceGxmFragmentProgram* fragment = nullptr;
    SceGxmShaderPatcher* patcher = nullptr;
    SceGxmShaderPatcherId vid{}, fid{};
    const SceGxmProgramParameter *wvp = nullptr, *tint = nullptr;
    unsigned sampler = 0, draws = 0;
    uint16_t* indices = nullptr;
    Vertex* dynamic = nullptr;
    std::vector<SceGxmTexture> textures;

    void init() {
        SceGxmInitializeParams init{};
        init.displayQueueMaxPendingCount = 1;
        init.displayQueueCallback = present;
        init.displayQueueCallbackDataSize = sizeof(void*);
        init.parameterBufferSize = SCE_GXM_DEFAULT_PARAMETER_BUFFER_SIZE;
        CHECK(sceGxmInitialize(&init));
        for (int i = 0; i < 2; ++i) {
            display[i] = block(width * height * 4, Region::Display);
            CHECK(sceGxmColorSurfaceInit(&color[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE,
                SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT, width, height, width, display[i]));
            CHECK(sceGxmSyncObjectCreate(&sync[i]));
        }
        SceGxmRenderTargetParams rt{};
        rt.width = width;
        rt.height = height;
        rt.scenesPerFrame = 1;
        rt.driverMemBlock = -1;
        CHECK(sceGxmCreateRenderTarget(&rt, &target));
        CHECK(sceGxmDepthStencilSurfaceInit(&depth, SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24,
            SCE_GXM_DEPTH_STENCIL_SURFACE_TILED, width, block(width * height * 4),
            block(width * height * 4)));
        sceGxmDepthStencilSurfaceSetBackgroundDepth(&depth, 1.f);
        SceGxmContextParams params{};
        params.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
        params.hostMem = std::malloc(params.hostMemSize);
        params.vdmRingBufferMemSize = SCE_GXM_DEFAULT_VDM_RING_BUFFER_SIZE;
        params.vdmRingBufferMem = block(params.vdmRingBufferMemSize);
        params.vertexRingBufferMemSize = SCE_GXM_DEFAULT_VERTEX_RING_BUFFER_SIZE;
        params.vertexRingBufferMem = block(params.vertexRingBufferMemSize);
        params.fragmentRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_RING_BUFFER_SIZE;
        params.fragmentRingBufferMem = block(params.fragmentRingBufferMemSize);
        params.fragmentUsseRingBufferMemSize = SCE_GXM_DEFAULT_FRAGMENT_USSE_RING_BUFFER_SIZE;
        params.fragmentUsseRingBufferMem = block(params.fragmentUsseRingBufferMemSize,
            Region::FragmentUsse, &params.fragmentUsseRingBufferOffset);
        CHECK(sceGxmCreateContext(&params, &ctx));
        pipeline();
        arena = static_cast<unsigned char*>(block(arenaSize));
        indices = static_cast<uint16_t*>(block(65536 * 2));
        for (unsigned i = 0; i < 65536; ++i) indices[i] = uint16_t(i);
        dynamic = static_cast<Vertex*>(block(32768 * sizeof(Vertex)));
    }

    void pipeline() {
        SceGxmShaderPatcherParams p{};
        p.hostAllocCallback = [](void*, SceSize n) { return std::malloc(n); };
        p.hostFreeCallback = [](void*, void* mem) { std::free(mem); };
        p.bufferMemSize = p.vertexUsseMemSize = p.fragmentUsseMemSize = 128 * 1024;
        p.bufferMem = block(p.bufferMemSize);
        p.vertexUsseMem = block(p.vertexUsseMemSize, Region::VertexUsse, &p.vertexUsseOffset);
        p.fragmentUsseMem = block(p.fragmentUsseMemSize, Region::FragmentUsse, &p.fragmentUsseOffset);
        CHECK(sceGxmShaderPatcherCreate(&p, &patcher));
        const auto* vs = shader("app0:shaders/tex_vc_v.gxp");
        const auto* fs = shader("app0:shaders/tex_f_opaque.gxp");
        CHECK(sceGxmShaderPatcherRegisterProgram(patcher, vs, &vid));
        CHECK(sceGxmShaderPatcherRegisterProgram(patcher, fs, &fid));
        wvp = sceGxmProgramFindParameterByName(vs, "wvp");
        tint = sceGxmProgramFindParameterByName(fs, "uTint");
        const auto* tex = sceGxmProgramFindParameterByName(fs, "tex");
        CHECK(wvp && tint && tex ? 0 : -1);
        sampler = sceGxmProgramParameterGetResourceIndex(tex);
        SceGxmVertexAttribute attr[] = {{0,0,SCE_GXM_ATTRIBUTE_FORMAT_F32,3,0},
            {0,12,SCE_GXM_ATTRIBUTE_FORMAT_F32,2,0}, {0,20,SCE_GXM_ATTRIBUTE_FORMAT_U8N,4,0}};
        const char* names[] = {"aPosition", "aTexcoord", "aColor"};
        for (int i = 0; i < 3; ++i) {
            const auto* parameter = sceGxmProgramFindParameterByName(vs, names[i]);
            CHECK(parameter ? 0 : -1);
            attr[i].regIndex = sceGxmProgramParameterGetResourceIndex(parameter);
        }
        SceGxmVertexStream stream{sizeof(Vertex), SCE_GXM_INDEX_SOURCE_INDEX_16BIT};
        CHECK(sceGxmShaderPatcherCreateVertexProgram(patcher, vid, attr, 3, &stream, 1, &vertex));
        CHECK(sceGxmShaderPatcherCreateFragmentProgram(patcher, fid,
            SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, nullptr, vs, &fragment));
    }

    void upload(const World& world) {
        textures.resize(world.batches.size() + 1);
        auto* white = static_cast<uint32_t*>(take(256));
        CHECK(white ? 0 : -1);
        std::fill_n(white, 64, 0xffffffffu);
        for (size_t i = 0; i < textures.size(); ++i) {
            auto& tex = textures[i];
            const Batch& b = world.batches[i ? i - 1 : 0];
            CHECK(sceGxmTextureInitLinear(&tex, i ? b.pixels : white,
                SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, i ? b.width : 8, i ? b.height : 8, 1));
            CHECK(sceGxmTextureSetMinFilter(&tex, SCE_GXM_TEXTURE_FILTER_LINEAR));
            CHECK(sceGxmTextureSetMagFilter(&tex, SCE_GXM_TEXTURE_FILTER_LINEAR));
            CHECK(sceGxmTextureSetUAddrMode(&tex, SCE_GXM_TEXTURE_ADDR_REPEAT));
            CHECK(sceGxmTextureSetVAddrMode(&tex, SCE_GXM_TEXTURE_ADDR_REPEAT));
        }
    }

    void draw(const float* matrix, const Vertex* data, unsigned count, unsigned texture) {
        void* uniforms = nullptr;
        CHECK(sceGxmReserveVertexDefaultUniformBuffer(ctx, &uniforms));
        CHECK(sceGxmSetUniformDataF(uniforms, wvp, 0, 16, matrix));
        CHECK(sceGxmReserveFragmentDefaultUniformBuffer(ctx, &uniforms));
        const float white[] = {1,1,1,1};
        CHECK(sceGxmSetUniformDataF(uniforms, tint, 0, 4, white));
        CHECK(sceGxmSetFragmentTexture(ctx, sampler, &textures[texture]));
        CHECK(sceGxmSetVertexStream(ctx, 0, data));
        CHECK(sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, indices, count));
        ++draws;
    }

    void render(unsigned back, const World& world, const Frame& frame) {
        draws = 0;
        CHECK(frame.sky.size() + frame.props.size() + frame.hud.size() <= 32768 ? 0 : -1);
        auto* props = std::copy(frame.sky.begin(), frame.sky.end(), dynamic);
        auto* hud = std::copy(frame.props.begin(), frame.props.end(), props);
        std::copy(frame.hud.begin(), frame.hud.end(), hud);
        CHECK(sceGxmBeginScene(ctx, 0, target, nullptr, nullptr, sync[back], &color[back], &depth));
        sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
        sceGxmSetVertexProgram(ctx, vertex);
        sceGxmSetFragmentProgram(ctx, fragment);
        sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
        draw(Frame::screen, dynamic, frame.sky.size(), 0);
        sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_ENABLED);
        sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
        draw(frame.camera, props, frame.props.size(), 0);
        for (size_t i = 0; i < world.batches.size(); ++i) {
            const auto& b = world.batches[i];
            draw(frame.camera, b.vertices, b.count, i + 1);
        }
        sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
        draw(Frame::screen, hud, frame.hud.size(), 0);
        CHECK(sceGxmEndScene(ctx, nullptr, nullptr));
        CHECK(sceGxmPadHeartbeat(&color[back], sync[back]));
        CHECK(sceGxmDisplayQueueAddEntry(sync[1 - back], sync[back], &display[back]));
        sceGxmFinish(ctx);  // Protect the single dynamic stream and proof readback.
    }

    void shutdown() {
        CHECK(sceGxmDisplayQueueFinish());
        CHECK(sceGxmShaderPatcherReleaseFragmentProgram(patcher, fragment));
        CHECK(sceGxmShaderPatcherReleaseVertexProgram(patcher, vertex));
        CHECK(sceGxmShaderPatcherUnregisterProgram(patcher, fid));
        CHECK(sceGxmShaderPatcherUnregisterProgram(patcher, vid));
        CHECK(sceGxmShaderPatcherDestroy(patcher));
        CHECK(sceGxmDestroyContext(ctx));
        CHECK(sceGxmDestroyRenderTarget(target));
        for (auto s : sync) CHECK(sceGxmSyncObjectDestroy(s));
        CHECK(sceGxmTerminate());
    }
};

float axis(int value) {
    float v = (value - 127.5f) / 127.5f;
    return std::copysign(std::max(0.f, std::abs(v) - 0.18f) / 0.82f, v);
}

Input poll() {
    SceCtrlData pad{};
    if (sceCtrlPeekBufferPositive(0, &pad, 1) < 1) return {};
    Input input;
    input.forward = -axis(pad.ly);
    input.side = axis(pad.lx);
    input.turn = axis(pad.rx) * 2.65f;
    input.tilt = -axis(pad.ry) * 1.7f;
    input.jump = pad.buttons & (SCE_CTRL_CROSS | SCE_CTRL_LTRIGGER);
    input.aim = pad.buttons & SCE_CTRL_RTRIGGER;
    input.retry = pad.buttons & SCE_CTRL_SELECT;
    input.restart = pad.buttons & SCE_CTRL_START;
    return input;
}

void capture(const char* path, const void* framebuffer) {
    if (FILE* f = std::fopen(path, "wb")) {
        // Stage through ordinary user memory rather than passing CDRAM to I/O.
        std::vector<uint32_t> copy(width * height);
        std::memcpy(copy.data(), framebuffer, copy.size() * 4);
        size_t written = std::fwrite(copy.data(), 4, copy.size(), f);
        CHECK(std::fclose(f) == 0 && written == copy.size() ? 0 : -1);
    }
}
}  // namespace

int main() {
    logfile = std::fopen("ux0:data/roofrun/run.log", "w");
    report("MERR00001 boot");
    Renderer gpu;
    gpu.init();
    World world;
    if (!world.load("ux0:data/roofrun/run.mep", take)) {
        report("ERROR missing or invalid ux0:data/roofrun/run.mep");
        return 1;
    }
    gpu.upload(world);
    report("arena_used=%u mapped_user=%u mapped_cdram=%u newlib_reserved=%u",
           used, mappedBytes, cdramBytes, _newlib_heap_size_user);
    bool proof = false, replay = false;
    if (FILE* f = std::fopen("ux0:data/roofrun/probe", "rb")) {
        replay = std::fgetc(f) == 'R';
        std::fclose(f);
        proof = true;
        report("input=%s", replay ? "replay" : "pad");
        report("course_test=%s", testCourse(world.terrain) ? "pass" : "fail");
    }
    CHECK(sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG));
    Player player;
    Frame frame;
    float debt = 0;
    uint64_t previous = sceKernelGetProcessTimeWide(), interval = previous;
    for (unsigned i = 0; ; ++i) {
        const uint64_t now = sceKernelGetProcessTimeWide();
        if (replay) {
            if (i >= 10)
                for (int j = 0; j < 5; ++j) player.step(world.terrain, courseInput(player));
        } else {
            debt += std::min(0.1f, float(now - previous) * 1e-6f);
            Input input = poll();
            while (debt >= tick) { player.step(world.terrain, input); debt -= tick; }
        }
        previous = now;
        frame.build(player, true);
        gpu.render(i & 1, world, frame);
        if (replay && i == 5) capture("ux0:data/roofrun/start.rgba", gpu.display[i & 1]);
        if (replay && i == 103) capture("ux0:data/roofrun/jump.rgba", gpu.display[i & 1]);
        if (replay && i == 355) capture("ux0:data/roofrun/finish.rgba", gpu.display[i & 1]);
        if (i == 0 || (i+1) % 60 == 0) {
            uint64_t end = sceKernelGetProcessTimeWide();
            report("frame=%u draws=%u ticks=%d pos=%.1f,%.1f,%.1f yaw=%.3f jumps=%d gate=%d interval_us=%llu",
                   i+1, gpu.draws, player.ticks, player.pos.x, player.pos.y, player.pos.z,
                   player.yaw, player.jumps, player.gate, (unsigned long long)(end - interval));
            if (i) interval = end;
        }
        if (proof && i == 359) break;
    }
    gpu.shutdown();
    report("proof complete");
    if (logfile) std::fclose(logfile);
    return 0;
}
