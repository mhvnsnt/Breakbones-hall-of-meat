#include "vita/me_film_gxm.h"

#include <psp2/audioout.h>
#include <psp2/avplayer.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/sysmodule.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <malloc.h>

#include "core/thread_layout.h"
#include "core/ui/draw_batches.h"
#include "vita/render.h"

namespace amr::vita {

namespace {

constexpr int kWidth = 960, kHeight = 544;  // of every film that the tool makes
constexpr int kPictures = 3;                // one decoded, one waiting, one that the GPU reads
constexpr int kGrain = 1024;                // stereo samples of one packet of AAC
constexpr uint64_t kFirstPicture = 3000000;  // us: a film that shows nothing by then does not work

// What the GPU reads is made of whole pieces of video memory.
constexpr uint32_t up(uint32_t n, uint32_t to) { return (n + to - 1) / to * to; }

}  // namespace

void MeFilmGxm::count(size_t size, bool video, bool more) {
    auto& now = video ? memory_.video : memory_.main;
    auto& most = video ? memory_.video_most : memory_.main_most;
    now = more ? now + size : now - size;
    if (now > most) most = now;
}

void* MeFilmGxm::take(uint32_t alignment, uint32_t size, bool video) {
    std::lock_guard lock(guard_);
    Block block;
    block.video = video;
    void* data = nullptr;
    if (video) {
        block.size = up(size, 256 * 1024);
        SceKernelAllocMemBlockOpt option{};
        option.size = sizeof option;
        option.attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT;
        option.alignment = alignment < 256u * 1024 ? 256u * 1024 : alignment;
        block.id = sceKernelAllocMemBlock("me_film", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, block.size, &option);
        if (block.id < 0) return nullptr;
        count(block.size, true, true);
        if (sceKernelGetMemBlockBase(block.id, &data) < 0 ||
            sceGxmMapMemory(data, block.size, static_cast<SceGxmMemoryAttribFlags>(SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE)) < 0) {
            release_video(block);
            return nullptr;
        }
    } else {
        block.size = size;
        data = memalign(alignment < 8u ? 8u : alignment, size);
        if (!data) return nullptr;
        count(block.size, false, true);
    }
    blocks_[data] = block;
    return data;
}

void MeFilmGxm::release_video(const Block& block) {
    const int rc = sceKernelFreeMemBlock(block.id);
    if (rc < 0) memory_.free_error = rc;
    else count(block.size, true, false);
}

void MeFilmGxm::give(void* data) {
    std::lock_guard lock(guard_);
    const auto it = blocks_.find(data);
    if (it == blocks_.end()) return;
    if (it->second.video) {
        sceGxmUnmapMemory(data);
        release_video(it->second);
    } else {
        std::free(data);
        count(it->second.size, false, false);
    }
    blocks_.erase(it);
}

void MeFilmGxm::attach(Renderer* renderer) {
    if (renderer == renderer_) return;
    close();
    renderer_ = renderer;
}

bool MeFilmGxm::fail(const char* what, int code) {
    char line[128];
    std::snprintf(line, sizeof line, "film: %s 0x%08x", what, unsigned(code));
    if (log_) log_(line);
    return false;
}

bool MeFilmGxm::open(const MeFilm& film, bool loop) {
    if (opened_ || !renderer_) return fail("no renderer", 0);
    opened_ = true;  // from here on `close` has something to give back
    // Keep any unreleased blocks visible across subsequent films.
    memory_.main_most = memory_.main;
    memory_.video_most = memory_.video;
    length_ = loop ? film.seconds : 0.;
    int rc = sceSysmoduleLoadModule(SCE_SYSMODULE_AVPLAYER);
    if (rc < 0) return fail("the module", rc);
    module_ = true;
    SceAvPlayerInitData init{};
    init.memoryReplacement.objectPointer = this;
    init.memoryReplacement.allocate = [](void* self, uint32_t a, uint32_t n) { return static_cast<MeFilmGxm*>(self)->take(a, n, false); };
    init.memoryReplacement.deallocate = [](void* self, void* p) { static_cast<MeFilmGxm*>(self)->give(p); };
    init.memoryReplacement.allocateTexture = [](void* self, uint32_t a, uint32_t n) { return static_cast<MeFilmGxm*>(self)->take(a, n, true); };
    init.memoryReplacement.deallocateTexture = init.memoryReplacement.deallocate;
    init.basePriority = 0xA0;
    init.numOutputVideoFrameBuffers = kPictures;
    init.autoStart = SCE_TRUE;
    player_ = sceAvPlayerInit(&init);
    // The number may be an address, which is negative too: only the codes of the header are errors.
    if (!player_ || (uint32_t(player_) >> 16) == 0x806A) return fail("the player", std::exchange(player_, 0));
    if ((rc = sceAvPlayerAddSource(player_, film.file.c_str())) < 0) return fail(film.file.c_str(), rc);
    if (loop) sceAvPlayerSetLooping(player_, SCE_TRUE);
    const auto corners = static_cast<ui::UiVertex*>(take(4096, 4096, true));
    if (!corners) return fail("no video memory", 0);
    for (int i = 0; i < 4; ++i) {
        const float u = float(i == 1 || i == 2), v = float(i > 1);
        corners[i] = {u * kWidth, v * kHeight, u, v, {255, 255, 255, 255}};
    }
    vertices_ = corners;
    if (!film.sound.empty()) {
        port_ = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, kGrain, 48000, SCE_AUDIO_OUT_MODE_STEREO);
        if (port_ < 0) return fail("the port of the sound", std::exchange(port_, -1));
        leave_ = false;
        thread_ = create_thread(ThreadRole::FilmSound, sound, 16 * 1024);
        if (thread_ < 0) return fail("the thread of the sound", thread_);
        auto* self = this;
        if ((rc = sceKernelStartThread(thread_, sizeof self, &self)) < 0) {
            sceKernelDeleteThread(std::exchange(thread_, -1));
            return fail("starting the sound", rc);
        }
    }
    const auto begin = sceKernelGetProcessTimeWide();
    while (!picture_there_ && sceKernelGetProcessTimeWide() - begin < kFirstPicture) {
        flush();
        if (!picture_there_) sceKernelDelayThread(2000);
    }
    if (!picture_there_) return fail("no picture came", 0);
    const auto peak = bytes();
    char line[160];
    std::snprintf(line, sizeof line, "film: %s starts after %.1f ms, main %u KiB, video %u KiB", film.name.c_str(),
                  double(sceKernelGetProcessTimeWide() - begin) / 1000., unsigned(peak.main_most / 1024), unsigned(peak.video_most / 1024));
    if (log_) log_(line);
    return true;
}

