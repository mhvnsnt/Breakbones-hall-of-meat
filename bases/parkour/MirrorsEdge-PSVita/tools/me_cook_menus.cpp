// The pictures of the menus, from the player's own packages to the file that the console reads.
//   me_cook_menus <folder of the expanded packages> <folder of the PC game> <out.meup> [CODE]...
// CODE: a language with letters of its own, POL RUS CZE HUN. Its UI_Fonts_Final_<CODE>.upk is in the first folder; the PC
// loads that file in the place of UI_Fonts_Final, and the pack holds its pictures under "<CODE>:<path>".
// The masks of the materials keep all their sizes and lose their sRGB curve; every other picture keeps its own format
// and its first size that is not larger than 1024. What a texture is drawn with is in src/vita/me_ui_gxm.h.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <set>

#include "core/particle_source.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/texture.h"
#include "core/ui/picture_pack.h"
#include "host/bc1_encode.h"

using namespace amr;

// Pictures much larger than the place where a scene shows them, with that place at 960x544. All others are drawn with 1.1 to
// 1.6 texels for a pixel: half of that would be seen.
struct Shown {
    const char* folder;
    int width, height;
};
constexpr Shown kShown[] = {{"TdUIResources_FrontEnd.Images.", 960, 542}, {"TdUIResources_FrontEnd.VideoImages.", 314, 158}};

