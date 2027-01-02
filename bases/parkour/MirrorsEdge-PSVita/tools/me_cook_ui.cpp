// Cooks the retail Mirror's Edge UI fonts and sprites into VTX1 textures plus
// the deterministic MEUI1 metadata pack read by src/core/me_ui_pack.cpp.
//
// Input is read-only GOG data. The cooker deliberately uses the Package table
// and the texture decoder directly: MultiFont is a small native format, while
// texture extraction shares the exact PC mip/LZO path used by the level cookers.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#ifdef ME_TEXTURE_LZO
#include <lzo/lzo1x.h>
#endif

#include "core/me_ui_pack.h"
#include "core/names.h"
#include "core/package.h"
#include "core/stream.h"
#include "core/texture.h"
#include "vita/fall_picture.h"
#include "vita/taser_picture.h"
#include "me_flare_cook.h"

namespace fs = std::filesystem;

namespace {
using namespace amr;

constexpr size_t kMaxUiCdramBytes = 6u * 1024u * 1024u;
constexpr int kFontBlock = 1;  // the 720-line retail font set, scaled to 544 on Vita

struct FontRoleSpec {
    const char* export_name;
    MeUiFontRole role;
};

const FontRoleSpec kFontSpecs[] = {
    {"Helvetica_Headline_Thick_Italic", MeUiFontRole::Headline},
    {"Helvetica_Large_Bold", MeUiFontRole::Menu},
    {"Helvetica_Small_Bold", MeUiFontRole::SmallBold},
    {"Helvetica_Small_Normal", MeUiFontRole::Small},
    {"UI_Fonts_PS3Buttons", MeUiFontRole::Buttons},
    {"UnispaceNumbers", MeUiFontRole::Numbers},
};

struct SpriteSpec {
    const char* export_name;
    MeUiSpriteId id;
    bool required;
};

const SpriteSpec kResourceSprites[] = {
    {"White", MeUiSpriteId::White, true},
    {"Black", MeUiSpriteId::Black, true},
    {"BlueToBlack", MeUiSpriteId::BlueToBlack, false},
    {"StartTitleImage", MeUiSpriteId::StartTitleImage, true},
    {"SavingRing", MeUiSpriteId::SavingRing, true},
    {"SavingArrow", MeUiSpriteId::SavingArrow, true},
    {"LoadingCircle", MeUiSpriteId::LoadingCircle, true},
    {"SelectArrow", MeUiSpriteId::SelectArrow, true},
    {"ListMarkerBar", MeUiSpriteId::ListMarkerBar, true},
    {"Panel1024x128", MeUiSpriteId::Panel1024x128, true},
    {"Panel1024x256", MeUiSpriteId::Panel1024x256, false},
    {"Panel512x256", MeUiSpriteId::Panel512x256, true},
    {"Panel512x512", MeUiSpriteId::Panel512x512, false},
    {"Icon_Bag", MeUiSpriteId::IconBag, false},
    {"Icon_Bag_White_Outline", MeUiSpriteId::IconBagWhiteOutline, true},
    {"Icon_Check_White_Outline", MeUiSpriteId::IconCheckWhiteOutline, true},
    {"Arrow_White_Left", MeUiSpriteId::ArrowWhiteLeft, false},
    {"Arrow_White_Right", MeUiSpriteId::ArrowWhiteRight, false},
};

const SpriteSpec kObjectiveSprites[] = {
    {"Objective_0A", MeUiSpriteId::Objective0A, true},
    {"Objective_1A", MeUiSpriteId::Objective1A, true},
    {"Objective_1B", MeUiSpriteId::Objective1B, true},
};

const SpriteSpec kTdGameSprites[] = {
    {"T_FX_PlayerHit_Blood02", MeUiSpriteId::PlayerHitBlood, true},
};

// The marks of TdSPHUD in the middle of the screen.
const SpriteSpec kInGameSprites[] = {
    {"CrossHair_Unarmed", MeUiSpriteId::CrossHairUnarmed, true},
    {"CrossHair_Reaction", MeUiSpriteId::CrossHairReaction, true},
    {"CrossHair_Weapon", MeUiSpriteId::CrossHairWeapon, true},
};

struct RawGlyph {
    uint16_t codepoint = 0;
    uint16_t texture_index = 0;
    int16_t u = 0, v = 0, w = 0, h = 0;
    int16_t vertical_offset = 0;
};

struct ParsedFont {
    std::string name;
    MeUiFontRole role = MeUiFontRole::Small;
    const Package* package = nullptr;
    size_t export_index = 0;
    uint16_t resolution = 720;
    int16_t kerning = 0;
    uint16_t line_height = 0;
    std::vector<int32_t> texture_refs;
    std::vector<RawGlyph> glyphs;
};

struct TextureJob {
    const Package* package = nullptr;
    size_t export_index = 0;
    std::string object_name;
    std::string source_package;
    uint16_t id = 0;
    int max_dim = 256;
};

struct KeyLess {
    bool operator()(const std::pair<std::string, size_t>& a,
                    const std::pair<std::string, size_t>& b) const {
        return a < b;
    }
};

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string sanitize(std::string s) {
    for (char& c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (!std::isalnum(u) && c != '_' && c != '-') c = '_';
    }
    return s;
}

void fail(const std::string& message) {
    std::fprintf(stderr, "me_cook_ui: %s\n", message.c_str());
}

struct Tag {
    std::string name, type;
    int32_t size = 0;
    size_t value_pos = 0;
    bool bool_value = false;
    std::vector<uint8_t> value;
};

bool read_tag(Package& pkg, Reader& r, Tag* tag) {
    const Name name = pkg.read_name(r);
    if (!r.ok()) return false;
    tag->name = names().str(name);
    if (name.none()) return true;
    const Name type = pkg.read_name(r);
    tag->type = names().str(type);
    tag->size = r.i32();
    r.i32();  // ArrayIndex
    if (!r.ok() || tag->size < 0) return false;
    if (tag->type == "StructProperty") {
        pkg.read_name(r);
    } else if (tag->type == "BoolProperty") {
        tag->bool_value = pkg.summary().read_bool_tag(r) != 0;
    }
    if (!r.ok() || size_t(tag->size) > r.remaining()) return false;
    tag->value_pos = r.pos();
    tag->value.assign(r.here(), r.here() + size_t(tag->size));
    r.skip(size_t(tag->size));
    return r.ok();
}

bool parse_multifont(Package& pkg, size_t export_index, MeUiFontRole role,
                     ParsedFont* out, std::string* error) {
    const ExportEntry& ex = pkg.exports()[export_index];
    std::vector<uint8_t> body(size_t(ex.serial_size));
    if (!pkg.read_range(uint64_t(ex.serial_offset), body.data(), body.size())) {
        *error = "cannot read MultiFont body";
        return false;
    }
    Reader r(body.data(), body.size(), pkg.summary().big_endian());
    r.i32();  // NetIndex
    std::vector<float> resolutions;
    std::vector<uint8_t> characters;
    int32_t character_count = 0;
    bool have_characters = false;
    for (int guard = 0; guard < 256; ++guard) {
        Tag tag;
        if (!read_tag(pkg, r, &tag)) {
            *error = "bad MultiFont property tag";
            return false;
        }
        if (tag.name == "None") break;
        Reader v(body.data() + tag.value_pos, size_t(tag.size), pkg.summary().big_endian());
        if (tag.name == "ResolutionTestTable" && tag.type == "ArrayProperty") {
            const int32_t count = v.i32();
            if (count < 1 || count > 16 || size_t(count) * 4 + 4 != size_t(tag.size)) {
                *error = "bad ResolutionTestTable";
                return false;
            }
            for (int32_t i = 0; i < count; ++i) resolutions.push_back(v.f32());
        } else if (tag.name == "Textures" && tag.type == "ArrayProperty") {
            const int32_t count = v.i32();
            if (count < 1 || count > 64 || size_t(count) * 4 + 4 != size_t(tag.size)) {
                *error = "bad font Textures array";
                return false;
            }
            for (int32_t i = 0; i < count; ++i) out->texture_refs.push_back(v.i32());
        } else if (tag.name == "Characters" && tag.type == "ArrayProperty") {
            character_count = v.i32();
            if (character_count < 256 || character_count % 256 != 0 ||
                4 + size_t(character_count) * 21 != size_t(tag.size)) {
                *error = "bad Characters array";
                return false;
            }
            characters.resize(size_t(character_count) * 21);
            v.bytes(characters.data(), characters.size());
            have_characters = v.ok();
        } else if (tag.name == "Kerning" && tag.type == "IntProperty" && tag.size == 4) {
            out->kerning = int16_t(v.i32());
        }
    }
    if (!have_characters || out->texture_refs.empty() || resolutions.empty()) {
        *error = "MultiFont lacks characters, textures or resolutions";
        return false;
    }
    const int blocks = character_count / 256;
    const int block = std::min(kFontBlock, blocks - 1);
    if (size_t(block) < resolutions.size())
        out->resolution = uint16_t(std::max(1, int(resolutions[size_t(block)] + 0.5f)));
    else
        out->resolution = 720;

    Reader chars(characters.data(), characters.size(), false);
    auto glyph_at = [&](int index, RawGlyph* g) {
        chars.seek(size_t(index) * 21);
        g->u = int16_t(chars.i32());
        g->v = int16_t(chars.i32());
        g->w = int16_t(chars.i32());
        g->h = int16_t(chars.i32());
        g->texture_index = chars.u8();
        g->vertical_offset = int16_t(chars.i32());
    };
    out->glyphs.reserve(224);
    for (int cp = 32; cp < 256; ++cp) {
        if (cp == 127) continue;
        RawGlyph g;
        glyph_at(block * 256 + cp, &g);
        if (g.w <= 0 || g.h <= 0 || g.texture_index >= out->texture_refs.size()) continue;
        g.codepoint = uint16_t(cp);
        if (cp == ' ') out->line_height = uint16_t(g.h);
        out->glyphs.push_back(g);
    }
    if (!out->line_height) {
        RawGlyph space;
        glyph_at(block * 256 + ' ', &space);
        out->line_height = uint16_t(std::max(0, int(space.h)));
    }
    if (out->line_height <= 1) {
        int16_t tallest = out->line_height;
        for (const auto& glyph : out->glyphs) tallest = std::max(tallest, glyph.h);
        out->line_height = uint16_t(tallest);
    }
    if (out->glyphs.size() < 90 || !out->line_height) {
        *error = "too few usable font glyphs";
        return false;
    }
    out->name = names().str(ex.name);
    out->role = role;
    out->package = &pkg;
    out->export_index = export_index;
    return true;
}

const ExportEntry* find_export(Package& pkg, const std::string& wanted, size_t* index,
                               const char* class_name = nullptr) {
    const std::string key = lower(wanted);
    for (size_t i = 0; i < pkg.exports().size(); ++i) {
        if (lower(names().str(pkg.exports()[i].name)) != key) continue;
        if (class_name && pkg.class_name_of_export(i) != class_name) continue;
        if (index) *index = i;
        return &pkg.exports()[i];
    }
    return nullptr;
}

struct ParsedTextureProps {
    int32_t size_x = -1;
    int32_t size_y = -1;
    uint8_t format_index = 0xff;
    bool has_format_name = false;
    bool srgb = false;
    std::string format_name;
    std::string cache_name;
};

bool read_texture_props_direct(Package& pkg, Reader& r, ParsedTextureProps* out,
                               std::string* error) {
    for (int guard = 0; guard < 100000; ++guard) {
        Tag tag;
        if (!read_tag(pkg, r, &tag)) {
            if (error) *error = "texture property tag read failed";
            return false;
        }
        if (tag.name == "None") return true;
        Reader v(tag.value.data(), tag.value.size(), pkg.summary().big_endian());
        if (tag.name == "SizeX" && tag.type == "IntProperty" && tag.size == 4) {
            out->size_x = v.i32();
        } else if (tag.name == "SizeY" && tag.type == "IntProperty" && tag.size == 4) {
            out->size_y = v.i32();
        } else if (tag.name == "SRGB" && tag.type == "BoolProperty") {
            out->srgb = tag.bool_value;
        } else if (tag.name == "TextureFileCacheName" && tag.type == "NameProperty" &&
                   tag.size >= 8) {
            out->cache_name = names().str(pkg.read_name(v));
        } else if (tag.name == "Format" && tag.type == "ByteProperty") {
            if (tag.size >= 8) {
                out->format_name = names().str(pkg.read_name(v));
                out->has_format_name = true;
            } else if (tag.size == 1) {
                out->format_index = v.u8();
            }
        }
    }
    if (error) *error = "texture property tag list too long";
    return false;
}

bool pc_lzo_direct(const std::vector<uint8_t>& packed, TextureMip& mip, std::string* error) {
#ifdef ME_TEXTURE_LZO
    auto fail = [&](const char* why) {
        if (error) *error = why;
        return false;
    };
    Reader r(packed.data(), packed.size(), false);
    constexpr uint32_t block = 131072;
    if (r.u32() != kPackageTag || r.u32() != block) return fail("PC LZO chunk magic or block size");
    const auto payload = r.u32(), size = r.u32();
    if (!r.ok() || !size || size != uint32_t(mip.bulk_count)) return fail("PC LZO chunk extent");
    const auto count = (size + block - 1) / block;
    if (16ull + count * 8ull + payload != packed.size()) return fail("PC LZO payload extent");
    size_t offset = 16 + count * 8;
    mip.data.resize(size);
    for (uint32_t i = 0; i < count; ++i) {
        const auto n = r.u32(), raw = r.u32();
        if (!n || n > packed.size() - offset || raw != std::min(block, size - i * block))
            return fail("PC LZO block extent");
        lzo_uint actual = raw;
        if (lzo1x_decompress_safe(packed.data() + offset, n, mip.data.data() + i * block,
                                  &actual, nullptr) != LZO_E_OK || actual != raw)
            return fail("PC LZO block decode failed");
        offset += n;
    }
    return offset == packed.size() || fail("PC LZO payload trailing bytes");
#else
    (void)packed;
    (void)mip;
    if (error) *error = "inline PC mips require host liblzo2-dev";
    return false;
#endif
}

TextureFormat epixel_format(uint8_t value) {
    switch (value) {
    case 2: return TextureFormat::B8G8R8A8;
    case 3: return TextureFormat::G8;
    case 5: return TextureFormat::DXT1;
    case 6: return TextureFormat::DXT3;
    case 7: return TextureFormat::DXT5;
    default: return TextureFormat::Unknown;
    }
}

// The retail UI packages use an inline LZO bulk variant (flags 0x10) that the
// runtime loader does not need for level textures. This cooker-local reader is
// intentionally strict and preserves the exact stored mip chain.
bool load_texture_pc_direct(Package& pkg, size_t export_index, TextureCacheSet& caches,
                            int max_dim, TextureData* out, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    const ExportEntry& ex = pkg.exports()[export_index];
    if (ex.serial_size <= 0 || ex.serial_offset < 0) return fail("empty texture export");
    std::vector<uint8_t> body(size_t(ex.serial_size));
    if (!pkg.read_range(uint64_t(ex.serial_offset), body.data(), body.size()))
        return fail("cannot read the texture export body");
    Reader r(body.data(), body.size(), pkg.summary().big_endian());
    r.i32();  // NetIndex
    ParsedTextureProps props;
    if (!read_texture_props_direct(pkg, r, &props, error)) return false;

    TextureData tex;
    tex.name = names().str(ex.name);
    tex.path = pkg.name();
    tex.class_name = pkg.class_name_of_export(export_index);
    tex.width = props.size_x;
    tex.height = props.size_y;
    if (tex.width <= 0 || tex.height <= 0 || tex.width > 16384 || tex.height > 16384)
        return fail("bad PC texture dimensions");
    tex.format = props.has_format_name ? texture_format_from_name(props.format_name)
                                       : epixel_format(props.format_index);
    if (tex.format == TextureFormat::Unknown) return fail("unsupported PC texture format");
    tex.srgb = props.srgb;
    tex.tfc_name = props.cache_name == "None" ? std::string() : props.cache_name;

    const auto base = uint64_t(ex.serial_offset);
    if (r.u32() || r.u32() || r.u32()) return fail("PC SourceArt is not empty");
    const auto source = r.u32();
    if (source != base + r.pos()) return fail("PC SourceArt offset");
    const auto count = r.u32();
    if (!r.ok() || !count || count > 32) return fail("PC mip count");
    const bool dxt = tex.format == TextureFormat::DXT1 || tex.format == TextureFormat::DXT3 ||
                     tex.format == TextureFormat::DXT5;
    const int block = dxt ? 4 : 1;
    const std::string owner = pkg.name();
    for (uint32_t i = 0; i < count; ++i) {
        TextureMip m;
        m.flags = r.u32();
        m.bulk_count = r.i32();
        m.bulk_size = r.i32();
        m.bulk_offset = r.i32();
        const bool compressed = (m.flags & 0x10) != 0;
        const bool inline_payload = !(m.flags & 0x01);
        if (!r.ok() || (m.flags & ~uint32_t(0x11)) || m.bulk_offset < 0 ||
            m.bulk_count <= 0 || m.bulk_count > 1 << 28 ||
            m.bulk_size <= 0 || m.bulk_size > 1 << 28)
            return fail("PC mip header");
        const size_t payload_pos = r.pos();
        if (inline_payload) {
            if (uint64_t(m.bulk_offset) != base + payload_pos)
                return fail("PC inline mip offset");
            if (!compressed && m.bulk_count != m.bulk_size)
                return fail("PC inline mip extent");
            if (size_t(m.bulk_size) > r.remaining()) return fail("PC inline mip past export");
            r.skip(size_t(m.bulk_size));
        }
        m.width = r.i32();
        m.height = r.i32();
        const int expected_w = std::max(block, tex.width >> i);
        const int expected_h = std::max(block, tex.height >> i);
        if (!r.ok() || m.width != expected_w || m.height != expected_h ||
            vita_texture_level_bytes(uint8_t(tex.format), m.width, m.height) != size_t(m.bulk_count))
            return fail("PC mip dimensions");
        if (!(max_dim > 0 && std::max(m.width, m.height) > max_dim && i + 1 < count)) {
            if (compressed) {
                std::vector<uint8_t> packed;
                if (inline_payload) {
                    packed.assign(body.data() + payload_pos,
                                  body.data() + payload_pos + size_t(m.bulk_size));
                } else if (!caches.read(owner, m.bulk_offset, m.bulk_size, &packed, error)) {
                    return false;
                }
                if (!pc_lzo_direct(packed, m, error)) return false;
                m.compressed = true;
            } else if (inline_payload) {
                m.data.assign(body.data() + payload_pos,
                              body.data() + payload_pos + size_t(m.bulk_size));
                m.data_offset = base + payload_pos;
            } else {
                std::vector<uint8_t> raw;
                if (!caches.read(owner, m.bulk_offset, m.bulk_size, &raw, error)) return false;
                if (raw.size() != size_t(m.bulk_count)) return fail("PC external mip extent");
                m.data = std::move(raw);
            }
            if (tex.mips.empty()) tex.first_mip = int(i);
            tex.mips.push_back(std::move(m));
        }
    }
    tex.mip_tail_base_idx = -1;
    if (!r.ok() || r.remaining() != 0) return fail("unexpected PC mip tail");
    if (tex.mips.empty()) return fail("no PC mip after the cap");
    *out = std::move(tex);
    return true;
}

bool add_texture_job(std::vector<TextureJob>* jobs,
                     std::map<std::pair<std::string, size_t>, uint16_t, KeyLess>* ids,
                     Package& pkg, size_t export_index, int max_dim) {
    const auto key = std::make_pair(pkg.source_path(), export_index);
    if (ids->count(key)) return true;
    if (pkg.class_name_of_export(export_index) != "Texture2D") return false;
    TextureJob job;
    job.package = &pkg;
    job.export_index = export_index;
    job.object_name = names().str(pkg.exports()[export_index].name);
    job.source_package = pkg.name();
    job.id = uint16_t(jobs->size());
    job.max_dim = max_dim;
    (*ids)[key] = job.id;
    jobs->push_back(job);
    return jobs->size() < 0xffff;
}

bool cook_one_texture(TextureCacheSet& caches, const fs::path& out_dir,
                      TextureJob& job, MeUiTextureDesc* desc, uint32_t* arena_bytes,
                      std::string* error) {
    Package& pkg = *const_cast<Package*>(job.package);
    TextureData tex;
    if (!load_texture_pc_direct(pkg, job.export_index, caches, job.max_dim, &tex, error))
        return false;
    if (job.object_name == "T_FX_PlayerHit_Blood02" && tex.format == TextureFormat::DXT1 &&
        !tex.mips.empty()) {
        std::vector<uint8_t> rgba;
        if (!decode_texture_mip(tex.mips.front(), tex.format, &rgba, error)) return false;
        const int width = tex.mips.front().width / 2;
        const int height = tex.mips.front().height / 2;
        std::vector<uint8_t> mask(size_t(width) * size_t(height) * 4);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const uint8_t* src = rgba.data() + (size_t(y) * size_t(tex.mips.front().width) + size_t(x)) * 4;
                uint8_t* dst = mask.data() + (size_t(y) * size_t(width) + size_t(x)) * 4;
                const uint8_t lum = uint8_t((unsigned(src[0]) + unsigned(src[1]) + unsigned(src[2])) / 3u);
                dst[0] = dst[1] = dst[2] = 255;
                dst[3] = lum;
            }
        }
        tex.mips.resize(1);
        tex.mips[0].width = width;
        tex.mips[0].height = height;
        tex.mips[0].data = std::move(mask);
        tex.width = width;
        tex.height = height;
        tex.format = TextureFormat::A8R8G8B8;
        tex.srgb = false;
    }
    if (tex.format == TextureFormat::G8) {
        for (auto& mip : tex.mips) {
            std::vector<uint8_t> alpha(mip.data.size() * 4);
            for (size_t i = 0; i < mip.data.size(); ++i) {
                alpha[i * 4 + 0] = 255;
                alpha[i * 4 + 1] = 255;
                alpha[i * 4 + 2] = 255;
                alpha[i * 4 + 3] = mip.data[i];
            }
            mip.data = std::move(alpha);
        }
        tex.format = TextureFormat::A8R8G8B8;
        tex.srgb = false;
    }
    if (tex.mips.empty()) {
        *error = "texture has no mip after the cap";
        return false;
    }
    const std::string file = "tex" + std::to_string(job.id) + "_" + sanitize(job.object_name) + ".vtex";
    const fs::path path = out_dir / file;
    if (!write_vita_texture(tex, path.string(), error)) return false;
    TextureData readback;
    if (!read_vita_texture(path.string(), &readback, error) || readback.format != tex.format ||
        readback.mips.size() != tex.mips.size()) {
        if (error->empty()) *error = "VTX1 roundtrip failed";
        return false;
    }
    for (size_t i = 0; i < tex.mips.size(); ++i) {
        if (tex.mips[i].data != readback.mips[i].data) {
            *error = "VTX1 mip roundtrip mismatch";
            return false;
        }
    }
    VitaTextureChain chain;
    if (!scan_vita_texture_chain(path.string(), &chain, error)) return false;
    desc->id = job.id;
    desc->name = job.object_name;
    desc->file = file;
    desc->width = uint16_t(tex.mips.front().width);
    desc->height = uint16_t(tex.mips.front().height);
    desc->container_format = chain.format;
    desc->file_bytes = uint32_t(chain.file_bytes);
    desc->cdram_bytes = uint32_t(vita_texture_scene_arena_bytes(chain, true));
    *arena_bytes = desc->cdram_bytes;
    return true;
}

