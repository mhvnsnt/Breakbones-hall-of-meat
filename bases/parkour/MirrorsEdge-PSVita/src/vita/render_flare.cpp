#include "core/vfs.h"
// The flares of the lens on the screen: flare_picture.h says where and how bright. lens_flares.flag only.
#ifdef ME_VITA
#include <psp2/gxm.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/vita_paths.h"
#include "vita/render.h"

namespace amr { namespace vita {
namespace {
constexpr int cores = 4;  // of the GPU: each counts its own pixels
constexpr size_t vertex_bytes = (FlarePicture::most_vertices + FlarePicture::most_flares * 8) * sizeof(FlarePicture::Vertex);
constexpr size_t index_bytes = (FlarePicture::most_indices + FlarePicture::most_flares * 36) * sizeof(uint16_t);
constexpr size_t count_bytes = FlarePicture::most_flares * sizeof(uint32_t);
constexpr size_t align(size_t n) { return (n + 255) & ~size_t(255); }
constexpr size_t slot_bytes = align(vertex_bytes) + align(index_bytes) + align(count_bytes * cores);

bool read_flares(FlareFile& out) {
    std::FILE* file = amr::vfs::open_stdio(AMR_VITA_DATA_ROOT "/ui/flares.fx");
    if (!file) return false;
    std::vector<uint8_t> data;
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    if (size > 0 && size < 8 << 20) data.resize(size_t(size));
    data.resize(std::fread(data.data(), 1, data.size(), file));
    std::fclose(file);
    return out.read(data);
}
}  // namespace

bool Renderer::create_flares(LogFn log) {
    const bool ready = [&] {
        if (!read_flares(flares_.file)) {
            if (log) log("render: no lens flares, ui/flares.fx is missing or not whole");
            return false;
        }
        size_t bytes = 0;
        flares_.picture.vertices.reserve(FlarePicture::most_vertices);
        flares_.picture.indices.reserve(FlarePicture::most_indices);
        flares_.picture.batches.reserve(FlarePicture::most_vertices / 4);
        flares_.seen.reserve(FlarePicture::most_flares);
        for (auto& slot : flares_.slots) slot.owners.reserve(FlarePicture::most_flares);
        for (const auto& i : flares_.file.images) bytes += align(i.blocks.size() + size_t(i.levels) * 16);
        if (!alloc_block(&flares_.pictures, bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "me_flares", log) ||
            !alloc_block(&flares_.ring, slot_bytes * 2, SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE, "me_flare_ring", log)) return false;
        std::memset(flares_.ring.base, 0, flares_.ring.size);
        auto* to = static_cast<uint8_t*>(flares_.pictures.base);
        for (auto& image : flares_.file.images) {
            TextureData data;
            VitaTextureChain chain;
            chain.format = 1;  // DXT1
            const uint8_t* from = image.blocks.data();
            for (int i = 0; i < image.levels; ++i) {
                const int side = std::max(image.side >> i, 4);
                TextureMip mip;
                mip.width = mip.height = side;
                mip.data.assign(from, from + side * side / 2);
                from += mip.data.size();
                VitaTextureLevel level{};
                level.bytes = uint32_t(mip.data.size());
                chain.levels.push_back(level);
                data.mips.push_back(std::move(mip));
            }
            const size_t room = align(image.blocks.size() + size_t(image.levels) * 16);
            Texture texture;
            if (!upload_texture_chain(data, chain, to, room, nullptr, &texture, "flare", log)) return false;
            sceGxmTextureSetUAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            flares_.textures.push_back(texture.gxm);
            to += room;
            std::vector<uint8_t>().swap(image.blocks);
        }

        if (!load_program("tex_flare_v", "app0:shaders", true, &flares_.vertex, log)) return false;
        const struct { const char* name; unsigned offset; uint8_t count; } inputs[3] = {{"aPosition", 0, 3}, {"aTexcoord", 12, 4}, {"aLight", 28, 4}};
        SceGxmVertexAttribute a[3]{};
        for (int i = 0; i < 3; ++i) {
            const auto* p = sceGxmProgramFindParameterByName(flares_.vertex.gxm, inputs[i].name);
            if (!p) return false;
            a[i].offset = uint16_t(inputs[i].offset);
            a[i].format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
            a[i].componentCount = inputs[i].count;
            a[i].regIndex = sceGxmProgramParameterGetResourceIndex(p);
        }
        SceGxmVertexStream stream{};
        static_assert(sizeof(FlarePicture::Vertex) == 44, "the inputs above");
        stream.stride = sizeof(FlarePicture::Vertex);
        stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        flares_.wvp = sceGxmProgramFindParameterByName(flares_.vertex.gxm, "wvp");
        if (!flares_.wvp || sceGxmShaderPatcherCreateVertexProgram(patcher_, flares_.vertex.id, a, 3, &stream, 1, &flares_.vs) < 0) return false;
        static const char* const names[2] = {"tex_flare_f", "tex_flare_two_f"};
        static const char* const samplers[2] = {"tex", "other"};
        for (int i = 0; i < 2; ++i) {
            if (!load_program(names[i], "app0:shaders", false, &flares_.fragment[i], log)) return false;
            for (int k = 0; k <= i; ++k) {
                const auto* p = sceGxmProgramFindParameterByName(flares_.fragment[i].gxm, samplers[k]);
                if (!p) return false;
                flares_.unit[i][k] = sceGxmProgramParameterGetResourceIndex(p);
            }
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, flares_.fragment[i].id, SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED,
                                                         SCE_GXM_MULTISAMPLE_NONE, nullptr, flares_.vertex.gxm, &flares_.fs[i]) < 0) return false;
        }
        return true;
    }();
    if (!ready) release_flares();
    else if (log) {
        char line[96];
        std::snprintf(line, sizeof line, "render: lens flares on, %u kinds, %u KB of pictures", unsigned(flares_.file.looks.size()),
                      unsigned(flares_.pictures.size / 1024));
        log(line);
    }
    return ready;
}

