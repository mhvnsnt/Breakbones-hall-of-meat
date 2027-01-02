// Cooks the AMB1 body blob for every package in a directory (host only).
//
//   amr_body_cook --packages DIR --out DIR [--packs A,B,...] [--pack-id HEX64]
//                 [--revision HEX64] [--dry-run]
//
// The output is deterministic: same package bytes, core revision and pack id,
// same .amb bytes. Without --pack-id the cook writes an unbound draft (32 zero
// digits) and tools/amr_stage_pack.py binds it to the staged pack id, exactly
// as it does for world.acc.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "core/body_blob.h"
#include "core/body_blob_cook.h"

namespace {

std::vector<std::string> split_list(const std::string& s) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= s.size()) {
        const size_t comma = s.find(',', at);
        const std::string item = s.substr(at, comma == std::string::npos ? std::string::npos
                                                                        : comma - at);
        if (!item.empty()) out.push_back(item);
        if (comma == std::string::npos) break;
        at = comma + 1;
    }
    return out;
}

void usage() {
    std::printf(
        "amr_body_cook --packages DIR --out DIR [--packs A,B,...] [--pack-id HEX64]\n"
        "              [--revision HEX64] [--dry-run]\n"
        "Cook the AMB1 body blob (<pack>.amb) for each package. The default pack\n"
        "set is every .upk in the directory; --dry-run computes and hashes without\n"
        "writing. The core revision defaults to the compiled one (%s).\n",
        amr::body_blob_revision());
}

}  // namespace

int main(int argc, char** argv) {
    std::string packages;
    std::string out;
    std::string packs;
    std::string pack_id;
    std::string revision;
    bool dry_run = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&](std::string* dst) {
            if (i + 1 >= argc) return false;
            *dst = argv[++i];
            return true;
        };
        if (arg == "--packages") {
            if (!value(&packages)) return 2;
        } else if (arg == "--out") {
            if (!value(&out)) return 2;
        } else if (arg == "--packs") {
            if (!value(&packs)) return 2;
        } else if (arg == "--pack-id") {
            if (!value(&pack_id)) return 2;
        } else if (arg == "--revision") {
            if (!value(&revision)) return 2;
        } else if (arg == "--dry-run") {
            dry_run = true;
        } else if (arg == "--help" || arg == "-h") {
            usage();
            return 0;
        } else {
            std::fprintf(stderr, "amr_body_cook: unknown argument %s\n", arg.c_str());
            usage();
            return 2;
        }
    }
    if (packages.empty() || out.empty()) {
        usage();
        return 2;
    }

    std::vector<std::string> names = split_list(packs);
    if (names.empty()) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(packages, ec)) {
            if (!entry.is_regular_file()) continue;
            const std::string name = entry.path().filename().string();
            if (name.size() > 4 && name.compare(name.size() - 4, 4, ".upk") == 0)
                names.push_back(name.substr(0, name.size() - 4));
        }
        std::sort(names.begin(), names.end());
    }
    if (names.empty()) {
        std::fprintf(stderr, "amr_body_cook: no packages under %s\n", packages.c_str());
        return 1;
    }
    if (!dry_run) {
        std::error_code ec;
        std::filesystem::create_directories(out, ec);
        if (ec) {
            std::fprintf(stderr, "amr_body_cook: cannot create %s\n", out.c_str());
            return 1;
        }
    }

    uint64_t raw_total = 0, stored_total = 0, file_total = 0;
    uint32_t exports = 0, prefixes = 0, wholes = 0;
    int failed = 0;
    for (const std::string& name : names) {
        const std::string source = packages + "/" + name + ".upk";
        const std::string dest = out + "/" + name + ".amb";
        amr::BodyCookInfo info;
        std::string error;
        if (!amr::body_cook_package(source, pack_id, revision, dest, !dry_run, &info, &error)) {
            std::fprintf(stderr, "cook %-26s FAILED: %s\n", name.c_str(), error.c_str());
            ++failed;
            continue;
        }
        for (int s = 0; s < amr::kBlobSections; ++s) {
            raw_total += info.raw[s];
            stored_total += info.stored[s];
        }
        file_total += info.file_bytes;
        exports += info.exports;
        prefixes += info.prefixes;
        wholes += info.wholes;
        std::printf("cook %-26s %7u exports  sections %5.2f/%5.2f/%5.2f MB raw  "
                    "%6.2f MB stored (%4.1f%%)  %4llu blocks  sha %s\n",
                    name.c_str(), info.exports, double(info.raw[0]) / 1048576.0,
                    double(info.raw[1]) / 1048576.0, double(info.raw[2]) / 1048576.0,
                    double(info.file_bytes) / 1048576.0,
                    info.raw[0] + info.raw[1] + info.raw[2]
                        ? 100.0 * double(info.file_bytes) /
                              double(info.raw[0] + info.raw[1] + info.raw[2])
                        : 0.0,
                    static_cast<unsigned long long>(info.blocks[0] + info.blocks[1] + info.blocks[2]),
                    info.sha256.c_str());
    }
    std::printf("cooked %zu package(s), %d failed: %u exports (%u field bodies, %u prefixes), "
                "%.2f MB raw -> %.2f MB stored (%4.1f%%), %s\n",
                names.size(), failed, exports, wholes, prefixes, double(raw_total) / 1048576.0,
                dry_run ? double(stored_total) / 1048576.0 : double(file_total) / 1048576.0,
                raw_total ? 100.0 * double(dry_run ? stored_total : file_total) / double(raw_total)
                          : 0.0,
                dry_run ? "dry run, nothing written" : "written");
    return failed ? 1 : 0;
}
