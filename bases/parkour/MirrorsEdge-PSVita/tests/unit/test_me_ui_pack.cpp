#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "core/me_hud.h"
#include "core/me_save.h"
#include "core/me_ui_pack.h"
#include "core/mesh.h"
#include "core/texture.h"
#include "temp_dir.h"
#include "test.h"
#include "vita/me_hud_gxm.h"

using namespace amr;

namespace {

constexpr uint16_t kSyntheticWhiteTexture = 0;
constexpr uint16_t kSyntheticButtonsTexture = 5;
constexpr uint16_t kSyntheticRingTexture = 6;
constexpr uint16_t kSyntheticArrowTexture = 7;
constexpr uint16_t kSyntheticBloodTexture = 8;

void add_texture(MeUiPack& pack, uint16_t id, uint16_t width, uint16_t height) {
    MeUiTextureDesc texture;
    texture.id = id;
    texture.name = "synthetic" + std::to_string(id);
    texture.file = "synthetic" + std::to_string(id) + ".vtex";
    texture.width = width;
    texture.height = height;
    texture.container_format = 4;
    texture.file_bytes = uint32_t(width) * height * 4;
    texture.cdram_bytes = texture.file_bytes;
    pack.textures().push_back(texture);
}

void add_glyph(MeUiFont& font, uint32_t cp, uint16_t texture) {
    MeUiGlyph glyph;
    glyph.codepoint = uint16_t(cp);
    glyph.texture = texture;
    glyph.u = 0;
    glyph.v = 0;
    glyph.w = font.role == MeUiFontRole::Buttons ? 18 : int16_t(7 + cp % 5);
    glyph.h = font.role == MeUiFontRole::Buttons ? 18 : 14;
    glyph.vertical_offset = font.role == MeUiFontRole::Buttons ? -2 : 0;
    font.glyphs.push_back(glyph);
}

void add_font(MeUiPack& pack, MeUiFontRole role, uint16_t texture) {
    MeUiFont font;
    font.id = uint16_t(role);
    font.role = role;
    font.name = "synthetic-font" + std::to_string(int(role));
    font.kerning = 1;
    font.line_height = role == MeUiFontRole::Buttons ? 18 : 14;
    for (uint32_t cp = 32; cp < 127; ++cp) add_glyph(font, cp, texture);
    for (const uint32_t cp : {192u, 194u, 199u, 200u, 201u, 202u, 203u, 206u, 207u,
                              212u, 217u, 219u, 220u, 224u, 226u, 231u, 232u, 233u,
                              234u, 235u, 238u, 239u, 244u, 249u, 251u, 252u, 171u, 187u})
        add_glyph(font, cp, texture);
    std::sort(font.glyphs.begin(), font.glyphs.end(),
              [](const MeUiGlyph& a, const MeUiGlyph& b) { return a.codepoint < b.codepoint; });
    pack.fonts().push_back(font);
}

void add_sprite(MeUiPack& pack, MeUiSpriteId id, uint16_t texture, uint16_t w, uint16_t h) {
    MeUiSprite sprite;
    sprite.id = uint16_t(id);
    sprite.texture = texture;
    sprite.name = "sprite" + std::to_string(int(id));
    sprite.w = w;
    sprite.h = h;
    pack.sprites().push_back(sprite);
}

MeUiPack make_synthetic_pack() {
    MeUiPack pack;
    for (uint16_t i = 0; i <= kSyntheticBloodTexture; ++i) add_texture(pack, i, 64, 64);
    for (const MeUiFontRole role : {MeUiFontRole::Headline, MeUiFontRole::Menu,
                                    MeUiFontRole::SmallBold, MeUiFontRole::Small,
                                    MeUiFontRole::Buttons, MeUiFontRole::Numbers})
        add_font(pack, role, uint16_t(int(role) + 1));
    add_sprite(pack, MeUiSpriteId::White, kSyntheticWhiteTexture, 16, 16);
    add_sprite(pack, MeUiSpriteId::SavingRing, kSyntheticRingTexture, 64, 64);
    add_sprite(pack, MeUiSpriteId::SavingArrow, kSyntheticArrowTexture, 64, 64);
    add_sprite(pack, MeUiSpriteId::PlayerHitBlood, kSyntheticBloodTexture, 64, 64);
    pack.cdram_bytes = 9 * 64 * 64 * 4;
    pack.texture_file_bytes = pack.cdram_bytes;
    return pack;
}

uint32_t test_crc32(const uint8_t* data, size_t n) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    return crc ^ 0xffffffffu;
}

uint32_t test_adler32(const uint8_t* data, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

void put_be32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(uint8_t(value >> 24));
    out.push_back(uint8_t(value >> 16));
    out.push_back(uint8_t(value >> 8));
    out.push_back(uint8_t(value));
}