// The player holds the samples until the next call, and the port returns while it still reads its buffer: two of ours.
int MeFilmGxm::sound(unsigned, void* given) {
    auto& self = **static_cast<MeFilmGxm**>(given);
    static int16_t samples[2][kGrain * 2];
    int turn = 0, filled = 0;
    while (!self.leave_) {
        SceAvPlayerFrameInfo info{};
        if (self.port_ < 0 || !sceAvPlayerGetAudioData(self.player_, &info) || !info.pData) {
            sceKernelDelayThread(4000);
            continue;
        }
        const int channels = info.details.audio.channelCount;
        const auto* from = reinterpret_cast<const int16_t*>(info.pData);
        int left = channels ? int(info.details.audio.size / 2 / unsigned(channels)) : 0;
        for (; left > 0 && !self.leave_; --left, from += channels) {
            samples[turn][filled * 2] = from[0];
            samples[turn][filled * 2 + 1] = from[channels > 1 ? 1 : 0];
            if (++filled < kGrain) continue;
            sceAudioOutOutput(self.port_, samples[turn]);
            turn ^= 1, filled = 0;
        }
    }
    if (self.port_ >= 0) sceAudioOutOutput(self.port_, nullptr);  // returns when the last buffer has been heard
    return 0;
}

double MeFilmGxm::seconds() {
    const double now = player_ ? double(sceAvPlayerCurrentTime(player_)) / 1000. : 0.;
    return length_ > 0. && now >= length_ ? std::fmod(now, length_) : now;
}

