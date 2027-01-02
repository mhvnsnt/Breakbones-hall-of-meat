// The decoder owns the audio and video buffers. Its stop may invalidate both immediately.
// Simulate callbacks and resource lifetimes only. No timing or decoding is inferred here.
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <string>
#include "core/thread_layout.h"

static int blocks, ports, modules, workers, players, errors;
static bool pending, running, fail_start, no_picture, silent, orphan, fail_free;
static void check(bool ok, const char* message) {
    if (!ok) ++errors, std::fprintf(stderr, "%s\n", message);
}

struct SceKernelAllocMemBlockOpt { unsigned size, attr, alignment; };
constexpr int SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT = 1, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW = 1;
static void* storage[8];
int sceKernelAllocMemBlock(const char*, int, unsigned n, void*) {
    for (int i = 1; i < 8; ++i) if (!storage[i]) { storage[i] = std::malloc(n); ++blocks; return i; }
    return -1;
}
int sceKernelGetMemBlockBase(int i, void** p) { *p = storage[i]; return 0; }
int sceKernelFreeMemBlock(int i) {
    if (fail_free && i == 1) return -1;
    std::free(storage[i]);
    storage[i] = nullptr;
    --blocks;
    return 0;
}
void* memalign(size_t, size_t n) { return std::malloc(n); }
namespace amr {
int create_thread(ThreadRole, int (*)(unsigned, void*), unsigned) { ++workers; return 1; }
}
int sceKernelStartThread(int, size_t, void*) {
    check(!silent, "silent film started a sound thread");
    running = !fail_start;
    return running ? 0 : -1;
}
int sceKernelWaitThreadEnd(int, void*, void*) {
    check(running, "wait on a thread that never started");
    running = false;
    return 0;
}
int sceKernelDeleteThread(int) { --workers; return 0; }
uint64_t sceKernelGetProcessTimeWide() { static uint64_t time; return time += 100000; }
void sceKernelDelayThread(int) {}
constexpr int SCE_AUDIO_OUT_PORT_TYPE_BGM = 1, SCE_AUDIO_OUT_MODE_STEREO = 2, SCE_SYSMODULE_AVPLAYER = 3, SCE_TRUE = 1;
int sceAudioOutOpenPort(int, int, int, int) { return ++ports; }
int sceAudioOutReleasePort(int) { --ports; return 0; }
int sceAudioOutOutput(int, void*) { return 0; }
int sceSysmoduleLoadModule(int) { ++modules; return 0; }
int sceSysmoduleUnloadModule(int) { --modules; return 0; }
struct Memory {
    void* objectPointer;
    void* (*allocate)(void*, uint32_t, uint32_t);
    void (*deallocate)(void*, void*);
    void* (*allocateTexture)(void*, uint32_t, uint32_t);
    void (*deallocateTexture)(void*, void*);
};
struct SceAvPlayerInitData { Memory memoryReplacement; int basePriority, numOutputVideoFrameBuffers, autoStart; };
struct SceAvPlayerFrameInfo {
    void* pData;
    struct { struct { unsigned channelCount, size; } audio; struct { unsigned width, height; } video; } details;
};
static Memory memory;
static void *audio, *picture;
int sceAvPlayerInit(SceAvPlayerInitData* info) {
    memory = info->memoryReplacement;
    audio = memory.allocate(memory.objectPointer, 8, 1024);
    picture = memory.allocateTexture(memory.objectPointer, 4096, 960 * 544 * 3 / 2);
    return ++players;
}
int sceAvPlayerAddSource(int, const char*) { return 0; }
int sceAvPlayerSetLooping(int, int) { return 0; }
bool sceAvPlayerGetVideoData(int, SceAvPlayerFrameInfo* info) {
    info->pData = picture;
    info->details.video = {960, 544};
    return !no_picture;
}
bool sceAvPlayerGetAudioData(int, SceAvPlayerFrameInfo*) { return false; }
int sceAvPlayerCurrentTime(int) { return 0; }
bool sceAvPlayerIsActive(int) { return true; }
int sceAvPlayerStop(int) {
    check(!running, "decoder stopped while audio was in use");
    check(!pending, "decoder stopped while GPU still read its frame");
    return 0;
}
int sceAvPlayerClose(int) {
    if (!orphan) memory.deallocate(memory.objectPointer, audio);
    memory.deallocateTexture(memory.objectPointer, picture);
    --players;
    return 0;
}

struct SceGxmTexture {};
using SceGxmMemoryAttribFlags = int;
constexpr int SCE_GXM_MEMORY_ATTRIB_READ = 1, SCE_GXM_MEMORY_ATTRIB_WRITE = 2, SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC0 = 3,
    SCE_GXM_TEXTURE_FILTER_LINEAR = 4;
int sceGxmFinish(void*) { pending = false; return 0; }
int sceGxmMapMemory(void*, unsigned, int) { return 0; }
int sceGxmUnmapMemory(void*) { return 0; }
int sceGxmTextureInitLinear(SceGxmTexture*, void*, int, unsigned, unsigned, int) { return 0; }
void sceGxmTextureSetMinFilter(SceGxmTexture*, int) {}
void sceGxmTextureSetMagFilter(SceGxmTexture*, int) {}
namespace amr::vita {
struct Resources { void* context; bool retired; bool emission = false; };
class Renderer {
public:
    Resources me_ui_resources() const { return {picture, !pending}; }
};
}
// The drawing commands are outside this test. Only sceGxmFinish changes ownership.
#define sceGxmSetYuvProfile(...) ((void)0)
#define sceGxmSetCullMode(...) ((void)0)
#define sceGxmSetTwoSidedEnable(...) ((void)0)
#define sceGxmSetFrontDepthFunc(...) ((void)0)
#define sceGxmSetFrontDepthWriteEnable(...) ((void)0)
#define sceGxmSetVertexProgram(...) ((void)0)
#define sceGxmSetFragmentProgram(...) ((void)0)
#define sceGxmReserveVertexDefaultUniformBuffer(...) 0
#define sceGxmReserveFragmentDefaultUniformBuffer(...) 0
#define sceGxmSetUniformDataF(...) 0
#define sceGxmSetFragmentTexture(...) 0
#define sceGxmSetVertexStream(...) 0
#define sceGxmDraw(...) 0
#include "vita/me_film_gxm.cpp"

int main() {
    amr::vita::Renderer renderer;
    amr::vita::MeFilmGxm screen(nullptr);
    screen.attach(&renderer);
    for (int i = 0; i < 6; ++i) {
        fail_start = i == 1;
        no_picture = i == 2;
        silent = i == 3;
        orphan = i == 4;
        bool ok = screen.open({"test", 1., silent ? "" : "sound", "test.mp4"}, false);
        check(ok == (!fail_start && !no_picture), "wrong open result");
        pending = ok;
        screen.close();
        screen.close();
        const auto m = screen.bytes();
        check(!blocks && !ports && !workers && !players && !modules && !m.video && !m.main, "resources still held");
        check(m.main_most == 1024 && m.video_most == 1048576, "wrong peak");
    }
    fail_free = true;
    check(screen.open({"test", 1., "sound", "test.mp4"}, false), "failed to reopen");
    screen.close();
    check(screen.bytes().video == 3 * 256 * 1024 && screen.bytes().free_error == -1, "failed free was reported as released");
    fail_free = false;
    check(screen.open({"test", 1., "", "test.mp4"}, false), "failed to reopen after free error");
    screen.close();
    check(screen.bytes().video == 3 * 256 * 1024, "next film hid a previous leak");
    sceKernelFreeMemBlock(1);
    return errors ? 1 : 0;
}