void png_chunk(std::vector<uint8_t>& out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, uint32_t(data.size()));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    put_be32(out, test_crc32(out.data() + start, out.size() - start));
}

bool write_png(const std::string& path, const std::vector<uint8_t>& rgba, int width, int height,
               std::string* error) {
    if (width <= 0 || height <= 0 || rgba.size() < size_t(width) * size_t(height) * 4) {
        if (error) *error = "bad RGBA image";
        return false;
    }
    std::vector<uint8_t> raw;
    raw.reserve(size_t(height) * (1 + size_t(width) * 4));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        const uint8_t* row = rgba.data() + size_t(y) * size_t(width) * 4;
        raw.insert(raw.end(), row, row + size_t(width) * 4);
    }
    std::vector<uint8_t> zlib = {0x78, 0x01};
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t count = std::min<size_t>(65535, raw.size() - pos);
        const bool final = pos + count == raw.size();
        zlib.push_back(final ? 1 : 0);
        zlib.push_back(uint8_t(count));
        zlib.push_back(uint8_t(count >> 8));
        zlib.push_back(uint8_t(~count));
        zlib.push_back(uint8_t((~count) >> 8));
        zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + count);
        pos += count;
    }
    put_be32(zlib, test_adler32(raw.data(), raw.size()));

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    std::vector<uint8_t> ihdr;
    put_be32(ihdr, uint32_t(width));
    put_be32(ihdr, uint32_t(height));
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    png_chunk(png, "IHDR", ihdr);
    png_chunk(png, "IDAT", zlib);
    png_chunk(png, "IEND", {});

    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const size_t written = std::fwrite(png.data(), 1, png.size(), file);
    std::fclose(file);
    if (written != png.size()) {
        if (error) *error = "short write to " + path;
        return false;
    }
    return true;
}

struct PreviewImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

std::array<float, 4> sample_bilinear(const PreviewImage& image, float u, float v) {
    const float x = std::max(0.0f, std::min(float(image.width - 1), u * float(image.width - 1)));
    const float y = std::max(0.0f, std::min(float(image.height - 1), v * float(image.height - 1)));
    const int x0 = int(x), y0 = int(y);
    const int x1 = std::min(image.width - 1, x0 + 1);
    const int y1 = std::min(image.height - 1, y0 + 1);
    const float fx = x - float(x0), fy = y - float(y0);
    std::array<float, 4> out{};
    for (int channel = 0; channel < 4; ++channel) {
        const auto at = [&](int xx, int yy) {
            return float(image.rgba[(size_t(yy) * size_t(image.width) + size_t(xx)) * 4 + channel]);
        };
        const float top = at(x0, y0) * (1.0f - fx) + at(x1, y0) * fx;
        const float bottom = at(x0, y1) * (1.0f - fx) + at(x1, y1) * fx;
        out[size_t(channel)] = (top * (1.0f - fy) + bottom * fy) / 255.0f;
    }
    return out;
}

