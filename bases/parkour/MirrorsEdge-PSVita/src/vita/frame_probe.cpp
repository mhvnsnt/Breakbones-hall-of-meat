#include "vita/frame_probe.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
namespace amr { namespace vita {
bool FrameProbe::write(const std::string& path, const std::string& scene, const std::string& checkpoint,
                       uint64_t end) {
    end = std::min(end, count_);
    if (!on() || end <= written_) return true;
    const uint64_t first = std::max(written_, count_ > records_.size() ? count_ - records_.size() : 0);
    if (first >= end) return true;
    struct Header {
        char magic[4];
        uint32_t version, record_bytes, records, lost;
        char scene[64], checkpoint[44];
    } header{{'M', 'E', 'F', 'P'}, 5, sizeof(FrameRecord), uint32_t(end - first), uint32_t(first - written_), {}, {}};
    static_assert(sizeof header == 128, "tools/frame_probe.py reads this layout");
    const auto name = scene.substr(scene.find_last_of("/\\") + 1);
    std::strncpy(header.scene, name.c_str(), sizeof header.scene - 1);
    std::strncpy(header.checkpoint, checkpoint.c_str(), sizeof header.checkpoint - 1);
    std::FILE* file = std::fopen(path.c_str(), "ab");
    if (!file) return false;
    bool ok = std::fwrite(&header, sizeof header, 1, file) == 1;
    for (uint64_t at = first; ok && at < end;) {
        const size_t offset = size_t(at % records_.size());
        const size_t n = size_t(std::min<uint64_t>(end - at, records_.size() - offset));
        ok = std::fwrite(&records_[offset], sizeof(FrameRecord), n, file) == n;
        at += n;
    }
    ok = !std::fclose(file) && ok;
    if (ok) written_ = end;
    return ok;
}
} }
