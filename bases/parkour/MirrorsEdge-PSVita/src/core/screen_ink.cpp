#include "core/screen_ink.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "core/gxm_swizzle.h"
#include "core/texture.h"
#include "core/ui/picture_pack.h"

namespace amr {
namespace {

// The part of a page that the letters read, in tiles of 4x4 texels: a whole page unpacked is 4 MB.
class Page {
public:
    bool read(const ui::PicturePack& pack, const std::string& path, const std::vector<const LoadingWords::Letter*>& letters, std::string* why) {
        const int i = pack.find(path);
        if (i < 0) return fail(why, path + ": not in the pack");
        const auto& p = pack[size_t(i)];
        w_ = p.width, h_ = p.height;
        const auto format = TextureFormat(p.format);
        const bool blocks = format == TextureFormat::DXT1 || format == TextureFormat::DXT3 || format == TextureFormat::DXT5;
        const uint32_t side = blocks ? 4 : 1, bytes = format == TextureFormat::DXT1 ? 8 : blocks ? 16 : format == TextureFormat::G8 ? 1 : 4;
        tiles_.assign(size_t((w_ + 3) / 4) * size_t((h_ + 3) / 4), -1);
        int32_t count = 0;
        for (const auto* c : letters) {
            const int x0 = across(int(std::floor(c->u0 * float(w_))) - 1), x1 = across(int(std::ceil(c->u1 * float(w_))) + 1);
            const int y0 = down(int(std::floor(c->v0 * float(h_))) - 1), y1 = down(int(std::ceil(c->v1 * float(h_))) + 1);
            for (int y = y0 / 4; y <= y1 / 4; ++y)
                for (int x = x0 / 4; x <= x1 / 4; ++x)
                    if (auto& tile = tiles_[size_t(y) * size_t((w_ + 3) / 4) + size_t(x)]; tile < 0) tile = count++;
        }
        TextureMip strip;
        strip.width = 4, strip.height = count * 4;
        {
            std::vector<uint8_t> file(p.bytes);
            if (!pack.read(size_t(i), file.data())) return fail(why, path + ": cannot be read");
            const uint32_t w = std::max(1u, uint32_t(w_) / side), h = std::max(1u, uint32_t(h_) / side), in_tile = 4 / side;
            if (size_t(w) * h * bytes > file.size()) return fail(why, path + ": cut short");
            strip.data.assign(size_t(count) * in_tile * in_tile * bytes, 0);
            for (uint32_t e = 0; e < w * h; ++e) {
                uint32_t x = 0, y = 0;
                if (!gxm_swizzle_element(e, w, h, &x, &y)) return fail(why, path + ": bad element");
                const int32_t tile = tiles_[size_t(y / in_tile) * size_t((w_ + 3) / 4) + x / in_tile];
                if (tile < 0) continue;
                const size_t to = size_t(tile) * in_tile * in_tile + size_t(y % in_tile) * in_tile + x % in_tile;
                std::memcpy(strip.data.data() + to * bytes, file.data() + size_t(e) * bytes, bytes);
            }
        }
        return count && decode_texture_mip(strip, format, &rgba_, why);
    }