// Halves a side as long as it keeps about one texel for each pixel, and encodes the first level again.
bool shrink(TextureData& texture, int width, int height, std::string* error) {
    auto& mip = texture.mips.front();
    int across = 1, down = 1;
    while (mip.width / (across * 2) >= width * 15 / 16) across *= 2;
    while (mip.height / (down * 2) >= height * 15 / 16) down *= 2;
    if (across * down == 1) return true;
    if (texture.format != TextureFormat::DXT1) return *error = "only DXT1 is encoded here", false;
    std::vector<uint8_t> from;
    if (!decode_texture_mip(mip, texture.format, &from, error)) return false;
    const int w = mip.width / across, h = mip.height / down;
    TextureMip out = mip;
    out.width = w, out.height = h;
    out.data.assign(size_t(w / 4) * size_t(h / 4) * 8, 0);
    for (int by = 0; by < h / 4; ++by)
        for (int bx = 0; bx < w / 4; ++bx) {
            uint8_t block[16][3];
            for (int i = 0; i < 16; ++i)
                for (int c = 0; c < 3; ++c) {
                    int sum = 0;
                    for (int y = 0; y < down; ++y)
                        for (int x = 0; x < across; ++x)
                            sum += from[(size_t((by * 4 + i / 4) * down + y) * size_t(mip.width) + size_t((bx * 4 + i % 4) * across + x)) * 4 + size_t(c)];
                    block[i][c] = uint8_t((sum + across * down / 2) / (across * down));
                }
            encode_bc1_block(block, out.data.data() + (size_t(by) * size_t(w / 4) + size_t(bx)) * 8);
        }
    texture.mips.assign(1, std::move(out));
    return true;
}

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <expanded packages> <PC game> <out.meup> [CODE]...\n", argv[0]);
        return 2;
    }
    namespace fs = std::filesystem;
    static const char* const code[] = {"Core", "Engine", "GameFramework", "IpDrv", "Ts", "Tp", "Fp", "TdGame"};
    // What the game draws its interface with. The packages of tests and of the editor are not in the list.
    static const char* const menus[] = {"EngineFonts", "DefaultUISkin", "UI_Fonts_Final", "UI_Fonts_PS3", "UI_Skins", "UI_Menus", "TdUIResources", "TdUI",
        "TdUI_FrontEnd", "TdUI_InGame", "TdUI_InGame_Tutorial", "TdUI_Options", "TdUI_FrontEnd_TimeTrial", "TdUI_FrontEnd_LevelRace",
        "TdUI_InGame_LevelRace", "TdUI_InGame_TimeTrial", "TdUIResources_CheckpointImages", "TdUIResources_FrontEnd", "TdUIResources_InGame",
        "TdUIResources_InGame_Hints", "TdUIResources_InGame_TimeTrial", "TdUIResources_ObjectiveImages", "TdUIResources_ChallengeImages",
        "TdUIResources_PS3", "TdMenuContent", "EngineResources"};
    Linker linker;
    std::string error;
    const auto load = [&](const char* name, bool needed) {
        const std::string file = std::string(argv[1]) + "/" + name + ".upk";
        if (!needed && !fs::exists(file)) return std::fprintf(stderr, "not there\t%s\n", name), true;
        auto package = Package::load_file(file, &error);
        if (!package) return std::fprintf(stderr, "%s: %s\n", name, error.c_str()), false;
        linker.add_package(std::move(package));
        return true;
    };
    for (const char* name : code)
        if (!load(name, true)) return 1;
    for (const char* name : menus)
        if (!load(name, false)) return 1;
    linker.link();
    InstanceStats instances;
    if (!instantiate_all(linker, &instances) || instances.failures) return std::fprintf(stderr, "the objects cannot be read\n"), 1;

    TextureCacheSet caches(std::string(argv[2]) + "/TdGame/CookedPC", TexturePlatform::GogPC);
    std::error_code ignored;
    for (const auto& entry : fs::recursive_directory_iterator(std::string(argv[2]) + "/TdGame/CookedPC/UI", ignored))
        if (entry.path().extension() == ".upk") caches.add_pc_owner(entry.path().stem().string(), entry.path().string());

    const std::string base = std::string(argv[2]) + "/TdGame/CookedPC/EngineResources.upk";
    if (fs::exists(base)) caches.add_pc_owner("EngineResources", base);

    const std::set<std::string> wanted(std::begin(menus), std::end(menus));
    const auto package_of = [](const Object* o) {
        const auto path = o->path();
        return path.substr(0, path.find('.'));
    };
    std::set<const Object*> masks;
    for (const auto* o : linker.objects()) {
        if (!o || !o->cls || names().str(o->cls->name) != "Material" || !wanted.count(package_of(o))) continue;
        const auto nodes = apt::property(o, "Expressions");
        for (int32_t i = 0; nodes.data && i < nodes.array().num; ++i)
            if (const auto* node = nodes.element(i).object())
                if (const auto texture = apt::property(node, "Texture"); texture.data && texture.object()) masks.insert(texture.object());
    }
    constexpr int kLargest = 1024;  // the screen is 960 wide
    std::set<std::string> known;
    std::vector<ui::PictureSource> pictures;
    uint64_t bytes = 0;
    int left = 0;
    const auto collect = [&](Linker& from, TextureCacheSet& files, const std::string& prefix) {
        for (auto* o : from.objects()) {
            if (!o || !is_texture_object(o) || !(prefix.empty() ? wanted.count(package_of(o)) : package_of(o) == "UI_Fonts_Final") || names().str(o->name).rfind("Default__", 0) == 0) continue;
            TextureData texture;
            ui::PictureSource picture;
            error.clear();
            const auto at = [&](const char* name) { return apt::property(o, name).as<uint8_t>(PropKind::Byte) == 1; };
            const bool read = load_texture(o, files, 0, &texture, &error);
            texture.path = o->path();
            if (texture.path.rfind("EngineResources.", 0) == 0 && texture.path != "EngineResources.DefaultTexture") continue;  // an image without a picture
            texture.path = prefix + texture.path;
            if (!known.insert(texture.path).second) continue;  // the same object, packed again beside what uses it
            while (texture.mips.size() > 1 && std::max(texture.mips.front().width, texture.mips.front().height) > kLargest)
                texture.mips.erase(texture.mips.begin());
            for (const auto& one : kShown)
                if (read && texture.path.rfind(one.folder, 0) == 0 && !shrink(texture, one.width, one.height, &error))
                    return std::fprintf(stderr, "%s: %s\n", texture.path.c_str(), error.c_str()), false;
            const bool mask = masks.count(o) && texture.format == TextureFormat::G8;
            if (!read || !ui::make_picture(texture, mask, uint8_t(at("AddressX") | at("AddressY") << 1), &picture, &error)) {
                std::fprintf(stderr, "left out\t%s\t%s\n", o->path().c_str(), error.c_str());
                ++left;
                continue;
            }
            const auto& p = picture.picture;
            std::printf("%s\t%d\t%d\t%s\t%d\t%u\t%d\n", picture.path.c_str(), p.width, p.height, texture_format_name(texture.format), p.levels, p.bytes, p.linear);
            bytes += p.bytes;
            pictures.push_back(std::move(picture));
        }
        return true;
    };
    if (!collect(linker, caches, {})) return 1;
    for (int i = 4; i < argc; ++i) {
        const std::string language = argv[i], file = std::string(argv[1]) + "/UI_Fonts_Final_" + language + ".upk";
        std::vector<uint8_t> data;
        if (auto* in = std::fopen(file.c_str(), "rb")) {
            data.resize(size_t(fs::file_size(file)));
            data.resize(std::fread(data.data(), 1, data.size(), in));
            std::fclose(in);
        }
        Linker letters;
        for (const char* name : {"Core", "Engine"}) {
            auto package = Package::load_file(std::string(argv[1]) + "/" + name + ".upk", &error);
            if (!package) return std::fprintf(stderr, "%s: %s\n", name, error.c_str()), 1;
            letters.add_package(std::move(package));
        }
        auto package = Package::load("UI_Fonts_Final", std::move(data), &error);
        if (!package) return std::fprintf(stderr, "%s: %s\n", file.c_str(), error.c_str()), 1;
        letters.add_package(std::move(package));
        letters.link();
        InstanceStats made;
        if (!instantiate_all(letters, &made) || made.failures) return std::fprintf(stderr, "%s cannot be read\n", file.c_str()), 1;
        TextureCacheSet files(std::string(argv[2]) + "/TdGame/CookedPC", TexturePlatform::GogPC);
        files.add_pc_owner("UI_Fonts_Final", std::string(argv[2]) + "/TdGame/CookedPC/UI/UI_Fonts_Final_" + language + ".upk");
        const size_t before = pictures.size();
        if (!collect(letters, files, language + ":")) return 1;
        if (pictures.size() == before) return std::fprintf(stderr, "%s has no letters\n", file.c_str()), 1;
    }
    const size_t count = pictures.size();
    ui::PicturePack check;
    if (!count || !ui::write_picture_pack(argv[3], std::move(pictures), &error) || !check.open(argv[3], &error))
        return std::fprintf(stderr, "%s\n", count ? error.c_str() : "no picture"), 1;
    std::fprintf(stderr, "%zu pictures, %llu bytes, %d left out\n", count, static_cast<unsigned long long>(bytes), left);
    return 0;
}
