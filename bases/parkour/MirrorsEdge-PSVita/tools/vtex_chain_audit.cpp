// Host audit of the .vtex mip chains the Vita uploader reads, without GXM.
//
//   amr_vtex_chain <texture dir> [<texture dir> ...]
//
// Prints, per file, the levels, the payload, the chain the uploader copies (each
// level on a 16-byte boundary) and the bytes the container file occupies, then
// one `set` line per directory and the renderer's 256 KiB `amr_tex` block for
// base levels vs the `scene_mips 1` chains. `scan_vita_texture_chain` is the
// same core reader `Renderer::upload_texture_chain` uses, so these totals are
// the numbers the console log's "scene texture chain" lines report.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "core/texture.h"

namespace fs = std::filesystem;
using namespace amr;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: amr_vtex_chain <texture dir> [...]\n");
        return 2;
    }
    int failures = 0;
    for (int a = 1; a < argc; ++a) {
        const std::string dir = argv[a];
        std::vector<std::string> paths;
        std::error_code ec;
        for (const fs::directory_entry& e : fs::directory_iterator(dir, ec)) {
            if (!e.is_regular_file(ec) || e.path().extension() != ".vtex") continue;
            paths.push_back(e.path().string());
        }
        if (ec) {
            std::printf("set %s: %s\n", dir.c_str(), ec.message().c_str());
            ++failures;
            continue;
        }
        std::sort(paths.begin(), paths.end());
        size_t files = 0, levels = 0, payload = 0, chain = 0, file_bytes = 0;
        size_t base_total = 0, chain_total = 0;
        for (const std::string& path : paths) {
            VitaTextureChain c;
            std::string err;
            if (!scan_vita_texture_chain(path, &c, &err)) {
                std::printf("FAIL %s: %s\n", path.c_str(), err.c_str());
                ++failures;
                continue;
            }
            const size_t base = c.levels.front().bytes;
            std::printf("%-32s fmt %u levels %2u base %7u payload %8llu chain %8llu file %8llu\n",
                        fs::path(path).filename().string().c_str(), unsigned(c.format),
                        unsigned(c.levels.size()), unsigned(base),
                        static_cast<unsigned long long>(c.payload_bytes),
                        static_cast<unsigned long long>(c.chain_bytes),
                        static_cast<unsigned long long>(c.file_bytes));
            base_total += (base + 15) / 16 * 16;
            chain_total += vita_texture_scene_arena_bytes(c, true);
            ++files;
            levels += c.levels.size();
            payload += c.payload_bytes;
            chain += c.chain_bytes;
            file_bytes += c.file_bytes;
        }
        std::printf("set %s: %u files, %u levels, %llu B payload, %llu B chain, %llu B files\n",
                    dir.c_str(), unsigned(files), unsigned(levels),
                    static_cast<unsigned long long>(payload),
                    static_cast<unsigned long long>(chain),
                    static_cast<unsigned long long>(file_bytes));
        // Renderer::build_textures' CDRAM block: the reserved slots plus 16 B,
        // rounded up to the 256 KiB SceKernelMemBlock page, base levels vs the
        // chain the `scene_mips 1` path uploads (chart atlases stay base level).
        auto block = [](size_t bytes) { return (bytes + 16 + 0x3FFFFu) / 0x40000u * 0x40000u; };
        std::printf("arena %s: base %llu B, chain %llu B (256 KiB blocks)\n", dir.c_str(),
                    static_cast<unsigned long long>(block(base_total)),
                    static_cast<unsigned long long>(block(chain_total)));
    }
    return failures == 0 ? 0 : 1;
}