bool MeFilmGxm::over() { return !player_ || !sceAvPlayerIsActive(player_); }

void MeFilmGxm::flush() {
    SceAvPlayerFrameInfo info{};
    if (!player_ || !sceAvPlayerGetVideoData(player_, &info) || !info.pData) return;
    // The player gives NV12: the light, then one plane with Cb and Cr by turns.
    picture_there_ = sceGxmTextureInitLinear(&picture_, info.pData, SCE_GXM_TEXTURE_FORMAT_YVU420P2_CSC0, info.details.video.width,
                                             info.details.video.height, 0) >= 0;
    sceGxmTextureSetMinFilter(&picture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(&picture_, SCE_GXM_TEXTURE_FILTER_LINEAR);
}

int MeFilmGxm::draw_frame(const Renderer& renderer) const {
    if (!picture_there_ || !vertices_ || renderer_ != &renderer) return 0;
    const auto r = renderer.me_ui_resources();
    auto* ctx = r.context;
    // The matrix that the PC gives its film shader: BT.601 with 16 to 235.
    sceGxmSetYuvProfile(ctx, 0, SCE_GXM_YUV_PROFILE_BT601_STANDARD);
    sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(ctx, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(ctx, r.vertex);
    sceGxmSetFragmentProgram(ctx, r.pictures);
    const float ortho[16] = {2.f / kWidth, 0, 0, 0, 0, -2.f / kHeight, 0, 0, 0, 0, 0, 0, -1, 1, 0, 1};
    const float white[4] = {1, 1, 1, 1}, never = -1.f, none = 0.f;
    void* to = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(ctx, &to) < 0 || !to || sceGxmSetUniformDataF(to, r.wvp, 0, 16, ortho) < 0 ||
        (r.emission && sceGxmSetUniformDataF(to, r.emission, 0, 1, &none) < 0) ||
        sceGxmReserveFragmentDefaultUniformBuffer(ctx, &to) < 0 || !to || sceGxmSetUniformDataF(to, r.tint, 0, 4, white) < 0 ||
        sceGxmSetUniformDataF(to, r.cutoff, 0, 1, &never) < 0 || sceGxmSetFragmentTexture(ctx, r.unit, &picture_) < 0 ||
        sceGxmSetVertexStream(ctx, 0, vertices_) < 0) return 0;
    return sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, r.indices, 6) >= 0;
}

void MeFilmGxm::close() {
    if (!opened_) return;
    // Both consumers borrow decoder buffers. A skip may arrive before the previous
    // frame retires, and the mixer may still be copying the samples of a packet.
    leave_ = true;
    if (thread_ >= 0) {
        sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
        sceKernelDeleteThread(thread_);
    }
    if (renderer_)
        if (const auto r = renderer_->me_ui_resources(); r.context && !r.retired) sceGxmFinish(r.context);
    if (player_) {
        sceAvPlayerStop(player_);
        if (const int rc = sceAvPlayerClose(player_); rc < 0) fail("closing the player", rc);
    }
    if (port_ >= 0) sceAudioOutReleasePort(port_);
    if (vertices_) give(vertices_);
    if (!blocks_.empty()) fail("pieces of memory that the player left", int(blocks_.size()));
    while (!blocks_.empty()) give(blocks_.begin()->first);
    if (module_) sceSysmoduleUnloadModule(SCE_SYSMODULE_AVPLAYER);
    player_ = 0, port_ = thread_ = -1;
    vertices_ = nullptr;
    module_ = opened_ = picture_there_ = false;
    if (log_) {
        const auto m = bytes();
        char line[160];
        std::snprintf(line, sizeof line, "film: closed main_peak=%u video_peak=%u main_left=%u video_left=%u free_rc=0x%08x",
                      unsigned(m.main_most), unsigned(m.video_most), unsigned(m.main), unsigned(m.video), unsigned(m.free_error));
        log_(line);
    }
}

}  // namespace amr::vita
