#include "core/ui/picture_pack.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/gxm_swizzle.h"
#include "core/texture.h"

namespace amr::ui {
namespace {

struct Header {
    char magic[4] = {'M', 'E', 'U', 'P'};
    uint16_t version = 1, record = sizeof(Picture);
    uint32_t count = 0, names = 0, data = 0, size = 0;
};
static_assert(sizeof(Header) == 24, "the header of the file");

constexpr uint32_t up(uint32_t v) { return (v + 15u) & ~15u; }
bool fail(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

struct Unit { uint32_t side = 0, bytes = 0; };  // of the smallest piece of a format
Unit unit(uint8_t format) {
    switch (TextureFormat(format)) {
    case TextureFormat::DXT1: return {4, 8};
    case TextureFormat::DXT3:
    case TextureFormat::DXT5: return {4, 16};
    case TextureFormat::A8R8G8B8:
    case TextureFormat::B8G8R8A8: return {1, 4};
    case TextureFormat::G8: return {1, 1};
    default: return {};
    }
}

}  // namespace

uint32_t picture_level_bytes(uint8_t format, uint32_t width, uint32_t height) {
    const auto u = unit(format);
    if (!u.side || width > 4096 || height > 4096 || !gxm_pot_size(width) || !gxm_pot_size(height)) return 0;
    return ((width + u.side - 1) / u.side) * ((height + u.side - 1) / u.side) * u.bytes;
}

bool PicturePack::open(const std::string& path, std::string* error) {
    close();
    file_ = std::fopen(path.c_str(), "rb");
    if (!file_) return fail(error, "cannot open " + path);
    const auto bad = [&](const char* why) {
        close();
        return fail(error, path + ": " + why);
    };
    Header h;
    const Header good;
    std::fseek(file_, 0, SEEK_END);
    const long size = std::ftell(file_);
    std::rewind(file_);
    if (std::fread(&h, sizeof h, 1, file_) != 1 || std::memcmp(h.magic, good.magic, 4) || h.version != good.version ||
        h.record != good.record) return bad("not a pack of pictures of this version");
    if (size < 0 || h.size != uint32_t(size) || h.count > 65536 || h.names > h.size || !h.names ||
        uint64_t(sizeof h) + uint64_t(h.count) * sizeof(Picture) + h.names > h.data || h.data > h.size)
        return bad("cut short");
    pictures_.resize(h.count);
    names_.resize(h.names);
    if ((h.count && std::fread(pictures_.data(), sizeof(Picture), h.count, file_) != h.count) ||
        std::fread(names_.data(), 1, h.names, file_) != h.names || names_.back()) return bad("cut short");
    for (size_t i = 0; i < pictures_.size(); ++i) {
        const auto& p = pictures_[i];
        uint32_t bytes = 0;
        for (uint32_t l = 0; l < p.levels && l < 13; ++l) {
            const uint32_t level = picture_level_bytes(p.format, std::max(1u, uint32_t(p.width) >> l), std::max(1u, uint32_t(p.height) >> l));
            if (!level) return bad("a picture of an unknown shape");
            bytes += up(level);
        }
        if (!bytes || p.levels > 13 || bytes != p.bytes || p.offset < h.data || p.offset % 16 || p.offset > h.size ||
            p.bytes > h.size - p.offset || p.name >= h.names) return bad("a picture outside of the file");
        if (i && std::strcmp(name(i - 1), name(i)) >= 0) return bad("the names are not in order");
    }
    return true;
}

void PicturePack::close() {
    if (file_) std::fclose(file_);
    file_ = nullptr;
    std::vector<Picture>().swap(pictures_);
    std::vector<char>().swap(names_);
}

int PicturePack::find(const std::string& path) const {
    if (!own_.empty() && path.compare(0, own_.size(), own_))
        if (const int own = find(own_ + path); own >= 0) return own;
    const auto it = std::lower_bound(pictures_.begin(), pictures_.end(), path, [&](const Picture& p, const std::string& s) {
        return std::strcmp(names_.data() + p.name, s.c_str()) < 0;
    });
    return it != pictures_.end() && path == names_.data() + it->name ? int(it - pictures_.begin()) : -1;
}

bool PicturePack::read(size_t i, void* to) const {
    if (!file_ || i >= pictures_.size()) return false;
    const auto& p = pictures_[i];
    return std::fseek(file_, long(p.offset), SEEK_SET) == 0 && std::fread(to, 1, p.bytes, file_) == p.bytes;
}

bool picture_rows(const Picture& p, const uint8_t* data, std::vector<uint8_t>* rgba, std::string* error) {
    const auto u = unit(p.format);
    if (!u.side) return fail(error, "unknown format");
    const uint32_t w = (p.width + u.side - 1) / u.side, h = (p.height + u.side - 1) / u.side;
    TextureMip mip;
    mip.width = p.width, mip.height = p.height;
    mip.data.resize(size_t(w) * h * u.bytes);
    for (uint32_t i = 0; i < w * h; ++i) {
        uint32_t x = 0, y = 0;
        if (!gxm_swizzle_element(i, w, h, &x, &y)) return fail(error, "bad element");
        std::memcpy(mip.data.data() + (size_t(y) * w + x) * u.bytes, data + size_t(i) * u.bytes, u.bytes);
    }
    return decode_texture_mip(mip, TextureFormat(p.format), rgba, error);
}

bool make_picture(const TextureData& texture, bool mask, uint8_t clamp, PictureSource* out, std::string* error) {
    if (texture.mips.empty()) return fail(error, "no level");
    if (mask && texture.format != TextureFormat::G8) return fail(error, "a mask must have one channel");
    out->path = texture.path;
    out->data.clear();
    auto& p = out->picture;
    p = {};
    p.width = uint16_t(texture.mips.front().width), p.height = uint16_t(texture.mips.front().height);
    p.format = uint8_t(texture.format), p.clamp = clamp, p.linear = mask, p.levels = 0;
    const auto u = unit(p.format);
    for (const auto& mip : texture.mips) {
        const uint32_t w = std::max(1u, uint32_t(p.width) >> p.levels), h = std::max(1u, uint32_t(p.height) >> p.levels);
        const uint32_t bytes = picture_level_bytes(p.format, w, h);
        if (p.levels && (!mask || bytes < 16 || uint32_t(mip.width) != w || uint32_t(mip.height) != h)) break;
        if (!bytes) return fail(error, "a size or a format that the GPU cannot take");
        std::vector<uint8_t> rows = mip.data, ready;
        if (mask)
            for (auto& v : rows) {
                const float s = float(v) / 255.f;
                v = uint8_t(std::lround((s <= .04045f ? s / 12.92f : std::pow((s + .055f) / 1.055f, 2.4f)) * 255.f));
            }
        if (!gxm_swizzle_mip(rows.data(), rows.size(), (w + u.side - 1) / u.side, (h + u.side - 1) / u.side, u.bytes, &ready, error)) return false;
        out->data.insert(out->data.end(), ready.begin(), ready.end());
        out->data.resize(up(uint32_t(out->data.size())));
        ++p.levels;
    }
    p.bytes = uint32_t(out->data.size());
    return true;
}

bool write_picture_pack(const std::string& path, std::vector<PictureSource> pictures, std::string* error) {
    std::sort(pictures.begin(), pictures.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    std::string names;
    for (auto& p : pictures) p.picture.name = uint32_t(names.size()), names += p.path + '\0';
    if (names.empty()) names.push_back('\0');
    Header h;
    h.count = uint32_t(pictures.size()), h.names = uint32_t(names.size());
    h.data = h.size = up(uint32_t(sizeof h + pictures.size() * sizeof(Picture) + names.size()));
    for (auto& p : pictures) p.picture.offset = h.size, h.size += p.picture.bytes;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return fail(error, "cannot write " + path);
    bool ok = std::fwrite(&h, sizeof h, 1, f) == 1;
    for (const auto& p : pictures) ok = ok && std::fwrite(&p.picture, sizeof(Picture), 1, f) == 1;
    ok = ok && std::fwrite(names.data(), 1, names.size(), f) == names.size();
    for (long at = std::ftell(f); ok && at < long(h.data); ++at) ok = std::fputc(0, f) == 0;
    for (const auto& p : pictures) ok = ok && std::fwrite(p.data.data(), 1, p.data.size(), f) == p.data.size();
    ok = std::fclose(f) == 0 && ok;
    return ok || fail(error, "cannot write " + path);
}

}  // namespace amr::ui