void composite_sprite(std::vector<uint8_t>& canvas, const PreviewImage& image, MeHudSprite sprite) {
    if (!(sprite.rgba & 255) || sprite.w <= 0 || sprite.h <= 0) return;
    float x0 = sprite.x, y0 = sprite.y, x1 = sprite.x + sprite.w, y1 = sprite.y + sprite.h;
    float u0 = sprite.u0, v0 = sprite.v0, u1 = sprite.u1, v1 = sprite.v1;
    if (x0 < 0) {
        u0 += (0.0f - x0) / sprite.w * (u1 - u0);
        x0 = 0;
    }
    if (y0 < 0) {
        v0 += (0.0f - y0) / sprite.h * (v1 - v0);
        y0 = 0;
    }
    if (x1 > 960) {
        u1 -= (x1 - 960.0f) / sprite.w * (u1 - u0);
        x1 = 960;
    }
    if (y1 > 544) {
        v1 -= (y1 - 544.0f) / sprite.h * (v1 - v0);
        y1 = 544;
    }
    if (x1 <= x0 || y1 <= y0) return;

    auto rotate = [&](float x, float y) {
        if (sprite.rotation_deg == 0.0f) return std::make_pair(x, y);
        const float cx = x0 + (x1 - x0) * sprite.pivot_x;
        const float cy = y0 + (y1 - y0) * sprite.pivot_y;
        const float radians = sprite.rotation_deg * 0.01745329251994329577f;
        const float sn = std::sin(radians), cs = std::cos(radians);
        const float dx = x - cx, dy = y - cy;
        return std::make_pair(cx + dx * cs - dy * sn, cy + dx * sn + dy * cs);
    };
    const auto p0 = rotate(x0, y0);
    const auto p1 = rotate(x1, y0);
    const auto p2 = rotate(x1, y1);
    const auto p3 = rotate(x0, y1);
    const float min_x = std::min({p0.first, p1.first, p2.first, p3.first});
    const float max_x = std::max({p0.first, p1.first, p2.first, p3.first});
    const float min_y = std::min({p0.second, p1.second, p2.second, p3.second});
    const float max_y = std::max({p0.second, p1.second, p2.second, p3.second});
    const int left = std::max(0, int(std::floor(min_x)));
    const int right = std::min(959, int(std::ceil(max_x)));
    const int top = std::max(0, int(std::floor(min_y)));
    const int bottom = std::min(543, int(std::ceil(max_y)));
    const float eu_x = p1.first - p0.first, eu_y = p1.second - p0.second;
    const float ev_x = p3.first - p0.first, ev_y = p3.second - p0.second;
    const float det = eu_x * ev_y - eu_y * ev_x;
    if (std::fabs(det) < 0.0001f) return;
    const std::array<float, 4> tint = {
        float((sprite.rgba >> 24) & 255) / 255.0f,
        float((sprite.rgba >> 16) & 255) / 255.0f,
        float((sprite.rgba >> 8) & 255) / 255.0f,
        float(sprite.rgba & 255) / 255.0f,
    };

    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            const float lx = float(x) + 0.5f - p0.first;
            const float ly = float(y) + 0.5f - p0.second;
            const float a = (lx * ev_y - ly * ev_x) / det;
            const float b = (eu_x * ly - eu_y * lx) / det;
            if (a < -0.001f || a > 1.001f || b < -0.001f || b > 1.001f) continue;
            const auto texel = sample_bilinear(image, u0 + (u1 - u0) * a, v0 + (v1 - v0) * b);
            const float alpha = texel[3] * tint[3];
            if (alpha <= 0.0f) continue;
            uint8_t* dst = canvas.data() + (size_t(y) * 960 + size_t(x)) * 4;
            for (int channel = 0; channel < 3; ++channel) {
                const float src = texel[size_t(channel)] * tint[size_t(channel)] * 255.0f;
                dst[channel] = uint8_t(std::clamp(src * alpha + float(dst[channel]) * (1.0f - alpha),
                                                  0.0f, 255.0f) + 0.5f);
            }
            dst[3] = uint8_t(std::clamp((alpha + float(dst[3]) / 255.0f * (1.0f - alpha)) * 255.0f,
                                        0.0f, 255.0f) + 0.5f);
        }
    }
}

bool load_preview_images(const std::string& stage, const MeUiPack& pack,
                         std::map<uint16_t, PreviewImage>* images, std::string* error) {
    images->clear();
    for (const auto& desc : pack.textures()) {
        TextureData texture;
        const std::string path = (std::filesystem::path(stage) / desc.file).string();
        if (!read_vita_texture(path, &texture, error) || texture.mips.empty()) {
            if (error) *error = desc.file + ": " + (error->empty() ? "empty VTX1" : *error);
            return false;
        }
        PreviewImage image;
        image.width = texture.mips.front().width;
        image.height = texture.mips.front().height;
        if (!decode_texture_mip(texture.mips.front(), texture.format, &image.rgba, error)) {
            if (error) *error = desc.file + ": " + *error;
            return false;
        }
        if (image.width != desc.width || image.height != desc.height) {
            if (error) *error = desc.file + ": base dimensions do not match MEUI1";
            return false;
        }
        (*images)[desc.id] = std::move(image);
    }
    return true;
}

bool render_preview(const MeUiPack& pack, const std::map<uint16_t, PreviewImage>& images,
                    const std::vector<MeHudSprite>& sprites, const std::string& path,
                    std::string* error) {
    std::vector<uint8_t> canvas(960 * 544 * 4);
    for (size_t i = 0; i < 960 * 544; ++i) {
        canvas[i * 4 + 0] = 154;
        canvas[i * 4 + 1] = 190;
        canvas[i * 4 + 2] = 210;
        canvas[i * 4 + 3] = 255;
    }
    for (const auto& sprite : sprites) {
        const auto image = images.find(sprite.texture_id);
        if (image == images.end()) continue;
        composite_sprite(canvas, image->second, sprite);
    }
    return write_png(path, canvas, 960, 544, error);
}

bool write_hud_preview(const MeHud& hud, const MeUiPack& pack,
                       const std::map<uint16_t, PreviewImage>& images,
                       const std::filesystem::path& previews, const char* name,
                       size_t* quad_count) {
    std::vector<MeHudSprite> sprites;
    if (!hud.draw_textured(pack, sprites) || sprites.empty()) return false;
    std::string error;
    const auto path = previews / name;
    if (!render_preview(pack, images, sprites, path.string(), &error)) {
        std::printf("    preview %s: %s\n", name, error.c_str());
        return false;
    }
    if (quad_count) *quad_count = sprites.size();
    return true;
}

