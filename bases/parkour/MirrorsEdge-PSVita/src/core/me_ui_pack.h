// Deterministic cooked Mirror's Edge UI asset index.
//
// The .pak only carries metadata: glyph rectangles, font metrics, sprite
// rectangles and the names of the companion VTX1 textures. It is portable
// C++17 and is used by both the host tests/previews and the Vita HUD.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace amr {

constexpr uint32_t kMeUiPackVersion = 1;

enum class MeUiFontRole : uint16_t {
    Headline = 0,
    Menu = 1,
    SmallBold = 2,
    Small = 3,
    Buttons = 4,
    Numbers = 5,
};

enum class MeUiSpriteId : uint16_t {
    White = 0,
    Black,
    BlueToBlack,
    StartTitleImage,
    SavingRing,
    SavingArrow,
    LoadingCircle,
    SelectArrow,
    ListMarkerBar,
    Panel1024x128,
    Panel1024x256,
    Panel512x256,
    Panel512x512,
    IconBag,
    IconBagWhiteOutline,
    IconCheckWhiteOutline,
    ArrowWhiteLeft,
    ArrowWhiteRight,
    Objective0A,
    Objective1A,
    Objective1B,
    PlayerHitBlood,
    CrossHairUnarmed,
    CrossHairReaction,
    CrossHairWeapon,
};

struct MeUiTextureDesc {
    uint16_t id = 0;
    std::string name;
    std::string file;       // file name inside the ui directory, not a full path
    uint16_t width = 0;
    uint16_t height = 0;
    uint8_t container_format = 0;
    uint32_t file_bytes = 0;
    uint32_t cdram_bytes = 0;
};

struct MeUiGlyph {
    uint16_t codepoint = 0;
    uint16_t texture = 0xffff;
    int16_t u = 0, v = 0, w = 0, h = 0;
    int16_t vertical_offset = 0;
};

struct MeUiFont {
    uint16_t id = 0;
    MeUiFontRole role = MeUiFontRole::Small;
    std::string name;
    uint16_t resolution = 720;
    int16_t kerning = 0;
    uint16_t line_height = 0;
    // Sparse Latin-1 glyph table sorted by codepoint. Texture coordinates are
    // texels in the referenced texture.
    std::vector<MeUiGlyph> glyphs;
};

struct MeUiSprite {
    uint16_t id = 0;
    uint16_t texture = 0xffff;
    std::string name;
    // Texel rectangle inside the texture. Most retail UI sprites use the full
    // texture, but keeping the rectangle costs nothing and survives atlases.
    uint16_t u = 0, v = 0, w = 0, h = 0;
};

class MeUiPack {
public:
    bool load(const std::string& path, std::string* error = nullptr);
    bool save(const std::string& path, std::string* error = nullptr) const;
    bool valid() const { return valid_; }
    void clear();

    const std::vector<MeUiTextureDesc>& textures() const { return textures_; }
    const std::vector<MeUiFont>& fonts() const { return fonts_; }
    const std::vector<MeUiSprite>& sprites() const { return sprites_; }
    std::vector<MeUiTextureDesc>& textures() { return textures_; }
    std::vector<MeUiFont>& fonts() { return fonts_; }
    std::vector<MeUiSprite>& sprites() { return sprites_; }

    const MeUiFont* font(MeUiFontRole role) const;
    const MeUiTextureDesc* texture(uint16_t id) const;
    const MeUiSprite* sprite(MeUiSpriteId id) const;
    const MeUiSprite* sprite(const std::string& name) const;
    const MeUiGlyph* glyph(const MeUiFont& font, uint32_t codepoint) const;

    // Width in the font's authored texels. Missing glyphs fall back to '?',
    // then to a space. `scale` is a plain multiplier, normally 0.75 on Vita.
    float measure_text(const MeUiFont& font, const std::string& utf8, float scale) const;

    // Total CDRAM payload bytes recorded by the cooker (not the .pak size).
    uint32_t cdram_bytes = 0;
    uint32_t texture_file_bytes = 0;

private:
    std::vector<MeUiTextureDesc> textures_;
    std::vector<MeUiFont> fonts_;
    std::vector<MeUiSprite> sprites_;
    bool valid_ = false;
};

// Lossless-enough UTF-8 decoder for HUD layout: malformed sequences become
// U+FFFD and never split continuation bytes into extra glyphs.
std::vector<uint32_t> me_ui_decode_utf8(const std::string& text);
std::string me_ui_utf8(uint32_t codepoint);

// Standard CRC32 (IEEE 802.3), used by the MEUI1 header.
uint32_t me_ui_crc32(const void* data, size_t size, uint32_t seed = 0);

}  // namespace amr