    // Bilinear, the edge repeated: the letters go up to the edge of their page.
    void sample(float u, float v, float* out) const {
        const float x = u * float(w_) - .5f, y = v * float(h_) - .5f;
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const float fx = x - float(x0), fy = y - float(y0);
        std::fill(out, out + 4, 0.f);
        for (int j = 0; j < 2; ++j)
            for (int i = 0; i < 2; ++i) {
                const int tx = across(x0 + i), ty = down(y0 + j);
                const int32_t tile = tiles_[size_t(ty / 4) * size_t((w_ + 3) / 4) + size_t(tx / 4)];
                if (tile < 0) continue;
                const uint8_t* t = &rgba_[(size_t(tile) * 16 + size_t(ty % 4) * 4 + size_t(tx % 4)) * 4];
                const float part = (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy) / 255.f;
                for (int c = 0; c < 4; ++c) out[c] += part * float(t[c]);
            }
    }

private:
    static bool fail(std::string* why, const std::string& what) {
        if (why) *why = what;
        return false;
    }
    int across(int x) const { return std::clamp(x, 0, w_ - 1); }
    int down(int y) const { return std::clamp(y, 0, h_ - 1); }
    int w_ = 0, h_ = 0;
    std::vector<int32_t> tiles_;
    std::vector<uint8_t> rgba_;
};

}  // namespace

bool ScreenInk::make(const LoadingWords& words, const ui::PicturePack& pack, int width, int height, std::string* why) {
    blocks_.clear(), texels_.clear();
    across_ = width / 4;
    std::vector<Page> pages(words.pages.size());
    for (size_t p = 0; p < pages.size(); ++p) {
        std::vector<const LoadingWords::Letter*> on;
        for (const auto& c : words.letters)
            if (c.page == p) on.push_back(&c);
        if (!on.empty() && !pages[p].read(pack, words.pages[p], on, why)) return false;
    }
    std::unordered_map<uint32_t, size_t> where;
    std::vector<float> mixed;  // r g b with its opacity, and what is left of the ground
    for (const auto& c : words.letters) {
        if (!(c.w > 0) || !(c.h > 0) || c.page >= pages.size()) continue;
        float ink[3];  // 0x01047e30: it goes out with the gamma of the display and is mixed as it is then
        for (int k = 0; k < 3; ++k) ink[k] = std::pow(std::clamp(c.color[k], 0.f, 1.f), 1.f / 2.2f) * 255.f;
        // A pixel belongs to a letter when its middle is inside.
        const int x0 = std::max(0, int(std::ceil(c.x - .5f))), x1 = std::min(width, int(std::ceil(c.x + c.w - .5f)));
        const int y0 = std::max(0, int(std::ceil(c.y - .5f))), y1 = std::min(height, int(std::ceil(c.y + c.h - .5f)));
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                float t[4];
                pages[c.page].sample(c.u0 + (c.u1 - c.u0) * (float(x) + .5f - c.x) / c.w, c.v0 + (c.v1 - c.v0) * (float(y) + .5f - c.y) / c.h, t);
                const float a = std::clamp(t[3] * c.color[3], 0.f, 1.f);
                if (!(a > 0)) continue;
                const uint32_t block = uint32_t(y / 4 * across_ + x / 4);
                const auto [it, fresh] = where.try_emplace(block, blocks_.size());
                if (fresh) {
                    blocks_.push_back(block);
                    for (int i = 0; i < 16; ++i) mixed.insert(mixed.end(), {0.f, 0.f, 0.f, 1.f});
                }
                float* to = &mixed[(it->second * 16 + size_t(y % 4 * 4 + x % 4)) * 4];
                for (int k = 0; k < 3; ++k) to[k] = to[k] * (1.f - a) + ink[k] * t[k] * a;
                to[3] *= 1.f - a;
            }
    }
    std::vector<uint32_t> order(blocks_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = uint32_t(i);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return blocks_[a] < blocks_[b]; });
    std::sort(blocks_.begin(), blocks_.end());
    blocks_.shrink_to_fit();
    texels_.reserve(order.size() * 64);
    for (const uint32_t from : order)
        for (int i = 0; i < 64; ++i) texels_.push_back(uint8_t(std::lround(mixed[size_t(from) * 64 + size_t(i)] * (i % 4 == 3 ? 255.f : 1.f))));
    return !blocks_.empty();
}

void ScreenInk::mix(size_t block, uint32_t* pixels, size_t* at) const {
    while (*at < blocks_.size() && blocks_[*at] < block) ++*at;
    if (*at == blocks_.size() || blocks_[*at] != block) return;
    const uint8_t* ink = &texels_[*at * 64];
    for (int i = 0; i < 16; ++i, ink += 4) {
        const uint32_t below = pixels[i], left = ink[3];
        const auto one = [&](int shift, uint32_t own) { return std::min(255u, own + ((below >> shift & 255) * left + 127) / 255) << shift; };
        pixels[i] = one(0, ink[0]) | one(8, ink[1]) | one(16, ink[2]) | 0xff000000u;
    }
}

void ScreenInk::draw(uint32_t* pixels, size_t stride) const {
    for (size_t at = 0; at < blocks_.size(); ++at) {
        uint32_t* corner = pixels + size_t(blocks_[at]) / size_t(across_) * 4 * stride + size_t(blocks_[at]) % size_t(across_) * 4;
        uint32_t own[16];
        for (int y = 0; y < 4; ++y) std::memcpy(own + y * 4, corner + size_t(y) * stride, 16);
        size_t here = at;
        mix(blocks_[at], own, &here);
        for (int y = 0; y < 4; ++y) std::memcpy(corner + size_t(y) * stride, own + y * 4, 16);
    }
}

}  // namespace amr