void Renderer::release_flares() {
    if (flares_.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, flares_.vs);
    for (auto* fs : flares_.fs) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fs);
    for (auto* program : {&flares_.vertex, &flares_.fragment[0], &flares_.fragment[1]}) {
        if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
        std::free(program->data);
    }
    free_block(&flares_.pictures);
    free_block(&flares_.ring);
    flares_ = {};
}

void Renderer::set_flares(const std::vector<MeFlare>& flares) {
    if (flares_.vs) flares_.now = flares;
}

// Before the scene begins. What was counted in a finished frame gives the strength; the new boxes are counted in this one.
void Renderer::prepare_flares(const Camera& camera, double seconds) {
    auto& f = flares_;
    f.picture.clear();
    f.picture.split_veils = uber_.key != 0;
    f.used = nullptr;
    if (!f.vs) return;
    for (int k = 0; k < 2; ++k) {
        // The older one first.
        auto& slot = f.slots[(frame_index_ + unsigned(k)) & 1];
        if (!slot.serial || slot.serial > finished_frames_) continue;
        const auto* counts = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(f.ring.base) + slot_bytes * size_t(&slot - f.slots) +
                                                               align(vertex_bytes) + align(index_bytes));
        f.seen.clear();
        for (size_t i = 0; i < slot.owners.size(); ++i) {
            uint32_t pixels = 0;
            for (int core = 0; core < cores; ++core) pixels += counts[size_t(core) * FlarePicture::most_flares + i];
            f.seen.push_back({slot.owners[i], float(pixels) / float(scene_target_ ? scene_width_ * scene_height_ : width_ * height_)});
        }
        slot.serial = 0;
    }
    if (f.now.empty()) return void(f.seen.clear());
    auto& slot = f.slots[frame_index_ & 1];
    if (slot.serial) return;  // the GPU still has it: a frame without flares
    const FlareView view(camera, float(width_) / float(height_));
    auto* base = static_cast<uint8_t*>(f.ring.base) + slot_bytes * (frame_index_ & 1);
    auto* corners = reinterpret_cast<FlarePicture::Vertex*>(base) + FlarePicture::most_vertices;
    auto* sides = reinterpret_cast<uint16_t*>(base + align(vertex_bytes)) + FlarePicture::most_indices;
    slot.owners.clear();
    // The largest to the eye first: they are the ones that stay when there are too many.
    const auto large = [&](const MeFlare& a) {
        const auto* look = f.file.find(a.look);
        const float x = a.at.x - view.eye.x, y = a.at.y - view.eye.y, z = a.at.z - view.eye.z;
        return look ? look->box * look->box / std::max(x * x + y * y + z * z, 1.f) : 0.f;
    };
    std::sort(f.now.begin(), f.now.end(), [&](const MeFlare& a, const MeFlare& b) { return large(a) > large(b); });
    for (const auto& flare : f.now) {
        const auto* look = f.file.find(flare.look);
        if (!look || slot.owners.size() == size_t(FlarePicture::most_flares)) continue;
        // Its box is the thing in the level: no part of it on the screen, no flare.
        Vec3 box[8];
        flare_box(*look, flare, box);
        const auto place = view.place(flare.at);
        const float reach = look->box * 1.7320508f;
        if (place[2] < view.znear) continue;
        const float around = reach / place[2];
        if (std::abs(place[0]) > 1 + around / view.tan_x || std::abs(place[1]) > 1 + around / view.tan_y) continue;
        const size_t index = slot.owners.size();
        for (int i = 0; i < 8; ++i) corners[index * 8 + size_t(i)] = {box[i].x, box[i].y, box[i].z, {}, {}};
        for (int i = 0; i < 36; ++i) sides[index * 36 + size_t(i)] = uint16_t(FlarePicture::most_vertices + index * 8 + flare_box_sides[i]);
        slot.owners.push_back(flare.owner);
        for (const auto& seen : f.seen)
            if (seen.first == flare.owner && seen.second > 0) f.picture.add(f.file, *look, flare, view, seen.second, seconds, exposure_);
    }
    if (slot.owners.empty()) return;
    std::memcpy(base, f.picture.vertices.data(), f.picture.vertices.size() * sizeof(FlarePicture::Vertex));
    std::memcpy(base + align(vertex_bytes), f.picture.indices.data(), f.picture.indices.size() * sizeof(uint16_t));
    auto* counts = base + align(vertex_bytes) + align(index_bytes);
    std::memset(counts, 0, count_bytes * cores);
    sceGxmSetVisibilityBuffer(context_, counts, count_bytes);
    slot.serial = frame_index_ + 1;
    f.used = &slot;
}

