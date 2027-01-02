// Optional host check of the shipped BC3 river against both source chains.
// See docs/W1_SCENERY.md for the build command.
#include "core/texture.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char** argv) {
    using namespace amr;
    if (argc != 2) {
        std::fprintf(stderr, "usage: check_w1_river path/to/w1-cook\n");
        return 2;
    }
    const std::string root = argv[1];
    TextureData diffuse, noise, river;
    std::string error;
    if (!read_vita_texture(root + "/source/QMeatGround_DM.vtex", &diffuse, &error) ||
        !read_vita_texture(root + "/source/Noise_Clouds_C.vtex", &noise, &error) ||
        !read_vita_texture(root + "/scene/vita-textures/W1_BloodAndWater.vtex", &river, &error)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    const size_t levels = river.mips.size();
    if (diffuse.format != TextureFormat::DXT1 || noise.format != TextureFormat::G8 ||
        river.format != TextureFormat::DXT5 || !river.srgb || (levels != 5 && levels != 10) ||
        levels != diffuse.mips.size() || levels != noise.mips.size() + 1) {
        std::fprintf(stderr, "unexpected W1 texture formats or mip counts\n");
        return 1;
    }
    int low = 255, high = 0, max_error = 0;
    double pixels = 0, color_error = 0, alpha_error = 0;
    for (size_t level = 0; level < levels; ++level) {
        const auto& d = diffuse.mips[level];
        const auto& g = noise.mips[level ? level - 1 : 0];
        const auto& r = river.mips[level];
        const int size = 512 >> level;
        const int scale = level == 0 ? 2 : 1;
        if (d.width != size || d.height != size || r.width != size || r.height != size ||
            g.width * scale != size || g.height * scale != size || g.data.size() != size_t(g.width) * g.height) {
            std::fprintf(stderr, "invalid river mip grid at level %zu\n", level);
            return 1;
        }
        std::vector<uint8_t> rgb, rgba;
        if (!decode_texture_mip(d, diffuse.format, &rgb, &error) ||
            !decode_texture_mip(r, river.format, &rgba, &error)) {
            std::fprintf(stderr, "level %zu: %s\n", level, error.c_str());
            return 1;
        }
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const int i = 4 * (y * size + x);
                const int alpha = rgba[i + 3];
                const int transmission = g.data[(y / scale) * g.width + x / scale];
                const int delta = std::abs(alpha + transmission - 255);
                max_error = std::max(max_error, delta);
                low = std::min(low, alpha);
                high = std::max(high, alpha);
                alpha_error += delta;
                for (int c = 0; c < 3; ++c) color_error += std::abs(rgb[i + c] - rgba[i + c]);
                ++pixels;
            }
        }
    }
    color_error /= 3 * pixels;
    alpha_error /= pixels;
    std::printf("%zu levels, %.0f pixels, alpha %d..%d, alpha MAE %.5f (max %d), RGB MAE %.5f\n",
                levels, pixels, low, high, alpha_error, max_error, color_error);
    // Allow block quantization and refitting the few three-color BC1 blocks.
    const bool ok = low > 0 && low < high && high < 255 && max_error <= 8 &&
                    alpha_error < 1 && color_error < 0.1;
    return ok ? 0 : 1;
}
