#include "packed_image.h"
// Prepare the exact scene texture byte layout used by Renderer::build_textures.
// Adjacent scenes can retain their common arena despite different export names.
#include "core/gxm_swizzle.h"
#include "core/cache_hash.h"
#include "core/texture.h"
#include "vita/scene_file.h"
#include "vita/texture_pack.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <unordered_map>

namespace {
namespace fs = std::filesystem;
using namespace amr;
using namespace amr::vita;

using packing::Image;
Image prepare(const fs::path& path) {
    return packing::prepare(path, packing::Layout::Vtp);
}

uint64_t catalog_generation(const fs::path& directory) {
    std::vector<std::string> files;
    for (const auto& entry : fs::directory_iterator(directory))
        if (entry.path().extension() == ".vtex") files.push_back(entry.path().filename().string());
    std::sort(files.begin(), files.end());
    CacheHash hash;
    for (const auto& name : files) {
        uint64_t size;
        Sha256Digest digest{};
        const auto stem = fs::path(name).stem().string();
        const bool addressed = stem.size() == 2 * digest.size() &&
                               stem.find_first_not_of("0123456789abcdef") == std::string::npos;
        if (!sha256_file((directory / name).string(), &size, &digest) ||
            (addressed && stem != sha256_hex(digest)))
            throw std::runtime_error("invalid catalog content " + name);
        hash.update(name.c_str(), name.size() + 1);
        hash.update(&size, sizeof size);
        hash.update(digest.data(), digest.size());
    }
    return hash.digest();
}

struct Cook {
    fs::path directory;
    std::vector<std::string> names;
    std::vector<Image> images;
    std::vector<uint8_t> payload[2];

    explicit Cook(const fs::path& path, const fs::path& catalog = {}, const fs::path& output = {})
        : directory(path.parent_path()) {
        if (!output.empty()) {
            const auto zone = directory.parent_path().filename();
            if (directory.filename() != "scene" || zone.empty() || zone == "." || zone == "..")
                throw std::runtime_error("expected <zone>/scene/<map>.vsc");
            directory = output / zone / "scene";
            fs::create_directories(directory);
        }
        SceneData scene;
        std::string why;
        if (!load_scene_file(path.string(), &scene, &why)) throw std::runtime_error(why);
        for (const auto& name : scene.textures) {
            if (std::find(names.begin(), names.end(), name) != names.end()) continue;
            if (fs::path(name).filename() != name || fs::path(name).extension() != ".vtex")
                throw std::runtime_error("unexpected texture name " + name);
            names.push_back(name);
            images.push_back(prepare((catalog.empty() ? directory : catalog) / name));
        }
    }

    void append(Image& image, unsigned part) {
        auto& dst = payload[part];
        image.texture.part = part;
        image.texture.offset = uint32_t(dst.size());
        dst.insert(dst.end(), image.bytes.begin(), image.bytes.end());
        image.bytes.clear();
    }

    void share(Cook& next) {
        std::unordered_multimap<uint64_t, size_t> candidates;
        for (size_t i = 0; i < next.images.size(); ++i) {
            const auto& d = next.images[i].bytes;
            candidates.emplace(TexturePack::key(d.data(), d.size()), i);
        }
        for (auto& image : images) {
            auto range = candidates.equal_range(TexturePack::key(image.bytes.data(), image.bytes.size()));
            for (auto it = range.first; it != range.second; ++it) {
                auto& other = next.images[it->second];
                if (image.same(other)) {
                    append(image, TexturePack::kShared);
                    next.append(other, TexturePack::kShared);
                    break;
                }
            }
        }
        if (payload[0] != next.payload[0]) throw std::runtime_error("inconsistent shared textures");
    }

