// Owned by one chapter. Only memory blocks (never a live GXM mapping)
// can survive the destruction and recreation of the scene renderer.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <psp2/kernel/sysmem.h>

namespace amr::vita {
struct TextureSpan;

class SceneTextureStream {
public:
    SceneTextureStream() = default;
    SceneTextureStream(const SceneTextureStream&) = delete;
    SceneTextureStream& operator=(const SceneTextureStream&) = delete;
    ~SceneTextureStream();

    // Set by the chapter before creating each scene renderer.
    std::string pack_path;

    // Prefetch must validate against the destination zone's loose catalog.
    void set_next_texture_dir(const std::string& dir) { next_texture_dir_ = dir; }

    // Start from the first zone once gameplay resources have been allocated.
    // Leaving early only waits for the current I/O slice.
    bool start(const std::string& path);
    size_t stop();
    const void* prefetched(const std::string& path, const TextureSpan& part) const;
    void release_prefetch();

    // Unmapped shared CDRAM changes hands at most once.
    void retain(SceUID block, uint64_t identity, size_t bytes);
    SceUID take(const TextureSpan& part);

private:
    static int entry(unsigned, void*);
    void read_next();

    SceUID shared_ = -1;
    uint64_t shared_identity_ = 0;
    size_t shared_bytes_ = 0;
    SceUID thread_ = -1, buffer_ = -1;
    std::atomic<bool> cancel_{false};
    std::string path_, next_texture_dir_;
    void* data_ = nullptr;
    uint64_t identity_ = 0;
    size_t stored_ = 0, filled_ = 0;
    uint32_t offset_ = 0;
};
}  // namespace amr::vita
