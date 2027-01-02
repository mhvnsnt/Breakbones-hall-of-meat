// Host tool: converts the first level's baked textures into the Vita container.
// Reads the same packages the runtime reads, instantiates their properties,
// then reads each Texture2D's cooked native tail (mip table, TFC bulk data,
// platform-specific compression and tiling) and writes one .vtex per texture plus PNG previews.
//
//   amr_textures [options]
//     --ps3            CookedPS3 DXT1/DXT5, G8 and A8R8G8B8 (default CookedXenon)
//     --packages DIR   package folder          (../amr-data/packages)
//     --tfc DIR        texture cache folder    (../mac-run/game/AliceGame/CookedXenon)
//     --out DIR        container output        (../amr-data/vita-textures)
//     --previews DIR   PNG output              (../amr-data/texture-previews)
//     --cap N          largest kept dimension, 0 keeps every stored mip (512)
//     --level PKG      level package to convert (repeatable; default L1 pair)
//     --texture PATH   exact cooked texture object path (repeatable)
//     --sample N       previews to write, 0 disables (20)
//     --list           inventory only, write nothing
//     --quiet          one summary line per texture is already the default;
//                      this suppresses the per-texture lines
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/texture.h"

using namespace amr;

namespace {

struct Options {
    std::string packages = "../amr-data/packages";
    std::string tfc = "../mac-run/game/AliceGame/CookedXenon";
    std::string out = "../amr-data/vita-textures";
    std::string previews = "../amr-data/texture-previews";
    std::vector<std::string> levels;  // empty -> the Chapter1_L1 pair
    std::set<std::string> texture_paths;
    int cap = 512;
    int sample = 20;
    bool list_only = false;
    bool ps3 = false;
    bool quiet = false;
};

const char* kPackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI",
                           "Kynapse", "AliceGame"};

const char* kPreviewNames[] = {
    "DirectionalMaxComponent0_2", "DirectionalMaxComponent0_25",
    "DirectionalMaxComponent0_100", "NormalizedAverageColor0_25",
    "AsylumTableA_Normal_DM", "AsylumTableB_Normal_NM", "Books_DM",
    "NewsPaper_Single_DM", "WallpaperA_DM", "WallpaperD_DM",
    "IntWindow_DM", "Kids_Drawings_DM", "OrphanBunkA_DMA", "ClothesLine_DM",
    "IntLamps_DMA", "IntLampFireMask", "Alice_Caterpillar_Eye_NM",
    "AntVillageBits_Bucket_SM", "CubemapFace0", "WoodFloor_DM"};

uint32_t crc32(const uint8_t* data, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return crc ^ 0xFFFFFFFFu;
}

uint32_t adler32(const uint8_t* data, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

void put_be32(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x >> 24));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}

void png_chunk(std::vector<uint8_t>* out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, uint32_t(data.size()));
    const size_t start = out->size();
    out->insert(out->end(), type, type + 4);
    out->insert(out->end(), data.begin(), data.end());
    const uint32_t crc = crc32(out->data() + start, out->size() - start);
    put_be32(out, crc);
}

bool write_png(const std::string& path, const std::vector<uint8_t>& rgba, int width,
               int height, std::string* error) {
    if (width <= 0 || height <= 0 || rgba.size() < size_t(width) * size_t(height) * 4) {
        if (error) *error = "bad RGBA image";
        return false;
    }
    std::vector<uint8_t> raw;
    raw.reserve(size_t(height) * (1 + size_t(width) * 4));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);  // filter: none
        const uint8_t* row = rgba.data() + size_t(y) * size_t(width) * 4;
        raw.insert(raw.end(), row, row + size_t(width) * 4);
    }
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool final = pos + n == raw.size();
        zlib.push_back(final ? 1 : 0);
        zlib.push_back(uint8_t(n & 0xFF));
        zlib.push_back(uint8_t(n >> 8));
        zlib.push_back(uint8_t((~n) & 0xFF));
        zlib.push_back(uint8_t((~n) >> 8));
        zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + n);
        pos += n;
    }
    put_be32(&zlib, adler32(raw.data(), raw.size()));

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> ihdr;
    put_be32(&ihdr, uint32_t(width));
    put_be32(&ihdr, uint32_t(height));
    ihdr.push_back(8);
    ihdr.push_back(6);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(0);
    png_chunk(&png, "IHDR", ihdr);
    png_chunk(&png, "IDAT", zlib);
    png_chunk(&png, "IEND", {});

    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const size_t wrote = std::fwrite(png.data(), 1, png.size(), f);
    std::fclose(f);
    if (wrote != png.size()) {
        if (error) *error = "short write to " + path;
        return false;
    }
    return true;
}

