#include "vita/me_ui_gxm.h"
#include "core/me_menus.h"
#include "core/me_texts.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

#include "core/objects.h"
#include "core/texture.h"

#ifdef __vita__
#include "vita/render.h"
#endif

namespace amr::vita {
namespace {

constexpr uint32_t up(uint32_t v, uint32_t to) { return (v + to - 1) / to * to; }

#ifdef __vita__
bool describe(const ui::Picture& p, const void* data, bool opacity, SceGxmTexture* out) {
    SceGxmTextureFormat format;
    switch (TextureFormat(p.format)) {
    case TextureFormat::DXT1: format = SCE_GXM_TEXTURE_FORMAT_UBC1; break;
    case TextureFormat::DXT3: format = SCE_GXM_TEXTURE_FORMAT_UBC2; break;
    case TextureFormat::DXT5: format = SCE_GXM_TEXTURE_FORMAT_UBC3; break;
    case TextureFormat::A8R8G8B8:
    case TextureFormat::B8G8R8A8: format = SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB; break;
    case TextureFormat::G8: format = opacity ? SCE_GXM_TEXTURE_FORMAT_U8_R111 : SCE_GXM_TEXTURE_FORMAT_L8; break;
    default: return false;
    }
    if (sceGxmTextureInitSwizzled(out, data, format, p.width, p.height, p.levels) < 0) return false;
    const auto side = [&](int bit) { return p.clamp & bit ? SCE_GXM_TEXTURE_ADDR_CLAMP : SCE_GXM_TEXTURE_ADDR_REPEAT; };
    sceGxmTextureSetMinFilter(out, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(out, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMipFilter(out, p.levels > 1 ? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED : SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
    // A mask repeats as its material says. The others are read inside of the picture: their edge must not bring the other one.
    sceGxmTextureSetUAddrMode(out, p.linear ? side(1) : SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(out, p.linear ? side(2) : SCE_GXM_TEXTURE_ADDR_CLAMP);
    return true;
}
#endif

}  // namespace

#ifdef __vita__
bool MeUiGxm::init(Renderer& renderer, const std::string& pack) {
    if (vertices_) return renderer_ == &renderer;
    if (!renderer.create_me_ui_programs()) {
        error_ = "the programs of the interface cannot be made";
        return false;
    }
#else
bool MeUiGxm::init(const std::string& pack) {
    if (vertices_) return true;
#endif
    error_.clear();
    if (!pack_.open(pack, &error_)) return false;
    if (me_vita_settings && !words_) {
        // Reserve once while opening the menu. SELECT and navigation need no growth.
        staged_.vertices.reserve(kQuads * 4);
        staged_.batches.reserve(128);
        draws_.reserve(128);
        pending_draws_.reserve(128);
    }
    counts_ = {};
    counts_.vertex_bytes = up(uint32_t(kQuads * 4 * sizeof(ui::UiVertex)), 4096);
#ifdef __vita__
    counts_.vertex_bytes *= PipelineSerial::banks(renderer.pipelined());
    void* base = nullptr;
    const int block = sceKernelAllocMemBlock("me_ui", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, counts_.vertex_bytes, nullptr);
    if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0 ||
        sceGxmMapMemory(base, counts_.vertex_bytes, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
        if (block >= 0) sceKernelFreeMemBlock(block);
        pack_.close();
        error_ = "no memory for the rectangles of the interface";
        return false;
    }
    block_ = block;
    renderer_ = &renderer;
    first_bank_ = vertices_ = static_cast<ui::UiVertex*>(base);
#else
    vertices_ = new ui::UiVertex[kQuads * 4]();
#endif
    return true;
}

void MeUiGxm::close() {
    if (vertices_) {
#ifdef __vita__
        const auto r = renderer_->me_ui_resources();
        if (r.context && !r.retired) sceGxmFinish(r.context);
        sceGxmUnmapMemory(first_bank_);
        first_bank_ = nullptr;
        sceKernelFreeMemBlock(block_);
        block_ = -1;
        renderer_ = nullptr;
#else
        delete[] vertices_;
#endif
    }
    vertices_ = nullptr;
    for (auto& s : slabs_) free_slab(s);
    slabs_.clear(), loaded_.clear(), by_texture_.clear(), draws_.clear(), columns_.clear(), used_.clear();
    std::vector<uint8_t>().swap(timeline_);
    timeline_of_ = nullptr;
    staged_ = {};
    words_.reset();
    staged_columns_.clear();
    view_ = {};
    pending_ = veil_ = false;
    pack_.close();
}

// One plain-colour batch, using the same ten-language face as the emergency HUD.
// The modal replaces the picture only. Retail scenes and focus stay intact.
void stage_settings(ui::UiBatches& out, const MeVitaSettings& panel) {
    if (panel.open) {
        out.vertices.clear();
        out.batches.clear();
    }
    ui::UiBatch batch;
    batch.first = uint32_t(out.vertices.size() / 4);
    auto rect = [&](int x, int y, int w, int h, uint32_t color) {
        for (int i = 0; i != 4; ++i)
            out.vertices.push_back({float(x + (i == 1 || i == 2 ? w : 0)), float(y + (i > 1 ? h : 0)), 0, 0,
                                    {uint8_t(color >> 24), uint8_t(color >> 16), uint8_t(color >> 8), uint8_t(color)}});
        ++batch.quads;
    };
    auto line = [&](int x, int y, const std::u32string& text, int scale, uint32_t color) {
        for (auto c : text) {
            const auto glyph = me_glyph(c);
            for (int r = 0; r < 10; ++r) {
                for (int i = 0; i < 5;) {
                    if (!(glyph[r] & (16 >> i))) { ++i; continue; }
                    const int start = i++;
                    while (i < 5 && (glyph[r] & (16 >> i))) ++i;
                    rect(x + start * scale, y + r * scale, (i - start) * scale, scale, color);
                }
            }
            x += 6 * scale;
        }
    };
    constexpr uint32_t white = 0xffffffff, red = 0xc51e32ff, dark = 0x18202aff;
    if (!panel.open) {
        const int half = int(panel.badge.size()) * 6;
        rect(468 - half, 507, 24 + 2 * half, 28, 0x101821df);
        line(480 - half, 510, panel.badge, 2, white);
        if (panel.notice_seconds > 0.f) {
            const int width = int(panel.notice.size()) * 12;
            rect(468 - width / 2, 475, width + 24, 28, dark);
            line(480 - width / 2, 478, panel.notice, 2, white);
        }
    } else {
        rect(0, 0, 960, 544, 0x101821c0);
        rect(144, 90, 672, 364, white);
        line(180, 118, panel.title, 3, red);
        for (int i = 0; i < 4; ++i) {
            const int y = 179 + i * 53;
            const bool locked = i == 1 && panel.language_locked;
            const auto color = locked ? 0x777777ffu : i == panel.row ? white : dark;
            if (i == panel.row) rect(144, y - 11, 672, 46, locked ? 0xe0e0e0ffu : red);
            line(180, y, panel.labels[i], 2, color);
            if (i < 3) line(780 - 12 * int(panel.values[i].size()), y, panel.values[i], 2, color);
        }
        if (panel.failed) line(180, 401, panel.failure, 2, red);
    }
    out.batches.push_back(batch);
}

void MeUiGxm::stage(const ui::DrawList& list, const View& view) {
    staged_.build(list, view.width, view.height);
    staged_columns_ = list.columns;
    if (me_vita_settings && me_vita_settings->visible) stage_settings(staged_, *me_vita_settings);
    view_ = view;
    pending_ = true;
}

void MeUiGxm::stage(const LoadingWords& words, const View& view) {
    words_ = std::make_shared<const LoadingWords>(words);
    staged_ = {};
    staged_columns_.clear();
    for (const auto& c : words_->letters) {
        const auto* page = &words_->pages[c.page];
        if (staged_.batches.empty() || staged_.batches.back().page != page) {
            ui::UiBatch b;
            b.page = page, b.first = uint32_t(staged_.vertices.size() / 4);
            staged_.batches.push_back(b);
        }
        ++staged_.batches.back().quads;
        uint8_t color[4];
        ui::stored_color(c.color, color);
        for (int i = 0; i < 4; ++i) {
            const bool right = i == 1 || i == 2, low = i > 1;
            staged_.vertices.push_back({c.x + (right ? c.w : 0.f), c.y + (low ? c.h : 0.f), right ? c.u1 : c.u0, low ? c.v1 : c.v0,
                                        {color[0], color[1], color[2], color[3]}});
        }
    }
    view_ = view;
    pending_ = true;
}

void MeUiGxm::free_slab(Slab& s) {
    if (!s.base) return;
#ifdef __vita__
    if (renderer_ && renderer_->pipelined() && !renderer_->me_ui_resources().retired)
        renderer_->wait_previous_frame();
    sceGxmUnmapMemory(s.base);
    sceKernelFreeMemBlock(s.block);
#else
    delete[] s.base;
#endif
    (s.video ? counts_.video_bytes : counts_.main_bytes) -= s.size;
    s = {};
}

bool MeUiGxm::add_slab(uint32_t bytes, bool video) {
    Slab s;
    s.size = up(bytes, kSlab);
    s.video = video;
    if (video && video_limit_ && counts_.video_bytes + s.size > video_limit_) return false;
#ifdef __vita__
    s.block = sceKernelAllocMemBlock("me_ui_pictures", video ? SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW : SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                     s.size, nullptr);
    void* base = nullptr;
    if (s.block < 0) return false;
    if (sceKernelGetMemBlockBase(s.block, &base) < 0 || sceGxmMapMemory(base, s.size, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
        sceKernelFreeMemBlock(s.block);
        return false;
    }
    s.base = static_cast<uint8_t*>(base);
#else
    s.base = new (std::nothrow) uint8_t[s.size];
    if (!s.base) return false;
#endif
    (video ? counts_.video_bytes : counts_.main_bytes) += s.size;
    const auto hole = std::find_if(slabs_.begin(), slabs_.end(), [](const Slab& old) { return !old.base; });
    if (hole == slabs_.end()) slabs_.push_back(s);
    else *hole = s;
    return true;
}

// Gives back the pieces that hold no picture of the list that comes.
bool MeUiGxm::drop_unused() {
    bool any = false;
    for (size_t i = 0; i < slabs_.size(); ++i) {
        if (!slabs_[i].base) continue;
        const auto here = [&](const Loaded& p) { return p.slab == int(i); };
        bool wanted = false;
        for (size_t k = 0; k < loaded_.size(); ++k) wanted |= here(loaded_[k]) && used_[k];
        if (wanted) continue;
        for (auto& p : loaded_)
            if (here(p)) p.slab = -1;
        free_slab(slabs_[i]);
        any = true;
    }
    return any;
}

bool MeUiGxm::place(uint32_t bytes, Room room, int* slab, uint32_t* offset) {
    const auto fit = [&] {
        for (size_t i = 0; i < slabs_.size(); ++i)
            if (auto& s = slabs_[i]; s.base && s.size - s.used >= bytes) {
                *slab = int(i), *offset = s.used;
                s.used += bytes;
                return true;
            }
        return false;
    };
    if (fit()) return true;
    return (add_slab(bytes, true) || (drop_unused() && add_slab(bytes, true)) || (room == Room::Any && add_slab(bytes, false))) && fit();
}

bool MeUiGxm::load(Loaded& p, Room room) {
    const auto& source = pack_[size_t(p.source)];
    int slab = -1;
    uint32_t offset = 0;
    if (!place(source.bytes, room, &slab, &offset)) {
        if (room == Room::Any) p.source = -1;  // no memory at all: it is not asked for again
        return false;
    }
    read_.resize(source.bytes);
    if (!pack_.read(size_t(p.source), read_.data())) return p.source = -1, false;
    ++counts_.reads, counts_.read_bytes += source.bytes;
    std::memcpy(slabs_[size_t(slab)].base + offset, read_.data(), read_.size());
#ifdef __vita__
    if (!describe(source, slabs_[size_t(slab)].base + offset, p.opacity, &p.gxm)) return p.source = -1, false;
#endif
    p.slab = slab, p.offset = offset;
    return true;
}

// The place of a texture in loaded_, read or not.
int MeUiGxm::picture(const ui::UiBatch& batch) { return batch.page ? picture(batch.page, *batch.page) : picture(batch.texture); }
int MeUiGxm::picture(const Object* texture) {
    const int i = picture(texture, texture->path());
    loaded_[size_t(i)].texture = texture;
    return i;
}
int MeUiGxm::picture(const void* key, const std::string& path) {
    const auto [it, fresh] = by_texture_.try_emplace(key, int(loaded_.size()));
    if (fresh) {
        Loaded p;
        p.source = pack_.find(path);
        loaded_.push_back(p);
        used_.push_back(0);
    }
    return it->second;
}

// The texture of the movement is only read here, once per frame and not per pixel, so it never goes to the GPU.
float MeUiGxm::timeline(const Object* texture, float at) {
    if (texture != timeline_of_) {
        timeline_of_ = texture;
        timeline_.clear();
        const int source = texture ? pack_.find(texture->path()) : -1;
        if (source >= 0 && pack_[size_t(source)].format == uint8_t(TextureFormat::G8)) {
            const auto& p = pack_[size_t(source)];
            std::vector<uint8_t> data(p.bytes), rgba;
            if (pack_.read(size_t(source), data.data()) && ui::picture_rows(p, data.data(), &rgba, nullptr)) {
                ++counts_.reads, counts_.read_bytes += p.bytes;
                timeline_width_ = p.width, timeline_height_ = p.height;
                timeline_.resize(size_t(p.width) * p.height);
                for (size_t i = 0; i < timeline_.size(); ++i) timeline_[i] = rgba[4 * i + 1];
            }
        }
    }
    if (timeline_.empty()) return .5f;  // no movement
    const auto wrap = [](int v, int n) { return (v % n + n) % n; };
    const float x = at * float(timeline_width_) - .5f, y = at * float(timeline_height_) - .5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    float out = 0;
    for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i)
            out += float(timeline_[size_t(wrap(y0 + j, timeline_height_) * timeline_width_ + wrap(x0 + i, timeline_width_))]) / 255.f *
                   (i ? fx : 1.f - fx) * (j ? fy : 1.f - fy);
    return out;
}

bool MeUiGxm::flush() {
    if (!vertices_) return false;
    if (!pending_) return true;
#ifdef __vita__
    if (renderer_->pipelined()) vertices_ = vertices_ == first_bank_ ? first_bank_ + 4 * kQuads : first_bank_;
    else if (!renderer_->me_ui_resources().retired) return false;
#endif
    pending_ = false;
    veil_ = view_.veil, fade_ = view_.fade;
    draws_.clear(), pending_draws_.clear(), columns_.clear();
    counts_.draws = counts_.quads = counts_.left_out = 0;
    std::fill(used_.begin(), used_.end(), uint8_t(0));

    // Every picture of the list is named first, so that none of them is given back for another one.
    for (const auto& b : staged_.batches) {
        Draw d;
        d.first = b.first, d.quads = b.quads;
        if (b.column >= 0) {
            if (size_t(b.column) >= staged_columns_.size()) continue;
            const auto masks = ui::column_textures(b.texture);
            const auto frame = ui::column_frame(staged_columns_[size_t(b.column)], view_.seconds);
            Column c;
            c.uniforms = ui::column_uniforms(frame, ui::column_move(frame, timeline(masks.timeline, frame.timeline)));
            c.uniforms.field[3] = fade_;
            int i = 0;
            for (const auto* mask : {masks.left, masks.right, masks.shadow}) {
                if (mask) used_[size_t(c.masks[i] = picture(mask))] = 1;
                ++i;
            }
            d.column = int(columns_.size()), d.picture = c.masks[0];
            columns_.push_back(c);
        } else if (b.texture || b.page) {
            d.picture = picture(b);
            used_[size_t(d.picture)] = 1;
            loaded_[size_t(d.picture)].opacity |= b.opacity;
        }
        pending_draws_.push_back(d);
    }
    const auto load_all = [&](Room room) {
        bool all = true;
        for (size_t i = 0; i < loaded_.size(); ++i)
            if (auto& p = loaded_[i]; used_[i] && p.slab < 0 && p.source >= 0) all &= load(p, room);
        return all;
    };
    if (!load_all(Room::Video)) {
        // The pages before left a wanted picture here and there. They go back in from the start, one against the other, and
        // only what is really too much for the video memory goes to the main one.
        for (auto& s : slabs_) free_slab(s);
        for (auto& p : loaded_) p.slab = -1;
        load_all(Room::Any);
    }
    std::vector<uint8_t>().swap(read_);

    // The stream, without what has no place in it or no picture.
    const auto there = [&](int i) { return i >= 0 && loaded_[size_t(i)].slab >= 0; };
    size_t at = 0;
    for (auto d : pending_draws_) {
        bool good = d.picture < 0 && d.column < 0;
        if (d.column >= 0) {
            const auto& m = columns_[size_t(d.column)].masks;
            good = there(m[0]) && there(m[1]) && there(m[2]);
        } else if (d.picture >= 0) {
            good = there(d.picture);
        }
        const uint32_t kept = good ? uint32_t(std::min<size_t>(d.quads, kQuads - at)) : 0;
        counts_.left_out += d.quads - kept;
        std::copy_n(staged_.vertices.data() + size_t(d.first) * 4, size_t(kept) * 4, vertices_ + at * 4);
        for (uint32_t done = 0; done < kept;) {
            Draw part = d;
            part.first = uint32_t(at) + done;
            part.quads = std::min(kept - done, uint32_t(kDrawQuads));
            done += part.quads;
            draws_.push_back(part);
        }
        at += kept;
    }
    counts_.draws = draws_.size() + (veil_ ? 1 : 0), counts_.quads = at;
    return true;
}

#ifdef __vita__
int MeUiGxm::draw_frame(const Renderer& renderer) const {
    if (!vertices_ || renderer_ != &renderer) return 0;
    const auto r = renderer.me_ui_resources();
    auto* ctx = r.context;
    sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(ctx, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    int draws = veil_ && renderer.draw_me_ui_veil() ? 1 : 0;
    if (draws_.empty() || !(fade_ > 0.f)) return draws;
    sceGxmSetVertexProgram(ctx, r.vertex);
    // The position is read as three floats, the third one being the first of the texture: this line of the matrix drops it.
    const float ortho[16] = {2.f / 960, 0, 0, 0, 0, -2.f / 544, 0, 0, 0, 0, 0, 0, -1, 1, 0, 1};
    const float white[4] = {1, 1, 1, fade_}, never = -1.f, none = 0.f;
    void* to = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(ctx, &to) < 0 || !to || sceGxmSetUniformDataF(to, r.wvp, 0, 16, ortho) < 0 ||
        (r.emission && sceGxmSetUniformDataF(to, r.emission, 0, 1, &none) < 0)) return draws;
    int program = -1;  // 0 pictures, 1 columns
    const SceGxmTexture* bound = nullptr;
    for (const auto& d : draws_) {
        const bool column = d.column >= 0;
        if (column && !r.column) continue;  // its program is not in this build
        if (program != int(column)) {
            program = int(column), bound = nullptr;
            sceGxmSetFragmentProgram(ctx, column ? r.column : r.pictures);
            if (!column && (sceGxmReserveFragmentDefaultUniformBuffer(ctx, &to) < 0 || !to ||
                            sceGxmSetUniformDataF(to, r.tint, 0, 4, white) < 0 || (r.cutoff && sceGxmSetUniformDataF(to, r.cutoff, 0, 1, &never) < 0))) break;
        }
        if (column) {
            const auto& c = columns_[size_t(d.column)];
            const float* values[4] = {c.uniforms.edges, c.uniforms.field, c.uniforms.select, c.uniforms.stick};
            bool good = sceGxmReserveFragmentDefaultUniformBuffer(ctx, &to) >= 0 && to;
            for (int i = 0; good && i < 4; ++i) good = sceGxmSetUniformDataF(to, r.column_values[i], 0, 4, values[i]) >= 0;
            for (int i = 0; good && i < 3; ++i)
                good = sceGxmSetFragmentTexture(ctx, r.column_units[i], &loaded_[size_t(c.masks[i])].gxm) >= 0;
            if (!good) break;
        } else {
            const auto* texture = d.picture >= 0 ? &loaded_[size_t(d.picture)].gxm : r.white;
            if (texture != bound && sceGxmSetFragmentTexture(ctx, r.unit, texture) < 0) break;
            bound = texture;
        }
        if (sceGxmSetVertexStream(ctx, 0, vertices_ + size_t(d.first) * 4) < 0 ||
            sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, r.indices, d.quads * 6) < 0) break;
        ++draws;
    }
    return draws;
}
#endif

}  // namespace amr::vita