// The green of a picture in linear light, one value for each of columns x rows equal parts.
bool linear_green(const TextureData& tex, int columns, int rows, std::vector<float>* out, std::string* error) {
    const auto& m = tex.mips.front();
    std::vector<uint8_t> rgba;
    if (!decode_texture_mip(m, tex.format, &rgba, error)) return false;
    if (m.width % columns || m.height % rows) return *error = tex.name + ": size", false;
    const int w = m.width / columns, h = m.height / rows;
    out->assign(size_t(columns) * size_t(rows), 0.f);
    for (int y = 0; y < m.height; ++y) for (int x = 0; x < m.width; ++x) {
        const float c = float(rgba[(size_t(y) * size_t(m.width) + size_t(x)) * 4 + 1]) / 255.f;
        (*out)[size_t(y / h) * size_t(columns) + size_t(x / w)] +=
            (c <= .04045f ? c / 12.92f : std::pow((c + .055f) / 1.055f, 2.4f)) / float(w * h);
    }
    return true;
}

// taser.fx: what the last pass needs of the three pictures of M_FX_FullScreenFX_TaserHit_01 (src/vita/taser_picture.h).
// The three have no SRGB of their own in the package: they take the one of the class, which is on.
bool cook_taser(Package& pkg, TextureCacheSet& caches, const fs::path& path, std::string* error) {
    using vita::TaserPicture;
    const auto read = [&](const char* name, TextureData* tex) {
        size_t export_index = 0;
        if (!find_export(pkg, name, &export_index, "Texture2D")) return *error = std::string("missing ") + name, false;
        return load_texture_pc_direct(pkg, export_index, caches, 0, tex, error);
    };
    const auto byte = [](float v) { return uint8_t(std::lround(std::min(v, 1.f) * 255.f)); };
    TextureData clouds, round, ramp;
    std::vector<float> values;
    TaserPicture out;
    if (!read("T_FX_Noise_NoiseRandom_01_D", &clouds) || !read("T_FX_Blur_GradientRoundDown_01_D", &round) ||
        !read("T_FX_RandomRamp_01", &ramp)) return false;
    if (!linear_green(clouds, TaserPicture::side, TaserPicture::side, &values, error)) return false;
    for (float v : values) out.noise.push_back(byte(v));
    if (!linear_green(ramp, 1, TaserPicture::steps, &values, error)) return false;
    for (size_t i = 0; i < values.size(); ++i) out.ramp[i] = byte(values[i]);
    // The corners of the grid, between the texels. The border of the picture goes on: the PC would mix the other side in.
    constexpr int fine = 64;
    if (!linear_green(round, fine, fine, &values, error)) return false;
    for (int y = 0; y <= TaserPicture::rows; ++y) for (int x = 0; x <= TaserPicture::columns; ++x) {
        const float u = std::clamp(float(x) * fine / TaserPicture::columns - .5f, 0.f, fine - 1.f);
        const float v = std::clamp(float(y) * fine / TaserPicture::rows - .5f, 0.f, fine - 1.f);
        const int i = std::min(int(u), fine - 2), j = std::min(int(v), fine - 2);
        const auto at = [&](int a, int b) { return values[size_t(b) * fine + size_t(a)]; };
        const float top = at(i, j) + (at(i + 1, j) - at(i, j)) * (u - i), low = at(i, j + 1) + (at(i + 1, j + 1) - at(i, j + 1)) * (u - i);
        const float light = (top + (low - top) * (v - j)) * TaserPicture::round_scale;
        if (light > 1.f) return *error = "the light of the taser is too strong for its byte", false;
        out.round[size_t(y * (TaserPicture::columns + 1) + x)] = byte(light);
    }
    const auto file = out.write();
    std::ofstream to(path, std::ios::binary);
    to.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    to.close();
    return to ? true : (*error = "cannot write " + path.string(), false);
}