bool has_texture(const std::vector<MeHudSprite>& sprites, uint16_t texture) {
    for (const auto& sprite : sprites)
        if (sprite.texture_id == texture) return true;
    return false;
}

float half_to_float_test(uint16_t h) {
    const uint32_t sign = uint32_t(h & 0x8000) << 16;
    uint32_t bits = 0;
    const int exp = (h >> 10) & 31;
    const uint32_t mantissa = h & 1023;
    if (!exp) bits = mantissa ? 0 : sign;
    else bits = sign | uint32_t(exp + 112) << 23 | (mantissa << 13);
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}

}  // namespace

TEST(me_ui_pack_roundtrip_utf8_metrics_and_fallback) {
    amrtest::TempDir root("me-ui-pack-XXXXXX");
    const std::string path = root.path + "/me_ui.pak";
    MeUiPack original = make_synthetic_pack();
    std::string error;
    CHECK(original.save(path, &error));
    CHECK(error.empty());

    MeUiPack pack;
    CHECK(pack.load(path, &error));
    CHECK(pack.valid());
    CHECK_EQ(pack.textures().size(), original.textures().size());
    CHECK_EQ(pack.fonts().size(), original.fonts().size());
    CHECK_EQ(pack.sprites().size(), original.sprites().size());
    CHECK_EQ(pack.cdram_bytes, original.cdram_bytes);
    CHECK(pack.font(MeUiFontRole::Headline));
    CHECK(pack.font(MeUiFontRole::Buttons));
    CHECK(pack.sprite(MeUiSpriteId::White));

    const auto* small = pack.font(MeUiFontRole::Small);
    CHECK(small);
    if (small) {
        CHECK(pack.glyph(*small, 0xe9u));
        CHECK(pack.glyph(*small, 0xc0u));
        CHECK(pack.glyph(*small, 0xe7u));
        const float latin = pack.measure_text(*small, "Àâçéèêëîïôùûü«»", 0.75f);
        const float ascii = pack.measure_text(*small, "AACEEEEIIOUUU<>", 0.75f);
        CHECK(latin > 0.0f);
        CHECK(latin != ascii);
    }

    const auto utf8 = me_ui_decode_utf8("A\xc3\xa9\xe2\x82\xac");
    CHECK_EQ(utf8.size(), 3u);
    if (utf8.size() == 3) {
        CHECK_EQ(utf8[0], uint32_t('A'));
        CHECK_EQ(utf8[1], 0xe9u);
        CHECK_EQ(utf8[2], 0x20acu);
    }
    const auto malformed = me_ui_decode_utf8(std::string("x\xc0\xafy", 4));
    CHECK_EQ(malformed.size(), 4u);
    CHECK(me_ui_utf8(0xe9) == std::string("\xc3\xa9"));
    CHECK_EQ(me_ui_crc32("abc", 3), 0x352441c2u);

    std::vector<uint8_t> corrupted;
    {
        FILE* file = std::fopen(path.c_str(), "rb");
        CHECK(file != nullptr);
        if (file) {
            std::fseek(file, 0, SEEK_END);
            corrupted.resize(size_t(std::ftell(file)));
            std::rewind(file);
            CHECK(std::fread(corrupted.data(), 1, corrupted.size(), file) == corrupted.size());
            std::fclose(file);
        }
    }
    if (!corrupted.empty()) {
        corrupted.back() ^= 0x5a;
        const std::string bad_path = root.path + "/bad.pak";
        FILE* file = std::fopen(bad_path.c_str(), "wb");
        CHECK(file != nullptr);
        if (file) {
            CHECK(std::fwrite(corrupted.data(), 1, corrupted.size(), file) == corrupted.size());
            std::fclose(file);
        }
        MeUiPack bad;
        CHECK(!bad.load(bad_path, &error));
        CHECK(!bad.valid());
    }

    MeUiPack absent;
    error.clear();
    CHECK(!absent.load(root.path + "/missing/me_ui.pak", &error));
    CHECK(!error.empty());
}

