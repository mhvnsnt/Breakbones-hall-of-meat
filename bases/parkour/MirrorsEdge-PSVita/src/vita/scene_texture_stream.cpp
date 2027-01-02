#include "core/vfs.h"
#include "vita/scene_texture_stream.h"
#include "core/native_thread.h"
#include "core/thread_layout.h"
#include "vita/texture_pack.h"

#include <algorithm>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/threadmgr.h>

namespace amr::vita {
SceneTextureStream::~SceneTextureStream() {
    release_prefetch();
    if (shared_ >= 0) sceKernelFreeMemBlock(shared_);
}

bool SceneTextureStream::start(const std::string& path) {
    release_prefetch();
    TexturePack index;
    std::string why;
    if (!index.open(path, why)) return false;
    if (!next_texture_dir_.empty() && path != next_texture_dir_ + "/textures.vtp" &&
        !index.current_generation(path, next_texture_dir_)) return false;
    const auto& src = index.spans[TexturePack::kLocal];
    // Pull only this zone's compressed bytes. The game/sound heap, display
    // and current GXM resources already exist. Leave room for other workers.
    const size_t size = (src.stored + 4095u) & ~4095u;
    SceKernelFreeMemorySizeInfo mem{};
    mem.size = sizeof mem;
    if (!size || size > 24u * 1024 * 1024 || sceKernelGetFreeMemorySize(&mem) < 0 ||
        mem.size_user < size + 8u * 1024 * 1024) return false;
    path_ = path;
    cancel_.store(false);
    offset_ = src.offset;
    identity_ = src.identity;
    stored_ = src.stored;
    buffer_ = sceKernelAllocMemBlock("me_zone_textures", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, size, nullptr);
    if (buffer_ >= 0 && sceKernelGetMemBlockBase(buffer_, &data_) >= 0) {
        thread_ = create_thread(ThreadRole::TextureRead, entry, 32 * 1024);
        if (thread_ >= 0) {
            auto* self = this;
            if (sceKernelStartThread(thread_, sizeof self, &self) >= 0) return true;
            sceKernelDeleteThread(thread_);
            thread_ = -1;
        }
    }
    release_prefetch();
    return false;
}

int SceneTextureStream::entry(unsigned, void* arg) {
    NativeThreadScope cleanup;
    (*static_cast<SceneTextureStream**>(arg))->read_next();
    return 0;
}

void SceneTextureStream::read_next() {
    auto file = vfs::File::open(path_);
    if (file && file->seek(offset_)) {
        while (!cancel_.load() && filled_ < stored_) {
            const size_t n = std::min<size_t>(64 * 1024, stored_ - filled_);
            const auto got = file->read(static_cast<uint8_t*>(data_) + filled_, n);
            if (got <= 0 || size_t(got) > n) break;
            filled_ += size_t(got);
            // Give streamed music and collision reads priority on the card.
            for (int i = 0; i < 10 && filled_ < stored_ && !cancel_.load(); ++i)
                sceKernelDelayThread(10000);
        }
    }
}

size_t SceneTextureStream::stop() {
    if (thread_ >= 0) {
        cancel_.store(true);
        sceKernelWaitThreadEnd(thread_, nullptr, nullptr);
        sceKernelDeleteThread(thread_);
        thread_ = -1;
    }
    return filled_;
}

const void* SceneTextureStream::prefetched(const std::string& path, const TextureSpan& part) const {
    // All reads of the progress counter happen after joining the worker.
    return thread_ < 0 && stored_ && filled_ == stored_ && stored_ == part.stored &&
           identity_ == part.identity && path_ == path ? data_ : nullptr;
}

void SceneTextureStream::release_prefetch() {
    stop();
    if (buffer_ >= 0) sceKernelFreeMemBlock(buffer_);
    buffer_ = -1;
    data_ = nullptr;
    filled_ = stored_ = 0;
}

void SceneTextureStream::retain(SceUID block, uint64_t identity, size_t bytes) {
    if (shared_ >= 0) sceKernelFreeMemBlock(shared_);
    shared_ = block;
    shared_identity_ = identity;
    shared_bytes_ = bytes;
}

SceUID SceneTextureStream::take(const TextureSpan& part) {
    const SceUID block = shared_;
    shared_ = -1;
    if (block < 0 || part.reusable(shared_identity_, shared_bytes_)) return block;
    sceKernelFreeMemBlock(block);
    return -1;
}
}  // namespace amr::vita