// scope.fx: the black border and the lines of the scope, one byte for each place (src/vita/fall_picture.h).
bool cook_scope(Package& pkg, TextureCacheSet& caches, const fs::path& path, std::string* error) {
    size_t export_index = 0;
    TextureData tex;
    if (!find_export(pkg, "T_FX_Scope_SniperScope_03_D", &export_index, "Texture2D")) return *error = "missing texture", false;
    if (!load_texture_pc_direct(pkg, export_index, caches, 0, &tex, error)) return false;
    if (tex.mips.empty()) return *error = "no picture", false;
    vita::ScopePicture out;
    out.width = tex.mips[0].width, out.height = tex.mips[0].height;
    std::vector<float> values;
    if (!linear_green(tex, out.width, out.height, &values, error)) return false;
    for (int y = 0; y < out.height; ++y) for (int x = 0; x < out.width; ++x) {
        const float glass = vita::ScopePicture::glass((float(x) + .5f) / float(out.width), (float(y) + .5f) / float(out.height));
        out.part.push_back(uint8_t(std::lround(std::min(1.f, values[size_t(y) * size_t(out.width) + size_t(x)] * glass) * 255.f)));
    }
    const auto file = out.write();
    if (!vita::ScopePicture().read(file)) return *error = "a size that the game does not take", false;
    std::ofstream to(path, std::ios::binary);
    to.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    to.close();
    return to ? true : (*error = "cannot write " + path.string(), false);
}