TEST(me_hud_base_mip_one_pass_matches_the_cooked_texture) {
    amrtest::TempDir root("hud-vtx-XXXXXX");
    MeUiPack pack;
    add_texture(pack, 0, 64, 64);
    auto& desc = pack.textures().front();
    const auto path = root.path + "/" + desc.file;
    TextureData data;
    data.format = TextureFormat(desc.container_format);
    data.width = data.height = 64;
    for (int w : {64, 32}) {
        TextureMip m;
        m.width = m.height = w;
        m.data.resize(w*w*4);
        for (size_t i = 0; i < m.data.size(); ++i) m.data[i] = uint8_t(i + w);
        data.mips.push_back(std::move(m));
    }
    std::string error;
    CHECK(write_vita_texture(data, path, &error));
    desc.file_bytes = uint32_t(std::filesystem::file_size(path));
    TextureMip mip;
    CHECK(vita::MeHudGxm::read_ui_base(root.path, desc, mip, error));
    CHECK(mip.data == data.mips.front().data);
    ++desc.width;
    CHECK(!vita::MeHudGxm::read_ui_base(root.path, desc, mip, error));
    --desc.width;
    std::filesystem::resize_file(path, desc.file_bytes - 1);
    CHECK(!vita::MeHudGxm::read_ui_base(root.path, desc, mip, error));
}

TEST(me_hud_textured_buttons_telemetry_and_idle_rebuild) {
    amrtest::TempDir root("me-ui-hud-XXXXXX");
    MeUiPack synthetic = make_synthetic_pack();
    std::string error;
    CHECK(synthetic.save(root.path + "/me_ui.pak", &error));
    MeUiPack pack;
    CHECK(pack.load(root.path + "/me_ui.pak", &error));
    CHECK(pack.valid());

    ConfigDb db;
    CHECK(merge_pc_config("TdGameUI.int", "[TdTutorialMessages]\n"
                          "Step=<StringAliasBindings:GBA_Jump> up\n"
                          "Slide=<StringAliasBindings:GBA_Crouch> down\n"
                          "Use=<StringAliasBindings:GBA_Use> open\n", &db, &error));
    MeHud hud(db, MeHudLanguage::INT);
    MeHud empty_hud(db, MeHudLanguage::INT);
    MeUiPack invalid;
    std::vector<MeHudSprite> sprites;
    CHECK(!empty_hud.draw_textured(invalid, sprites));
    empty_hud.set_hit_flash(1.f);
    std::vector<MeHudRect> spans;
    empty_hud.draw(spans);
    CHECK(empty_hud.draw_textured(pack, sprites));
    CHECK(!has_texture(sprites, kSyntheticBloodTexture));
    // Both HUDs fade four 8-pixel bands along each edge, leaving the centre clear.
    CHECK(spans.size() >= 16 && sprites.size() >= 16);
    for (size_t i = 0; i < 16 && i < spans.size() && i < sprites.size(); ++i) {
        const auto& s = sprites[i];
        const auto& r = spans[i];
        CHECK(s.texture_id == kSyntheticWhiteTexture && s.rgba == r.rgba);
        CHECK(s.x == r.x && s.y == r.y && s.w == r.w && s.h == r.h);
        CHECK((s.w == 8 || s.h == 8) && (s.rgba & 255) == (4 - i / 4) * 32);
    }

    CHECK(hud.prompt("Use", 1200));
    CHECK(hud.draw_textured(pack, sprites));
    CHECK(has_texture(sprites, kSyntheticButtonsTexture));
    auto shoulder = [&](char label) {
        CHECK(hud.draw_textured(pack, sprites));
        CHECK(!has_texture(sprites, kSyntheticButtonsTexture));
        // The text atlas gives L and R distinct widths. Confirm both the
        // actual letter and the contrasting shoulder behind it.
        const auto it = std::find_if(sprites.begin(), sprites.end(), [](const auto& q) {
            return q.rgba == 0x101b2cffu;
        });
        CHECK(it != sprites.end());
        if (it != sprites.end()) {
            CHECK_NEAR(it->w / it->h, float(7 + label % 5) / 14.f, .001f);
            CHECK(it != sprites.begin() && (it-1)->texture_id == kSyntheticWhiteTexture);
        }
    };
    CHECK(hud.prompt("Slide", 1200));
    CHECK(hud.state().prompt == "[R] down");
    shoulder('R');
    CHECK(hud.prompt("Step", 1200));
    CHECK(hud.state().prompt == "[L] up");
    shoulder('L');
    hud.set_progress("Reach the relay", "CP 01");
    hud.set_health_ratio(0.55f);
    hud.set_hit_flash(0.8f);
    hud.set_reaction_ratio(0.7f);
    hud.set_enemy_targeted(true);
    hud.set_save_spin_deg(90.0f);
    hud.notify_saved(1000);
    CHECK(hud.draw_textured(pack, sprites));
    CHECK(!sprites.empty());
    CHECK(!has_texture(sprites, kSyntheticBloodTexture));
    CHECK(has_texture(sprites, kSyntheticRingTexture));
    bool rotated_ring = false;
    bool red_reticle = false;
    for (const auto& sprite : sprites) {
        rotated_ring = rotated_ring ||
            (sprite.texture_id == kSyntheticRingTexture && std::fabs(sprite.rotation_deg - 90.0f) < 0.01f);
        red_reticle = red_reticle ||
            (sprite.texture_id == kSyntheticWhiteTexture && sprite.rgba == 0xe31b23ff &&
             sprite.w <= 6.0f && sprite.h <= 6.0f);
    }
    CHECK(rotated_ring);
    CHECK(red_reticle);

    hud.tick(100);
    CHECK_NEAR(hud.state().hit_flash, 0.66, 0.0001);
    CHECK_EQ(hud.state().save_toast_ms, 900u);
    CHECK_NEAR(hud.state().save_spin_deg, 108.0, 0.0001);
    hud.tick(1000);
    CHECK_EQ(hud.state().save_toast_ms, 0u);
    CHECK(hud.state().hit_flash < 0.66f);

    hud.set_save_spin_deg(90.0f);
    hud.notify_saved(1000);
    vita::MeHudGxm stream;
    CHECK(stream.init());
    CHECK(stream.load_ui_pack(root.path));
    CHECK(stream.textured_ui());
    CHECK(stream.sync(hud));
    CHECK(stream.batch_count() > 0);
    if (stream.batch_count() > 0) {
        bool textured_batch = false;
        for (size_t i = 0; i < stream.batch_count(); ++i)
            textured_batch = textured_batch || stream.batch(i).texture_id != 0xffff;
        CHECK(textured_batch);
    }
    auto* mutable_vertices = const_cast<vita::SceneVertex*>(stream.vertices());
    const float first_x = mutable_vertices[0].x;
    mutable_vertices[0].x = -12345.0f;
    CHECK(stream.sync(hud));
    CHECK_NEAR(mutable_vertices[0].x, -12345.0, 0.0001);  // no idle rebuild
    hud.set_enemy_targeted(false);
    CHECK(stream.sync(hud));
    CHECK(mutable_vertices[0].x != -12345.0f);
    CHECK_NEAR(mutable_vertices[0].x, first_x, 0.001);
    stream.shutdown();
}