    void save(const fs::path& catalog = {}, uint64_t generation = 0) {
        TexturePack pack;
        unsigned shared = 0;
        for (auto& image : images) {
            if (!image.bytes.empty()) append(image, TexturePack::kLocal);
            else ++shared;
            pack.entries.push_back(image.texture);
        }
        pack.names = TexturePack::names_key(names);
        const auto dest = directory / "textures.vtp";
        const std::string tmp = dest.string() + ".tmp";
        std::string why;
        TexturePack check;
        if (!pack.write(tmp, payload, why) || !check.open(tmp, why) || !check.matches(names))
            throw std::runtime_error("writing " + tmp + " failed " + why);
        for (unsigned part = 0; part < 2; ++part) {
            std::vector<uint8_t> bytes(payload[part].size());
            if (!check.upload(tmp, part, bytes.data(), bytes.size(), nullptr, 0, why) ||
                payload[part] != bytes)
                throw std::runtime_error("texture pack verification failed " + why);
        }
        // Check the actual on-disk map, including the second zone's
        // non-sequential shared offsets, against freshly prepared loose bytes.
        if (!catalog.empty()) {
            for (size_t i = 0; i < names.size(); ++i) {
                const auto loose = prepare(catalog / names[i]);
                const auto& t = check.entries[i];
                const auto& src = loose.texture;
                if (src.file_bytes != t.file_bytes || src.width != t.width || src.height != t.height ||
                    src.format != t.format || src.flags != t.flags || src.levels != t.levels ||
                    src.swizzled != t.swizzled || loose.bytes.size() != t.bytes ||
                    !std::equal(loose.bytes.begin(), loose.bytes.end(), payload[t.part].begin() + t.offset))
                    throw std::runtime_error("loose texture mismatch " + names[i]);
            }
        }
        fs::rename(tmp, dest);
        if (!catalog.empty() && !TexturePack::write_generation(dest.string() + ".gen", generation,
                                                               check.index_checksum))
            throw std::runtime_error("cannot bind " + dest.string());
        std::printf("%s textures=%zu shared=%u shared_bytes=%u local_bytes=%u packed=%u+%u verified\n",
                    dest.string().c_str(), names.size(), shared, check.spans[0].bytes, check.spans[1].bytes,
                    check.spans[0].stored, check.spans[1].stored);
    }
};
}  // namespace

int main(int argc, char** argv) try {
    fs::path catalog, output;
    int pos = 1;
    auto option = [](const std::string& arg) { return arg.rfind("--", 0) == 0; };
    auto directory = [&](const char* flag) {
        ++pos;
        if (pos >= argc || !argv[pos][0] || option(argv[pos]))
            throw std::runtime_error(std::string("missing directory for ") + flag);
        return fs::path(argv[pos++]);
    };
    if (pos < argc && std::string(argv[pos]) == "--shared") {
        catalog = directory("--shared");
        if (pos < argc && std::string(argv[pos]) == "--output")
            output = directory("--output");
    }
    for (int i = pos; i < argc; ++i)
        if (option(argv[i])) throw std::runtime_error(std::string("unexpected option ") + argv[i]);
    if (argc - pos < 1 || argc - pos > 2)
        throw std::runtime_error("usage: me_pack_textures [--shared textures [--output root]] first.vsc [next.vsc]");
    const uint64_t generation = catalog.empty() ? 0 : catalog_generation(catalog);
    Cook first(argv[pos], catalog, output);
    if (argc - pos == 2) {
        Cook second(argv[pos + 1], catalog, output);
        if (fs::equivalent(first.directory, second.directory))
            throw std::runtime_error("scene directories must be distinct");
        first.share(second);
        second.save(catalog, generation);
    }
    first.save(catalog, generation);
    if (!catalog.empty()) {
        const auto dir = output.empty() ? catalog : output / "textures";
        fs::create_directories(dir);
        if (generation != catalog_generation(catalog) ||
            !TexturePack::write_generation((dir / "textures.gen").string(), generation,
                                           TexturePack::key(&generation, sizeof generation)))
            throw std::runtime_error("changed catalog or failed generation write");
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_pack_textures: %s\n", e.what());
    return 1;
}