// flares.fx: all the flares of the lens that a level can place (tools/me_flare_cook.h).
bool cook_flares(const fs::path& plain, const fs::path& cooked, TextureCacheSet& caches, const fs::path& path, std::string* error) {
    Linker lk;
    for (const auto& file : {plain / "Core.upk", plain / "Engine.upk", cooked / "Effects/FX_TextureGeneric.upk", cooked / "Effects/FX_LightEffects.upk"}) {
        auto pkg = Package::load_file(file.string(), Package::Mode::kStream, error);
        if (!pkg) return *error = file.string() + ": " + *error, false;
        lk.add_package(std::move(pkg));
    }
    if (!lk.link()) return *error = "the flares do not link", false;
    InstanceStats made;
    instantiate_all(lk, &made);
    me::FlareCook cook([&](Object* texture) {
        TextureData data;
        std::string why;
        if (!texture || !texture->package || !load_texture_pc_direct(*texture->package, texture->export_index, caches, 0, &data, &why))
            throw std::runtime_error("no picture " + (texture ? names().str(texture->name) : std::string("None")) + " " + why);
        // A texture that does not say so is sRGB.
        const auto coded = apt::property(texture, "SRGB");
        data.srgb = !coded.property || coded.flag();
        return data;
    });
    const Package* light = lk.packages().back().get();
    for (size_t i = 0; light && i < light->exports().size(); ++i)
        if (auto* o = lk.resolve(light, int32_t(i) + 1); o && apt::type_name(o) == "LensFlare") cook.add(o);
    cook.finish();
    for (const auto& why : cook.refused) std::printf("me_cook_ui: flare left out: %s\n", why.c_str());
    const auto file = cook.file.write();
    vita::FlareFile again;
    if (cook.file.looks.empty() || !again.read(file)) return *error = "no flares, or a file that does not read back", false;
    size_t bytes = 0;
    for (const auto& i : cook.file.images) bytes += i.blocks.size();
    std::printf("me_cook_ui: flares=%zu materials=%zu pictures=%zu picture_bytes=%zu file=%zu\n", cook.file.looks.size(),
                cook.file.materials.size(), cook.file.images.size(), bytes, file.size());
    std::ofstream to(path, std::ios::binary);
    to.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    to.close();
    return to ? true : (*error = "cannot write " + path.string(), false);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3 && !(argc == 4 && std::string(argv[3]) == "--effects")) {
        std::fprintf(stderr, "usage: me_cook_ui <data root> <output ui directory> [--effects]\n");
        return 2;
    }
    const fs::path root = argv[1];
    const fs::path out_dir = argv[2];
    const fs::path cooked = root / "game/TdGame/CookedPC";
    const fs::path ui_dir = cooked / "UI";
    const fs::path plain = root / "plain";
    std::string error;
    if (!fs::is_directory(ui_dir) || !fs::is_directory(plain)) {
        fail("missing CookedPC/UI or plain directory under " + root.string());
        return 2;
    }
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    if (ec || !fs::is_directory(out_dir)) {
        fail("cannot create " + out_dir.string());
        return 2;
    }

    TextureCacheSet caches(cooked.string(), TexturePlatform::GogPC);
    for (const auto& file : fs::recursive_directory_iterator(cooked)) {
        if (file.is_regular_file() && lower(file.path().extension().string()) == ".upk")
            caches.add_pc_owner(file.path().stem().string(), file.path().string());
    }

    auto load_package = [&](const fs::path& path) {
        auto pkg = Package::load_file(path.string(), Package::Mode::kStream, &error);
        if (!pkg) fail(path.string() + ": " + error);
        return pkg;
    };

    auto fonts_pkg = load_package(ui_dir / "UI_Fonts_Final.upk");
    auto ps3_pkg = load_package(ui_dir / "UI_Fonts_PS3.upk");
    auto resources_pkg = load_package(ui_dir / "TdUIResources.upk");
    auto objectives_pkg = load_package(ui_dir / "TdUIResources_ObjectiveImages.upk");
    auto in_game_pkg = load_package(ui_dir / "TdUIResources_InGame.upk");
    auto tdgame_pkg = load_package(plain / "TdGame.upk");
    if (!fonts_pkg || !ps3_pkg || !resources_pkg || !objectives_pkg || !in_game_pkg || !tdgame_pkg) return 1;
    caches.add_pc_owner(tdgame_pkg->name(), tdgame_pkg->source_path());
    caches.add_pc_owner(fonts_pkg->name(), fonts_pkg->source_path());
    caches.add_pc_owner(ps3_pkg->name(), ps3_pkg->source_path());
    caches.add_pc_owner(resources_pkg->name(), resources_pkg->source_path());
    caches.add_pc_owner(objectives_pkg->name(), objectives_pkg->source_path());
    caches.add_pc_owner(in_game_pkg->name(), in_game_pkg->source_path());

    auto effects_pkg = load_package(cooked / "Effects/FX_TextureGeneric.upk");
    if (!effects_pkg) return 1;
    if (!cook_taser(*effects_pkg, caches, out_dir / "taser.fx", &error)) {
        fail("taser: " + error);
        return 1;
    }
    if (!cook_scope(*effects_pkg, caches, out_dir / "scope.fx", &error)) {
        fail("scope: " + error);
        return 1;
    }
    if (!cook_flares(plain, cooked, caches, out_dir / "flares.fx", &error)) {
        fail("flares: " + error);
        return 1;
    }
    if (argc == 4) return 0;

    std::vector<ParsedFont> parsed_fonts;
    std::vector<TextureJob> jobs;
    std::map<std::pair<std::string, size_t>, uint16_t, KeyLess> texture_ids;
    size_t glyph_total = 0;

    for (const auto& spec : kFontSpecs) {
        Package* pkg = spec.role == MeUiFontRole::Buttons ? ps3_pkg.get() : fonts_pkg.get();
        size_t export_index = 0;
        if (!find_export(*pkg, spec.export_name, &export_index, "MultiFont")) {
            fail(std::string("missing MultiFont ") + spec.export_name);
            return 1;
        }
        ParsedFont font;
        if (!parse_multifont(*pkg, export_index, spec.role, &font, &error)) {
            fail(std::string(spec.export_name) + ": " + error);
            return 1;
        }
        std::set<size_t> used_texture_indices;
        for (const auto& glyph : font.glyphs) used_texture_indices.insert(glyph.texture_index);
        for (const size_t texture_index : used_texture_indices) {
            if (texture_index >= font.texture_refs.size()) {
                fail(font.name + ": glyph texture index is outside the font");
                return 1;
            }
            const int32_t ref = font.texture_refs[texture_index];
            if (ref <= 0 || size_t(ref) > pkg->exports().size()) {
                fail(font.name + ": font texture reference is outside its package");
                return 1;
            }
            if (!add_texture_job(&jobs, &texture_ids, *pkg, size_t(ref - 1), 0)) {
                fail(font.name + ": referenced object is not a Texture2D");
                return 1;
            }
        }
        glyph_total += font.glyphs.size();
        parsed_fonts.push_back(std::move(font));
    }

    struct PendingSprite {
        const SpriteSpec* spec;
        Package* pkg;
        size_t export_index;
    };
    std::vector<PendingSprite> pending_sprites;
    auto collect_sprite = [&](const SpriteSpec& spec, Package& pkg, int max_dim) -> bool {
        size_t export_index = 0;
        if (!find_export(pkg, spec.export_name, &export_index, "Texture2D")) {
            if (spec.required) {
                fail(std::string("missing Texture2D ") + spec.export_name);
                return false;
            }
            return true;
        }
        if (!add_texture_job(&jobs, &texture_ids, pkg, export_index, max_dim)) {
            fail(std::string("cannot queue ") + spec.export_name);
            return false;
        }
        pending_sprites.push_back({&spec, &pkg, export_index});
        return true;
    };
    for (const auto& spec : kResourceSprites)
        if (!collect_sprite(spec, *resources_pkg, 512)) return 1;
    for (const auto& spec : kObjectiveSprites)
        if (!collect_sprite(spec, *objectives_pkg, 512)) return 1;
    for (const auto& spec : kInGameSprites)
        if (!collect_sprite(spec, *in_game_pkg, 512)) return 1;
    for (const auto& spec : kTdGameSprites)
        if (!collect_sprite(spec, *tdgame_pkg, 512)) return 1;

    MeUiPack pack;
    pack.textures().resize(jobs.size());
    uint64_t cdram_total = 0;
    uint64_t file_total = 0;
    size_t cooked_textures = 0;
    for (auto& job : jobs) {
        uint32_t arena = 0;
        if (!cook_one_texture(caches, out_dir, job, &pack.textures()[job.id], &arena, &error)) {
            fail(job.source_package + "." + job.object_name + ": " + error);
            return 1;
        }
        cdram_total += arena;
        file_total += pack.textures()[job.id].file_bytes;
        ++cooked_textures;
    }
    if (cdram_total > kMaxUiCdramBytes) {
        fail("UI texture CDRAM budget exceeded: " + std::to_string(cdram_total) + " bytes");
        return 1;
    }

    for (const auto& parsed : parsed_fonts) {
        MeUiFont font;
        font.id = uint16_t(parsed.role);
        font.role = parsed.role;
        font.name = parsed.name;
        font.resolution = parsed.resolution;
        font.kerning = parsed.kerning;
        font.line_height = parsed.line_height;
        for (const auto& raw : parsed.glyphs) {
            const int32_t ref = parsed.texture_refs[raw.texture_index];
            const auto key = std::make_pair(parsed.package->source_path(), size_t(ref - 1));
            const auto it = texture_ids.find(key);
            if (it == texture_ids.end()) {
                fail(parsed.name + ": glyph references an uncooked texture");
                return 1;
            }
            MeUiGlyph glyph;
            glyph.codepoint = raw.codepoint;
            glyph.texture = it->second;
            glyph.u = raw.u;
            glyph.v = raw.v;
            glyph.w = raw.w;
            glyph.h = raw.h;
            glyph.vertical_offset = raw.vertical_offset;
            font.glyphs.push_back(glyph);
        }
        pack.fonts().push_back(std::move(font));
    }

    for (const auto& pending : pending_sprites) {
        const auto key = std::make_pair(pending.pkg->source_path(), pending.export_index);
        const uint16_t texture_id = texture_ids[key];
        const auto& desc = pack.textures()[texture_id];
        MeUiSprite sprite;
        sprite.id = uint16_t(pending.spec->id);
        sprite.texture = texture_id;
        sprite.name = pending.spec->export_name;
        sprite.u = 0;
        sprite.v = 0;
        sprite.w = desc.width;
        sprite.h = desc.height;
        pack.sprites().push_back(sprite);
    }
    pack.cdram_bytes = uint32_t(cdram_total);
    pack.texture_file_bytes = uint32_t(file_total);

    const fs::path pack_path = out_dir / "me_ui.pak";
    if (!pack.save(pack_path.string(), &error)) {
        fail(error);
        return 1;
    }
    MeUiPack roundtrip;
    if (!roundtrip.load(pack_path.string(), &error) ||
        roundtrip.fonts().size() != pack.fonts().size() ||
        roundtrip.sprites().size() != pack.sprites().size() ||
        roundtrip.textures().size() != pack.textures().size()) {
        fail("MEUI1 roundtrip failed: " + error);
        return 1;
    }

    std::printf("me_cook_ui: fonts=%zu glyphs=%zu sprites=%zu textures=%zu\n",
                pack.fonts().size(), glyph_total, pack.sprites().size(), cooked_textures);
    for (const auto& font : pack.fonts())
        std::printf("  font %-34s glyphs=%3zu line=%u res=%u\n", font.name.c_str(),
                    font.glyphs.size(), unsigned(font.line_height), unsigned(font.resolution));
    std::printf("me_cook_ui: vtex_file_bytes=%llu cdram_bytes=%llu budget=%zu\n",
                static_cast<unsigned long long>(file_total),
                static_cast<unsigned long long>(cdram_total), kMaxUiCdramBytes);
    std::printf("me_cook_ui: wrote %s\n", pack_path.string().c_str());
    return 0;
}
