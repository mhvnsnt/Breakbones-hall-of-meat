#include "vita/me_hud_gxm.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

#include "core/mesh.h"
#include "core/vfs.h"

#ifdef __vita__
#include "core/gxm_swizzle.h"
#include "core/vita_paths.h"
#include "vita/gpu_small.h"
#include "vita/pre_pool.h"
#include "vita/render.h"
#endif

namespace amr::vita {
namespace {

std::string join_ui_file(const std::string& directory, const std::string& file) {
    if (directory.empty() || directory.back() == '/') return directory + file;
    return directory + "/" + file;
}

}  // namespace

#ifdef __vita__
struct MeHudGxmResources {
    SceGxmContext* context;
    const SceGxmVertexProgram* vertex;
    const SceGxmFragmentProgram* blend;
    const SceGxmProgramParameter *wvp, *tint, *cutoff;
    const SceGxmTexture* white;
    const uint16_t* indices;
    unsigned unit;
    bool retired;
};

MeHudGxmResources Renderer::me_hud_resources() const {
    const bool open = open_ui && hsr_[0].patched[1];
    return {context_, vertex_program_, open ? hsr_[0].patched[1] : fragment_blend_, wvp_param_, open ? hsr_[0].tint : tint_param_,
            open ? nullptr : alpha_param_,
            &white_texture_, ui_indices_, texture_unit_, finished_frames_ == frame_index_};
}

namespace {

constexpr uint32_t align_up(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

SceGxmTextureFormat hud_vtex_format(uint8_t format, bool* known) {
    *known = true;
    switch (format) {
    case 1: return SCE_GXM_TEXTURE_FORMAT_UBC1;
    case 2: return SCE_GXM_TEXTURE_FORMAT_UBC2;
    case 3: return SCE_GXM_TEXTURE_FORMAT_UBC3;
    // me_cook_ui and decode_texture_mip store both A8R8G8B8 (4) and PC B8G8R8A8 (5)
    // in little-endian memory order [B, G, R, A] (byte 3 = alpha), which is
    // GXM's SCE_GXM_TEXTURE_FORMAT_A8R8G8B8 == SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB.
    case 4: return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB;
    case 5: return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB;
    case 6: return SCE_GXM_TEXTURE_FORMAT_L8;
    default:
        *known = false;
        return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR;
    }
}

bool upload_ui_base(const TextureMip& mip, uint8_t container_format, void* dst,
                    size_t dst_size, SceGxmTexture* out, std::string* error) {
    if (!dst || !out || mip.data.empty()) {
        if (error) *error = "empty UI texture";
        return false;
    }
    bool known = false;
    const SceGxmTextureFormat format = hud_vtex_format(container_format, &known);
    if (!known) {
        if (error) *error = "unsupported UI texture format";
        return false;
    }
    const bool compressed = container_format >= 1 && container_format <= 3;
    const uint32_t element_bytes = container_format == 1 ? 8u : 16u;
    const uint32_t block_w = unsigned((mip.width + 3) / 4);
    const uint32_t block_h = unsigned((mip.height + 3) / 4);
    const bool swizzle = compressed && gxm_pot_size(block_w) && gxm_pot_size(block_h);
    if (compressed && !swizzle) {
        if (error) *error = "compressed UI texture dimensions are not powers of two";
        return false;
    }
    std::vector<uint8_t> swizzled;
    const uint8_t* upload = mip.data.data();
    size_t upload_bytes = mip.data.size();
    if (swizzle) {
        if (!gxm_swizzle_mip(mip.data.data(), mip.data.size(), block_w, block_h,
                             element_bytes, &swizzled, error))
            return false;
        upload = swizzled.data();
        upload_bytes = swizzled.size();
    }
    if (upload_bytes > dst_size) {
        if (error) *error = "UI texture arena slot is too small";
        return false;
    }
    std::memcpy(dst, upload, upload_bytes);
    const int rc = swizzle
        ? sceGxmTextureInitSwizzled(out, dst, format, unsigned(mip.width), unsigned(mip.height), 1)
        : sceGxmTextureInitLinear(out, dst, format, unsigned(mip.width), unsigned(mip.height), 1);
    if (rc < 0) {
        if (error) *error = "sceGxmTextureInit failed for a UI texture";
        return false;
    }
    sceGxmTextureSetMinFilter(out, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMagFilter(out, SCE_GXM_TEXTURE_FILTER_LINEAR);
    sceGxmTextureSetMipFilter(out, SCE_GXM_TEXTURE_MIP_FILTER_DISABLED);
    sceGxmTextureSetUAddrMode(out, SCE_GXM_TEXTURE_ADDR_CLAMP);
    sceGxmTextureSetVAddrMode(out, SCE_GXM_TEXTURE_ADDR_CLAMP);
    return true;
}

}  // namespace

bool MeHudGxm::init(const Renderer& renderer, bool streamed) {
    if (vertices_) return renderer_ == &renderer;
    const auto r = renderer.me_hud_resources();
    if (!r.context || !r.vertex || !r.blend || !r.indices || !r.wvp || !r.tint || !r.cutoff)
        return false;
    const size_t banks = ((max_quads * 4 * sizeof(SceneVertex) + 4095) & ~size_t(4095))
                         * PipelineSerial::banks(renderer.pipelined());
    const auto allocate = [&](bool with_pages) {
        const size_t bytes = banks + (with_pages ? HudPages::capacity : 0);
        const int uid = sceKernelAllocMemBlock("me_hud", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                               bytes, nullptr);
        if (uid < 0) return false;
        void* base = nullptr;
        if (sceKernelGetMemBlockBase(uid, &base) < 0 ||
            sceGxmMapMemory(base, bytes, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
            sceKernelFreeMemBlock(uid);
            return false;
        }
        block_ = uid;
        first_bank_ = vertices_ = static_cast<SceneVertex*>(base);
        pages_ = with_pages ? static_cast<uint8_t*>(base) + banks : nullptr;
        return true;
    };
    // A fragmented USER bank can still take the original vertex-only block.
    if (!(streamed && allocate(true)) && !allocate(false)) return false;
    renderer_ = &renderer;
#else
bool MeHudGxm::init() {
    if (vertices_) return true;
    vertices_ = new (std::nothrow) SceneVertex[max_quads * 4];
    if (!vertices_) return false;
#endif
    try {
        spans_.reserve(max_quads);
        sprites_.reserve(max_quads);
    } catch (const std::bad_alloc&) {
        shutdown();
        return false;
    }
#ifdef __vita__
    // The cooked directory is optional. Failure is deliberately quiet here:
    // the legacy span renderer remains the complete fallback on a card that
    // predates the retail UI pack.
    load_ui_pack(AMR_VITA_DATA_ROOT "/ui");
#endif
    return true;
}

bool MeHudGxm::sync(const MeHud& hud) {
    stage(hud);
    return flush();
}

void MeHudGxm::stage(const MeHud& hud) {
    const auto& s = hud.state();
    const auto& d = displayed_;
    const bool spin_same = (!s.save_toast_ms && !s.loading) ||
        std::fabs(s.save_spin_deg - d.save_spin_deg) < 0.20f;
    if (displayed_valid_ && s.menu == d.menu && s.selection == d.selection &&
        s.reticle == d.reticle && s.language == d.language && s.title == d.title &&
        s.items == d.items && s.prompt == d.prompt && s.subtitle == d.subtitle &&
        s.objective == d.objective && s.checkpoint == d.checkpoint &&
        (s.save_toast_ms != 0) == (d.save_toast_ms != 0) && s.save_failed == d.save_failed && s.loading == d.loading &&
        s.health_ratio == d.health_ratio && s.hit_flash == d.hit_flash &&
        s.death_fade == d.death_fade && s.dying == d.dying &&
        s.disarm_window == d.disarm_window && s.fade == d.fade && s.covered == d.covered &&
        s.reaction_ratio == d.reaction_ratio && s.enemy_targeted == d.enemy_targeted &&
        spin_same && s.chapter_id == d.chapter_id && s.popup == d.popup && s.mark == d.mark) return;

    pending_textured_ = false;
    if (ui_pack_loaded_ && hud.draw_textured(ui_pack_, sprites_)) {
        pending_textured_ = true;
    } else {
        hud.draw(spans_);
    }
    displayed_ = s;
    pending_ = true;
    displayed_valid_ = true;
}

bool MeHudGxm::flush() {
    if (!pending_) return displayed_valid_;
    const bool ok = pending_textured_ ? update_textured(sprites_.data(), sprites_.size())
                                      : update(spans_.data(), spans_.size());
    displayed_valid_ = ok;
    return ok;
}

bool MeHudGxm::update(const MeHud& hud) {
    if (!vertices_) return false;
    // MeHud owns UTF-8 decoding and uses temporary strings. Never run that
    // work inside the GXM display pass, or for a timer-only change.
    if (ui_pack_loaded_ && hud.draw_textured(ui_pack_, sprites_))
        return update_textured(sprites_.data(), sprites_.size());
    hud.draw(spans_);
    return update(spans_.data(), spans_.size());
}

bool MeHudGxm::update(const MeHudRect* rects, size_t count) {
    displayed_valid_ = false;
    pending_ = false;
    pending_textured_ = false;
    if (!vertices_ || (!rects && count)) return false;
#ifdef __vita__
    // A cached HUD can span either parity. Only an actual upload changes banks.
    if (renderer_->pipelined()) vertices_ = vertices_ == first_bank_ ? first_bank_ + 4 * max_quads : first_bank_;
    else if (!renderer_->me_hud_resources().retired) return false;
#endif
    count_ = 0;
    if (count > max_quads) return false;
    size_t quads = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& r = rects[i];
        const float x0 = std::max(0, int(r.x)), y0 = std::max(0, int(r.y));
        const float x1 = std::min(960, r.x + r.w), y1 = std::min(544, r.y + r.h);
        const uint32_t c = r.rgba;
        if (x1 <= x0 || y1 <= y0 || !(c & 255)) continue;
        if (!count_ || batches_[count_ - 1].rgba != c || batches_[count_ - 1].quads == batch_quads ||
            batches_[count_ - 1].texture_id != 0xffff) {
            if (count_ == batches_.size()) {
                count_ = 0;  // Never display a partial list on overflow.
                return false;
            }
            batches_[count_++] = {quads, 0, c, {(c >> 24) / 255.f, ((c >> 16) & 255) / 255.f,
                                                ((c >> 8) & 255) / 255.f, (c & 255) / 255.f},
                                  0xffff};
        }
        SceneVertex* q = vertices_ + 4 * quads++;
        q[0] = {x0, y0};
        q[1] = {x1, y0};
        q[2] = {x1, y1};
        q[3] = {x0, y1};
        ++batches_[count_ - 1].quads;
    }
    return true;
}

bool MeHudGxm::update_textured(const MeHudSprite* sprites, size_t count) {
    displayed_valid_ = false;
    pending_ = false;
    pending_textured_ = false;
    if (!vertices_ || (!sprites && count)) return false;
#ifdef __vita__
    // A cached HUD can span either parity. Only an actual upload changes banks.
    if (renderer_->pipelined()) vertices_ = vertices_ == first_bank_ ? first_bank_ + 4 * max_quads : first_bank_;
    else if (!renderer_->me_hud_resources().retired) return false;
#endif
    count_ = 0;
    if (count > max_quads) return false;
    size_t quads = 0;
    for (size_t i = 0; i < count; ++i) {
        const MeHudSprite& s = sprites[i];
        const uint32_t c = s.rgba;
        if (!(c & 255) || s.w <= 0 || s.h <= 0) continue;
        float x0 = s.x, y0 = s.y, x1 = s.x + s.w, y1 = s.y + s.h;
        float u0 = s.u0, v0 = s.v0, u1 = s.u1, v1 = s.v1;
        const float du = u1 - u0, dv = v1 - v0;
        if (x0 < 0) {
            u0 += (0.0f - x0) / s.w * du;
            x0 = 0;
        }
        if (y0 < 0) {
            v0 += (0.0f - y0) / s.h * dv;
            y0 = 0;
        }
        if (x1 > 960) {
            u1 -= (x1 - 960.0f) / s.w * du;
            x1 = 960;
        }
        if (y1 > 544) {
            v1 -= (y1 - 544.0f) / s.h * dv;
            y1 = 544;
        }
        if (x1 <= x0 || y1 <= y0 || u1 <= u0 || v1 <= v0) continue;
        if (!count_ || batches_[count_ - 1].rgba != c ||
            batches_[count_ - 1].texture_id != s.texture_id ||
            batches_[count_ - 1].quads == batch_quads) {
            if (count_ == batches_.size()) {
                count_ = 0;
                return false;
            }
            batches_[count_++] = {quads, 0, c, {(c >> 24) / 255.f, ((c >> 16) & 255) / 255.f,
                                                ((c >> 8) & 255) / 255.f, (c & 255) / 255.f},
                                  s.texture_id};
        }

        float px[4] = {x0, x1, x1, x0};
        float py[4] = {y0, y0, y1, y1};
        if (s.rotation_deg != 0.0f) {
            const float cx = x0 + (x1 - x0) * s.pivot_x;
            const float cy = y0 + (y1 - y0) * s.pivot_y;
            const float radians = s.rotation_deg * 0.01745329251994329577f;
            const float sn = std::sin(radians), cs = std::cos(radians);
            for (int corner = 0; corner < 4; ++corner) {
                const float dx = px[corner] - cx, dy = py[corner] - cy;
                const float rx = cx + dx * cs - dy * sn;
                const float ry = cy + dx * sn + dy * cs;
                px[corner] = rx;
                py[corner] = ry;
            }
        }
        // Each clipped UV endpoint belongs to two corners, even after rotation.
        const uint16_t left = float_to_half(u0), right = float_to_half(u1);
        const uint16_t top = float_to_half(v0), bottom = float_to_half(v1);
        SceneVertex* q = vertices_ + 4 * quads++;
        q[0] = {px[0], py[0], 0, left, top};
        q[1] = {px[1], py[1], 0, right, top};
        q[2] = {px[2], py[2], 0, right, bottom};
        q[3] = {px[3], py[3], 0, left, bottom};
        ++batches_[count_ - 1].quads;
    }
    return true;
}

void MeHudGxm::unload_ui_pack() {
#ifdef __vita__
    if (ui_block_ >= 0) {
        if (renderer_) {
            const auto r = renderer_->me_hud_resources();
            if (r.context && !r.retired) sceGxmFinish(r.context);
        }
        sceGxmUnmapMemory(ui_base_);
        sceKernelFreeMemBlock(ui_block_);
        ui_block_ = -1;
        ui_base_ = nullptr;
        ui_block_bytes_ = 0;
    }
    ui_textures_.clear();
    ui_texture_valid_.clear();
#endif
    ui_pack_.clear();
    ui_pack_loaded_ = false;
    ui_error_.clear();
}

// MEUI1 already names the format and the dimensions of mip zero. Read
// VTX1 once, validate its table against that reservation and keep just mip zero.
bool MeHudGxm::read_ui_base(const std::string& directory, const MeUiTextureDesc& desc,
                            TextureMip& mip, std::string& error) {
    auto file = vfs::File::open(join_ui_file(directory, desc.file), &error);
    if (!file) return false;
    error = "invalid UI texture";
    if (file->size() != desc.file_bytes || desc.file_bytes < 40 || desc.file_bytes > 32u * 1024 * 1024) return false;
    std::vector<uint8_t> bytes(desc.file_bytes);
    if (file->read(bytes.data(), bytes.size()) != bytes.size() || std::memcmp(bytes.data(), "VTX1", 4)) return false;
    Reader r(bytes.data(), bytes.size(), false);
    r.skip(4);
    if (r.u16() != 1 || r.u8() != desc.container_format) return false;
    r.skip(5);
    const auto levels = r.u16(), name = r.u16();
    if (!levels || levels > 64) return false;
    r.seek(24 + name);
    size_t end = r.pos() + levels * 16;
    uint32_t first = 0, count = 0;
    for (unsigned i = 0; i < levels; ++i) {
        const auto offset = r.u32(), n = r.u32();
        const auto w = r.u16(), h = r.u16();
        r.skip(4);
        if (!r.ok() || offset < end || offset % 16 || offset > bytes.size() || n > bytes.size() - offset ||
            !n || n != vita_texture_level_bytes(desc.container_format, w, h)) return false;
        end = offset + n;
        if (!i) {
            if (w != desc.width || h != desc.height) return false;
            first = offset;
            count = n;
        }
    }
    mip.width = desc.width;
    mip.height = desc.height;
    std::memmove(bytes.data(), bytes.data() + first, count);
    bytes.resize(count);
    mip.data = std::move(bytes);
    error.clear();
    return true;
}

bool MeHudGxm::load_ui_pack(const std::string& directory) {
    unload_ui_pack();
    MeUiPack candidate;
    std::string error;
    if (!candidate.load(join_ui_file(directory, "me_ui.pak"), &error)) {
        ui_error_ = error;
        return false;
    }
#ifndef __vita__
    ui_pack_ = std::move(candidate);
    ui_pack_loaded_ = true;
    return true;
#else
    if (!renderer_) {
        ui_error_ = "UI pack requires an initialized Vita renderer";
        return false;
    }
    uint16_t texture_count = 0;
    for (const auto& desc : candidate.textures()) texture_count = std::max(texture_count, uint16_t(desc.id + 1));
    if (!texture_count) {
        ui_error_ = "MEUI1 has no textures";
        return false;
    }

    size_t total = 16;
    HudPages pages;
    constexpr size_t limit = 32u * 1024 * 1024;  // bound the whole pack before splitting
    for (const auto& desc : candidate.textures()) {
        const auto size = vita_texture_level_bytes(desc.container_format, desc.width, desc.height);
        if (!size || size > limit - total) {
            ui_error_ = desc.file + ": bad UI texture reservation";
            return false;
        }
        total += align_up(uint32_t(size), 16);
        if (pages_) pages.take(size);
    }

    total -= pages.used;
    const auto map_ui = [&](auto type, uint32_t bytes) {
        const int uid = sceKernelAllocMemBlock("me_hud_ui", type, bytes, nullptr);
        if (uid < 0) return false;
        void* base = nullptr;
        if (sceKernelGetMemBlockBase(uid, &base) < 0 ||
            sceGxmMapMemory(base, bytes, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
            sceKernelFreeMemBlock(uid);
            return false;
        }
        ui_block_ = uid;
        ui_base_ = base;
        ui_block_bytes_ = bytes;
        return true;
    };
    const auto user = HudPages::user_bytes(total, pages_ != nullptr);
    if (!(user && map_ui(SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, user)) &&
        !map_ui(SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, align_up(uint32_t(total), HudPages::page))) {
        ui_error_ = "cannot allocate or map the UI textures";
        return false;
    }
    ui_textures_.resize(texture_count);
    ui_texture_valid_.assign(texture_count, 0);

    uint8_t* cursor = static_cast<uint8_t*>(ui_base_);
    uint8_t* const end = cursor + total;
    pages = {};
    for (const auto& desc : candidate.textures()) {
        TextureMip mip;
        const size_t size = vita_texture_level_bytes(desc.container_format, desc.width, desc.height);
        const size_t offset = pages.used;
        const bool shared = pages_ && pages.take(size);
        auto* dst = shared ? pages_ + offset : cursor;
        if (!read_ui_base(directory, desc, mip, error) ||
            !upload_ui_base(mip, desc.container_format, dst, shared ? size : size_t(end - cursor),
                            &ui_textures_[desc.id], &error)) {
            ui_error_ = desc.file + ": " + error;
            const std::string kept = ui_error_;
            unload_ui_pack();
            ui_error_ = kept;
            return false;
        }
        ui_texture_valid_[desc.id] = 1;
        if (!shared) cursor += align_up(uint32_t(size), 16);
    }
    ui_pack_ = std::move(candidate);
    ui_pack_loaded_ = true;
    ui_error_.clear();
    return true;
#endif
}

#ifdef __vita__
int MeHudGxm::draw_frame(const Renderer& renderer) const {
    if (!count_ || renderer_ != &renderer) return 0;
    const auto r = renderer.me_hud_resources();
    auto* ctx = r.context;
    const float ortho[16] = {2.f/960, 0, 0, 0, 0, -2.f/544, 0, 0,
                             0, 0, 1, 0, -1, 1, 0, 1};
    sceGxmSetVertexProgram(ctx, r.vertex);
    sceGxmSetFragmentProgram(ctx, r.blend);
    sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(ctx, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    void* uniforms = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(ctx, &uniforms) < 0 || !uniforms ||
        sceGxmSetUniformDataF(uniforms, r.wvp, 0, 16, ortho) < 0) return 0;

    const float cutoff = -1.f;
    int draws = 0;
    for (size_t i = 0; i < count_; ++i) {
        const auto& b = batches_[i];
        const SceGxmTexture* texture = r.white;
        if (ui_pack_loaded_ && b.texture_id != 0xffff && b.texture_id < ui_texture_valid_.size() &&
            ui_texture_valid_[b.texture_id])
            texture = &ui_textures_[b.texture_id];
        if (sceGxmSetFragmentTexture(ctx, r.unit, texture) < 0 ||
            sceGxmReserveFragmentDefaultUniformBuffer(ctx, &uniforms) < 0 || !uniforms ||
            sceGxmSetUniformDataF(uniforms, r.tint, 0, 4, b.tint.data()) < 0 ||
            (r.cutoff && sceGxmSetUniformDataF(uniforms, r.cutoff, 0, 1, &cutoff) < 0) ||
            sceGxmSetVertexStream(ctx, 0, vertices_ + b.first_quad * 4) < 0 ||
            sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                       r.indices, unsigned(b.quads * 6)) < 0) break;
        ++draws;
    }
    return draws;
}
#endif

void MeHudGxm::shutdown() {
    unload_ui_pack();
    displayed_valid_ = false;
    pending_ = false;
    pending_textured_ = false;
    if (!vertices_) return;
#ifdef __vita__
    const auto r = renderer_->me_hud_resources();
    if (r.context && !r.retired) sceGxmFinish(r.context);
    sceGxmUnmapMemory(first_bank_);
    first_bank_ = nullptr;
    pages_ = nullptr;
    sceKernelFreeMemBlock(block_);
    renderer_ = nullptr;
    block_ = -1;
#else
    delete[] vertices_;
#endif
    vertices_ = nullptr;
    count_ = 0;
    std::vector<MeHudRect>().swap(spans_);
    std::vector<MeHudSprite>().swap(sprites_);
}

}  // namespace amr::vita
