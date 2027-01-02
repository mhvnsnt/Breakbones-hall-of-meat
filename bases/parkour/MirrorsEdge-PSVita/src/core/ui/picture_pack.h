// The pictures of the menus in one file, made by the player's converter (tools/me_cook_menus.cpp) from the packages of
// the interface. Every level is already in the memory order of the GPU, so the console reads it straight into video memory.
// The packages themselves stay as they are for the scripts; this file only holds the texels, under the path of the texture.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace amr {
struct TextureData;
}
namespace amr::ui {

struct Picture {
    uint32_t name = 0;                        // in the block of names
    uint16_t width = 0, height = 0;           // powers of two
    uint8_t format = 0;                       // amr::TextureFormat: DXT1, DXT3, DXT5, A8R8G8B8, B8G8R8A8 or G8
    uint8_t clamp = 0;                        // 1 across, 2 down; otherwise the picture repeats
    uint8_t levels = 1;
    uint8_t linear = 0;                       // 1: a mask, already without its sRGB curve
    uint32_t offset = 0, bytes = 0;           // in the file, every level on 16 bytes
    uint32_t reserved[2] = {};
};
static_assert(sizeof(Picture) == 28, "the record of the file");

class PicturePack {
public:
    PicturePack() = default;
    ~PicturePack() { close(); }
    PicturePack(const PicturePack&) = delete;
    PicturePack& operator=(const PicturePack&) = delete;

    bool open(const std::string& path, std::string* error);
    void close();
    bool is_open() const { return file_ != nullptr; }
    size_t size() const { return pictures_.size(); }
    const Picture& operator[](size_t i) const { return pictures_[i]; }
    const char* name(size_t i) const { return names_.data() + pictures_[i].name; }
    // The letters of a language that has its own: their pictures are "<code>:<path>" and come before "<path>".
    void set_language(const std::string& code) { own_ = code.empty() ? code : code + ":"; }
    int find(const std::string& path) const;  // -1: not there
    bool read(size_t i, void* to) const;       // `bytes` of them

private:
    std::FILE* file_ = nullptr;
    std::vector<Picture> pictures_;  // by name
    std::vector<char> names_;
    std::string own_;
};

// The size of the level in the file, 0 for a picture that the pack cannot hold.
uint32_t picture_level_bytes(uint8_t format, uint32_t width, uint32_t height);
// Back to rows, for the tests of the host: level 0 as texture.h decodes it.
bool picture_rows(const Picture& picture, const uint8_t* data, std::vector<uint8_t>* rgba, std::string* error);

struct PictureSource {
    std::string path;
    Picture picture;
    std::vector<uint8_t> data;
};
// Puts the levels of a texture in the order of the GPU. `mask`: all its levels, one channel, without the sRGB curve;
// otherwise the first level as the package has it.
bool make_picture(const TextureData& texture, bool mask, uint8_t clamp, PictureSource* out, std::string* error);
bool write_picture_pack(const std::string& path, std::vector<PictureSource> pictures, std::string* error);

}  // namespace amr::ui