TEST(me_hud_gxm_textured_batches_clipping_and_rotation) {
    vita::MeHudGxm stream;
    CHECK(stream.init());
    std::vector<MeHudSprite> sprites;
    sprites.push_back({10, 20, 30, 12, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffff, 2, 0.0f, 0.5f, 0.5f});
    sprites.push_back({50, 20, 30, 12, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffff, 2, 0.0f, 0.5f, 0.5f});
    sprites.push_back({90, 20, 30, 12, 0.0f, 0.0f, 1.0f, 1.0f, 0xff0000ff, 2, 0.0f, 0.5f, 0.5f});
    sprites.push_back({130, 20, 30, 12, 0.0f, 0.0f, 1.0f, 1.0f, 0xff0000ff, 3, 0.0f, 0.5f, 0.5f});
    sprites.push_back({170, 20, 30, 12, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffff00, 3, 0.0f, 0.5f, 0.5f});
    sprites.push_back({-10, 40, 40, 20, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffff, 3, 0.0f, 0.5f, 0.5f});
    sprites.push_back({100, 100, 40, 20, 0.0f, 0.0f, 1.0f, 1.0f, 0xffffffff, 3, 90.0f, 0.5f, 0.5f});
    CHECK(stream.update_textured(sprites.data(), sprites.size()));
    CHECK_EQ(stream.batch_count(), 4u);
    if (stream.batch_count() >= 4) {
        CHECK_EQ(stream.batch(0).first_quad, 0u);
        CHECK_EQ(stream.batch(0).quads, 2u);
        CHECK_EQ(stream.batch(0).texture_id, 2u);
        CHECK_EQ(stream.batch(1).quads, 1u);
        CHECK_EQ(stream.batch(1).rgba, 0xff0000ffu);
        CHECK_EQ(stream.batch(2).quads, 1u);
        CHECK_EQ(stream.batch(2).texture_id, 3u);
        CHECK_EQ(stream.batch(3).quads, 2u);
        CHECK_EQ(stream.batch(3).texture_id, 3u);
    }
    const vita::SceneVertex* vertices = stream.vertices();
    const size_t clipped = size_t(stream.batch(3).first_quad) * 4;
    CHECK_NEAR(vertices[clipped].x, 0.0, 0.0001);
    CHECK(half_to_float_test(vertices[clipped].u) > 0.20f);
    const size_t rotated = clipped + 4;
    CHECK(std::fabs(vertices[rotated].x - vertices[rotated + 1].x) < 0.01f);
    CHECK(std::fabs(vertices[rotated].y - vertices[rotated + 3].y) < 0.01f);
    stream.shutdown();
}