// The last thing of the scene. The boxes go against the depth and leave nothing but a number; the flares are over all.
void Renderer::draw_flares(const float wvp[16], bool veils) {
    auto& f = flares_;
    if (!f.used) return;
    if (veils && std::none_of(f.picture.batches.begin(), f.picture.batches.end(),
                               [](const auto& batch) { return batch.veil; })) return;
    const auto* base = static_cast<const uint8_t*>(f.ring.base) + slot_bytes * size_t(f.used - f.slots);
    const auto* indices = reinterpret_cast<const uint16_t*>(base + align(vertex_bytes));
    const auto matrix = [&](const float* m) {
        void* buffer = nullptr;
        if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer) < 0 || !buffer) return false;
        sceGxmSetUniformDataF(buffer, f.wvp, 0, 16, m);
        return true;
    };
    sceGxmSetVertexProgram(context_, f.vs);
    sceGxmSetFragmentProgram(context_, f.fs[0]);
    sceGxmSetVertexStream(context_, 0, base);
    sceGxmSetFragmentTexture(context_, f.unit[0][0], &f.textures[0]);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    if (!veils) {
        sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
        sceGxmSetFrontFragmentProgramEnable(context_, SCE_GXM_FRAGMENT_PROGRAM_DISABLED);
        sceGxmSetFrontVisibilityTestOp(context_, SCE_GXM_VISIBILITY_TEST_OP_INCREMENT);
        sceGxmSetFrontVisibilityTestEnable(context_, SCE_GXM_VISIBILITY_TEST_ENABLED);
        if (matrix(wvp)) for (size_t i = 0; i < f.used->owners.size(); ++i) {
            sceGxmSetFrontVisibilityTestIndex(context_, unsigned(i));
            sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, indices + FlarePicture::most_indices + i * 36, 36);
            ++draw_calls_;
        }
        sceGxmSetFrontVisibilityTestEnable(context_, SCE_GXM_VISIBILITY_TEST_DISABLED);
        sceGxmSetFrontFragmentProgramEnable(context_, SCE_GXM_FRAGMENT_PROGRAM_ENABLED);
    }
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    static constexpr float same[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (!f.picture.batches.empty() && matrix(same)) for (const auto& batch : f.picture.batches) {
        const bool two = batch.image[1] >= 0;
        if (batch.veil != veils || batch.image[0] < 0) continue;
        const auto& step = uber_.veil[two];
        sceGxmSetFragmentProgram(context_, veils ? step.fs : f.fs[two]);
        if (veils) {
            static constexpr float plain[2] = {1, 0};
            void* buffer = nullptr;
            sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer);
            sceGxmSetUniformDataF(buffer, step.constants[0], 0, 2, cheap_.direct ? LightTable::code : plain);
        }
        for (int k = 0; k <= int(two); ++k) {
            const unsigned unit = veils ? unsigned(step.units[k]) : f.unit[two][k];
            sceGxmSetFragmentTexture(context_, unit, &f.textures[size_t(batch.image[k])]);
        }
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, indices + batch.first, batch.count);
        ++draw_calls_;
    }
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
}
}}  // namespace amr::vita
#endif
