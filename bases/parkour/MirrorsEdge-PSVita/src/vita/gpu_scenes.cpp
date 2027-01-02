#include "vita/gpu_scenes.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
namespace amr { namespace vita {
const char* GpuScene::name(int id) {
    static const char* const names[Count] = {"world", "haze", "glare", "glare_across", "glare_down", "cheap_haze", "cheap_glow",
        "cheap_blur", "cheap_join", "lens", "lens_across", "lens_down", "cheap_lens", "cheap_lens_blur", "cheap_lens_join",
        "taser_field", "last", "empty", "fog", "flash", "small", "mirror", "smoke", "light_uber_240", "opaque", "distortion"};
    return id >= 0 && id < Count ? names[id] : "?";
}

bool GpuFrames::write(const std::string& path, const std::string& scene, const std::string& checkpoint) {
    const uint64_t end = count();
    if (!on() || end <= written_) return true;
    const uint64_t first = std::max(written_, end > records_.size() ? end - records_.size() : 0);
    struct Header {
        char magic[4];
        uint32_t version, record_bytes, records, lost, scenes;
        char scene[64], checkpoint[40], names[32][16];
    } header{{'M', 'E', 'G', 'S'}, 1, sizeof(GpuFrame), uint32_t(end - first), uint32_t(first - written_), GpuScene::Count, {}, {}, {}};
    static_assert(sizeof header == 640 && GpuScene::Count <= 32, "tools/gpu_scenes.py reads this layout");
    const auto name = scene.substr(scene.find_last_of("/\\") + 1);
    std::strncpy(header.scene, name.c_str(), sizeof header.scene - 1);
    std::strncpy(header.checkpoint, checkpoint.c_str(), sizeof header.checkpoint - 1);
    for (int i = 0; i < GpuScene::Count; ++i) std::strncpy(header.names[i], GpuScene::name(i), 15);
    std::FILE* file = std::fopen(path.c_str(), "ab");
    if (!file) return false;
    bool ok = std::fwrite(&header, sizeof header, 1, file) == 1;
    for (uint64_t at = first; ok && at < end;) {
        const size_t offset = size_t(at % records_.size());
        const size_t n = size_t(std::min<uint64_t>(end - at, records_.size() - offset));
        ok = std::fwrite(&records_[offset], sizeof(GpuFrame), n, file) == n;
        at += n;
    }
    ok = !std::fclose(file) && ok;
    if (ok) lost_ += first - written_, written_ = end;
    return ok;
}
} }
