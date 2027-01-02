// src/vita and src/core are built into the Vita app, whose printf understands
// `%u`/`%d` but prints a literal "zu" for `%zu` and does not consume the
// argument (tonight's "game npc: manifest zu rows", "8/zu actors bound").
// Keep the size_t formats out of the device sources: this test fails if `%z`
// comes back. Host-only subtrees (src/core/sphinx, src/core/nav) and host-only
// trees (src/host, tools) are excluded; they never reach the Vita printf.
#include "test.h"

#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#ifndef AMR_SOURCE_DIR
#error "AMR_SOURCE_DIR must name the repository root for the format check"
#endif

namespace {

int scan(const std::filesystem::path& path) {
    std::FILE* f = std::fopen(path.string().c_str(), "rb");
    if (!f) return -1;
    std::string text;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, f)) > 0) text.append(buffer, got);
    std::fclose(f);
    int hits = 0;
    for (size_t at = text.find("%z"); at != std::string::npos; at = text.find("%z", at + 2)) {
        std::fprintf(stderr, "%%z format in %s\n", path.string().c_str());
        ++hits;
    }
    return hits;
}

bool host_only(const std::string& rel) {
    // Built only by the host branch of CMakeLists (sphinx, navigation).
    return rel.rfind("core/sphinx/", 0) == 0 || rel.rfind("core/nav/", 0) == 0;
}

bool source_extension(const std::filesystem::path& path) {
    const std::string ext = path.extension().string();
    return ext == ".cpp" || ext == ".h" || ext == ".hpp" || ext == ".inl" || ext == ".cc";
}

}  // namespace

TEST(vita_sources_have_no_size_t_printf_formats) {
    const std::filesystem::path root = std::string(AMR_SOURCE_DIR) + "/src";
    int files = 0, hits = 0;
    CHECK(std::filesystem::is_directory(root));
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        const std::string rel = entry.path().lexically_relative(root).string();
        if (rel.rfind("vita/", 0) != 0 && rel.rfind("core/", 0) != 0) continue;
        if (host_only(rel)) continue;
        if (!source_extension(entry.path())) continue;
        ++files;
        const int found = scan(entry.path());
        CHECK(found >= 0);
        hits += found > 0 ? found : 0;
    }
    CHECK(files > 60);
    CHECK_EQ(hits, 0);
}