TEST(me_ui_pack_retail_stage_and_previews) {
    const char* stage_env = std::getenv("ME_UI_STAGE");
    if (!stage_env) return;
    const std::string stage = stage_env;
    MeUiPack pack;
    std::string error;
    CHECK(pack.load((std::filesystem::path(stage) / "me_ui.pak").string(), &error));
    if (!pack.valid()) {
        std::printf("    MEUI1 load failed: %s\n", error.c_str());
        return;
    }
    CHECK_EQ(pack.fonts().size(), 6u);
    CHECK(pack.textures().size() >= 30u);
    CHECK(pack.sprites().size() >= 20u);
    CHECK(pack.cdram_bytes <= 6u * 1024u * 1024u);
    CHECK(pack.cdram_bytes > 2000000u);
    CHECK(pack.texture_file_bytes >= pack.cdram_bytes);

    size_t glyphs = 0;
    for (const auto& font : pack.fonts()) glyphs += font.glyphs.size();
    CHECK(glyphs >= 1200u);
    for (const MeUiFontRole role : {MeUiFontRole::Headline, MeUiFontRole::Menu,
                                    MeUiFontRole::SmallBold, MeUiFontRole::Small,
                                    MeUiFontRole::Buttons, MeUiFontRole::Numbers})
        CHECK(pack.font(role) != nullptr);
    const auto* buttons = pack.font(MeUiFontRole::Buttons);
    CHECK(buttons != nullptr);
    if (buttons) {
        for (const char key : std::string("ABXY0123456LRHV<>"))
            CHECK(pack.glyph(*buttons, uint32_t(key)) != nullptr);
    }
    const std::string latin1 =
        "\xc3\x80\xc3\x82\xc3\x87\xc3\x89\xc3\x88\xc3\x8a\xc3\x8b"
        "\xc3\x8e\xc3\x8f\xc3\x94\xc3\x99\xc3\x9b\xc3\x9c"
        "\xc3\xa0\xc3\xa2\xc3\xa7\xc3\xa9\xc3\xa8\xc3\xaa\xc3\xab"
        "\xc3\xae\xc3\xaf\xc3\xb4\xc3\xb9\xc3\xbb\xc3\xbc\xc2\xab\xc2\xbb";
    for (const MeUiFontRole role : {MeUiFontRole::Headline, MeUiFontRole::Menu,
                                    MeUiFontRole::SmallBold, MeUiFontRole::Small}) {
        const auto* font = pack.font(role);
        CHECK(font != nullptr);
        if (!font) continue;
        for (const uint32_t cp : me_ui_decode_utf8(latin1)) CHECK(pack.glyph(*font, cp) != nullptr);
        CHECK(pack.measure_text(*font, "Œuvre d’été", 0.75f) > 0.0f);
    }
    for (const MeUiSpriteId id : {MeUiSpriteId::White, MeUiSpriteId::StartTitleImage,
                                  MeUiSpriteId::SavingRing, MeUiSpriteId::SavingArrow,
                                  MeUiSpriteId::LoadingCircle, MeUiSpriteId::SelectArrow,
                                  MeUiSpriteId::ListMarkerBar, MeUiSpriteId::Panel1024x128,
                                  MeUiSpriteId::Panel512x256, MeUiSpriteId::IconBagWhiteOutline,
                                  MeUiSpriteId::IconCheckWhiteOutline, MeUiSpriteId::Objective0A,
                                  MeUiSpriteId::Objective1A, MeUiSpriteId::Objective1B,
                                  MeUiSpriteId::PlayerHitBlood})
        CHECK(pack.sprite(id) != nullptr);
    const MeUiSprite* blood_sprite = pack.sprite(MeUiSpriteId::PlayerHitBlood);
    CHECK(blood_sprite != nullptr);
    if (blood_sprite) {
        const MeUiTextureDesc* blood_texture = pack.texture(blood_sprite->texture);
        CHECK(blood_texture != nullptr);
        if (blood_texture) {
            CHECK_EQ(blood_texture->width, 256u);
            CHECK_EQ(blood_texture->height, 256u);
        }
    }

    std::map<uint16_t, PreviewImage> images;
    CHECK(load_preview_images(stage, pack, &images, &error));
    if (images.empty()) {
        std::printf("    preview texture decode failed: %s\n", error.c_str());
        return;
    }
    if (blood_sprite) {
        const auto blood_image = images.find(blood_sprite->texture);
        CHECK(blood_image != images.end());
        if (blood_image != images.end()) {
            size_t transparent = 0, dense = 0;
            for (size_t i = 3; i < blood_image->second.rgba.size(); i += 4) {
                transparent += blood_image->second.rgba[i] == 0;
                dense += blood_image->second.rgba[i] >= 192;
            }
            CHECK(transparent > 1000u);
            CHECK(dense > 100u);
        }
    }

    const auto previews = std::filesystem::path(stage).parent_path() / "previews";
    std::error_code ec;
    std::filesystem::create_directories(previews, ec);
    CHECK(!ec);

    ConfigDb db;
    CHECK(merge_pc_config("TdGameUI.int", "[TdTutorialMessages]\nStep=<StringAliasBindings:GBA_Jump> pour sauter\n", &db, &error));
    CHECK(merge_pc_config("A_VO_SP00.int", "[Sample SoundNodeWave]\n"
                          "Subtitles[0]=(Text=\" \", Time=0)\n"
                          "Subtitles[1]=(Text=\"C\xe9leste, r\xe9ponds. Le convoi approche.\", Time=0.2)\n",
                          &db, &error));
    MeProfile profile = default_me_profile();
    profile.language = MeHudLanguage::FRA;
    profile.sp00_completed = true;
    MeHud hud(db, MeHudLanguage::FRA);
    hud.bind_profile(&profile);

    size_t title_quads = 0, pause_quads = 0, options_quads = 0, objectives_quads = 0, ingame_quads = 0;
    vita::MeHudGxm gxm;
    CHECK(gxm.init());
    CHECK(gxm.load_ui_pack(stage));

    hud.main_menu(true);
    hud.notify_saved(900);
    CHECK(write_hud_preview(hud, pack, images, previews, "title.png", &title_quads));
    CHECK(gxm.update(hud));
    const size_t title_batches = gxm.batch_count();

    hud.enter_game();
    // Capture the full pause menu. The checkpoint row is only available
    // after a checkpoint has actually been registered.
    hud.set_checkpoint_available(true);
    CHECK(hud.press(MeHudKey::Start) == MeHudAction::Pause);
    CHECK(write_hud_preview(hud, pack, images, previews, "pause.png", &pause_quads));
    CHECK(gxm.update(hud));
    const size_t pause_batches = gxm.batch_count();

    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    hud.press(MeHudKey::Down);
    CHECK(hud.press(MeHudKey::Cross) == MeHudAction::Options);
    CHECK(hud.state().menu == MeHudMenu::Options);
    CHECK(write_hud_preview(hud, pack, images, previews, "options.png", &options_quads));
    CHECK(gxm.update(hud));
    const size_t options_batches = gxm.batch_count();

    hud.enter_game();
    hud.set_chapter_id("SP00");
    CHECK(hud.press(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(write_hud_preview(hud, pack, images, previews, "objectives.png", &objectives_quads));
    CHECK(gxm.update(hud));
    hud.set_chapter_id("SP01");
    CHECK(hud.state().title == "OBJECTIFS");
    CHECK(!hud.state().items.empty() &&
          hud.state().items.front().find("Livrer la valise") != std::string::npos);
    CHECK(write_hud_preview(hud, pack, images, previews, "objectives_sp01.png", nullptr));
    CHECK(gxm.update(hud));
    const size_t objectives_batches = gxm.batch_count();

    hud.enter_game();
    hud.set_progress("Atteindre le relais sans être repéré", "CP 02");
    CHECK(hud.prompt("Step", 5000));
    CHECK(hud.voice("Sample", 4000));
    hud.tick(250);
    hud.set_health_ratio(0.48f);
    hud.set_hit_flash(0.75f);
    hud.set_reaction_ratio(0.68f);
    hud.set_enemy_targeted(true);
    hud.notify_saved(1200);
    hud.set_save_spin_deg(145.0f);
    CHECK(write_hud_preview(hud, pack, images, previews, "ingame_hud.png", &ingame_quads));
    CHECK(gxm.update(hud));
    const size_t ingame_batches = gxm.batch_count();
    gxm.shutdown();
    CHECK(title_batches > 0u && pause_batches > 0u && options_batches > 0u &&
          objectives_batches > 0u && ingame_batches > 0u);
    std::printf("    retail HUD batches: title=%zu pause=%zu options=%zu objectives=%zu ingame=%zu (cap=%zu)\n",
                title_batches, pause_batches, options_batches, objectives_batches, ingame_batches,
                vita::MeHudGxm::max_batches);

    CHECK(title_quads > 20u);
    CHECK(pause_quads > 20u);
    CHECK(options_quads > 20u);
    CHECK(objectives_quads > 20u);
    CHECK(ingame_quads > 20u);
    for (const char* name : {"title.png", "pause.png", "options.png", "objectives.png", "ingame_hud.png"}) {
        const auto path = previews / name;
        CHECK(std::filesystem::exists(path));
        if (std::filesystem::exists(path)) CHECK(std::filesystem::file_size(path) > 1000u);
    }
    std::printf("    retail UI census: fonts=%zu glyphs=%zu sprites=%zu textures=%zu cdram=%u previews=%s\n",
                pack.fonts().size(), glyphs, pack.sprites().size(), pack.textures().size(),
                pack.cdram_bytes, previews.string().c_str());
}