struct Totals {
    int textures = 0;
    int mips = 0;
    uint64_t bytes = 0;
    int failures = 0;
};

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--ps3") opt.ps3 = true;
        else if (a == "--level") opt.levels.push_back(next());
        else if (a == "--texture") {
            const std::string path = next();
            if (path.empty()) {
                std::fprintf(stderr, "--texture requires an exact object path\n");
                return 2;
            }
            opt.texture_paths.insert(path);
        }
        else if (a == "--tfc") opt.tfc = next();
        else if (a == "--out") opt.out = next();
        else if (a == "--previews") opt.previews = next();
        else if (a == "--cap") opt.cap = std::stoi(next());
        else if (a == "--sample") opt.sample = std::stoi(next());
        else if (a == "--list") opt.list_only = true;
        else if (a == "--quiet") opt.quiet = true;
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }

    if (opt.ps3 && !ps3_texture_support()) {
        std::fprintf(stderr, "--ps3 requires a host build with zlib >= 1.2.9\n");
        return 2;
    }

    Linker lk;
    for (const char* name : kPackages) {
        std::string err;
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    if (opt.levels.empty() && opt.texture_paths.empty())
        opt.levels = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    std::set<std::string> level_set(opt.levels.begin(), opt.levels.end());
    for (const std::string& name : opt.levels) {
        std::string err;
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name.c_str(), err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);

    std::vector<Object*> textures;
    std::set<std::string> matched_paths;
    for (Object* o : lk.objects()) {
        if (!o || !o->package || !is_texture_object(o)) continue;
        if (opt.texture_paths.empty()) {
            if (!level_set.count(o->package->name())) continue;
        } else {
            const std::string path = o->path();
            if (!opt.texture_paths.count(path)) continue;
            if (!matched_paths.insert(path).second) {
                std::fprintf(stderr, "ambiguous cooked texture path %s\n", path.c_str());
                return 2;
            }
        }
        textures.push_back(o);
    }
    for (const auto& path : opt.texture_paths) {
        if (!matched_paths.count(path)) {
            std::fprintf(stderr, "cooked texture not found: %s\n", path.c_str());
            return 2;
        }
    }
    std::sort(textures.begin(), textures.end(), [](Object* a, Object* b) {
        return a->path() < b->path();
    });
    std::printf("packages %zu, objects %zu, textures %zu\n", lk.packages().size(),
                lk.objects().size(), textures.size());

    TextureCacheSet caches(opt.tfc, opt.ps3 ? TexturePlatform::PS3 : TexturePlatform::Xenon);
    std::vector<TextureData> converted;
    converted.reserve(textures.size());
    Totals totals;
    std::FILE* index = nullptr;
    if (!opt.list_only) {
        std::string cmd = "mkdir -p '" + opt.out + "'";
        if (std::system(cmd.c_str()) != 0) {
            std::fprintf(stderr, "cannot create %s\n", opt.out.c_str());
            return 1;
        }
        const std::string index_path = opt.out + "/index.txt";
        index = std::fopen(index_path.c_str(), "wb");
        if (!index) {
            std::fprintf(stderr, "cannot write %s\n", index_path.c_str());
            return 1;
        }
        std::fprintf(index, "# name format original base first_mip mips bytes file\n");
    }

    for (Object* o : textures) {
        TextureData tex;
        std::string err;
        if (!load_texture(o, caches, opt.cap, &tex, &err)) {
            ++totals.failures;
            std::printf("FAIL %s: %s\n", o->path().c_str(), err.c_str());
            continue;
        }
        ++totals.textures;
        totals.mips += int(tex.mips.size());
        uint64_t bytes = 0;
        for (const TextureMip& m : tex.mips) bytes += m.data.size();
        totals.bytes += bytes;
        if (!opt.quiet) {
            std::printf("%-36s %-9s %4dx%-4d base %4dx%-4d mips %d %8llu B %s\n",
                        tex.name.c_str(), texture_format_name(tex.format), tex.width,
                        tex.height, tex.mips[0].width, tex.mips[0].height,
                        int(tex.mips.size()), (unsigned long long)bytes,
                        tex.tfc_name.empty() ? "inline" : tex.tfc_name.c_str());
        }
        if (index) {
            const std::string file = tex.name + ".vtex";
            std::fprintf(index, "%s %s %d %d %d %d %d %d %llu %s\n", tex.name.c_str(),
                         texture_format_name(tex.format), tex.width, tex.height,
                         tex.mips[0].width, tex.mips[0].height, tex.first_mip,
                         int(tex.mips.size()), (unsigned long long)bytes, file.c_str());
            std::string werr;
            if (!write_vita_texture(tex, opt.out + "/" + file, &werr)) {
                ++totals.failures;
                std::printf("FAIL write %s: %s\n", file.c_str(), werr.c_str());
            }
        }
        converted.push_back(std::move(tex));
    }
    if (index) {
        std::fprintf(index, "# %d textures, %d mips, %llu bytes, cap %d, %d failures\n",
                     totals.textures, totals.mips, (unsigned long long)totals.bytes, opt.cap,
                     totals.failures);
        std::fclose(index);
    }

    const char* formats[] = {"PF_DXT1", "PF_DXT3", "PF_DXT5", "PF_A8R8G8B8",
                             "PF_B8G8R8A8", "PF_G8", "PF_Unknown"};
    std::printf("\nformat counts:");
    for (const char* f : formats) {
        int n = 0;
        for (const TextureData& t : converted)
            if (std::strcmp(texture_format_name(t.format), f) == 0) ++n;
        if (n) std::printf(" %s %d", f, n);
    }
    std::printf("\ntotal textures %d, mips %d, decoded bytes %llu, failures %d\n",
                totals.textures, totals.mips, (unsigned long long)totals.bytes,
                totals.failures);

    if (!opt.list_only && opt.sample > 0) {
        std::string cmd = "mkdir -p '" + opt.previews + "'";
        if (std::system(cmd.c_str()) != 0) {
            std::fprintf(stderr, "cannot create %s\n", opt.previews.c_str());
            return 1;
        }
        std::vector<std::string> writes;
        for (const char* name : kPreviewNames) {
            for (const TextureData& t : converted)
                if (t.name == name) writes.push_back(name);
        }
        // Fill up to the requested count from the remaining textures so a
        // missing curated name does not shorten the preview set.
        for (const TextureData& t : converted) {
            if (int(writes.size()) >= opt.sample) break;
            if (std::find(writes.begin(), writes.end(), t.name) == writes.end())
                writes.push_back(t.name);
        }
        if (int(writes.size()) > opt.sample) writes.resize(size_t(opt.sample));
        int made = 0;
        for (const std::string& name : writes) {
            const TextureData* t = nullptr;
            for (const TextureData& x : converted)
                if (x.name == name) t = &x;
            if (!t || t->mips.empty()) continue;
            std::vector<uint8_t> rgba;
            std::string err;
            if (!decode_texture_mip(t->mips[0], t->format, &rgba, &err)) {
                std::printf("preview FAIL %s: %s\n", name.c_str(), err.c_str());
                continue;
            }
            if (!write_png(opt.previews + "/" + name + ".png", rgba, t->mips[0].width,
                           t->mips[0].height, &err)) {
                std::printf("preview FAIL %s: %s\n", name.c_str(), err.c_str());
                continue;
            }
            ++made;
        }
        std::printf("previews %d in %s\n", made, opt.previews.c_str());
    }
    return totals.failures ? 3 : 0;
}
