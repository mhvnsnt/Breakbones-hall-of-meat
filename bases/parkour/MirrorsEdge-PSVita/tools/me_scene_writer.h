#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "vita/scene_file.h"

namespace amr::me {

inline void write_scene(const std::filesystem::path& path, const vita::SceneData& s) {
    const uint16_t endian = 1;
    if (*reinterpret_cast<const uint8_t*>(&endian) != 1)
        throw std::runtime_error("VSC1 writer requires a little-endian host");
    std::ofstream file(path, std::ios::binary);
    file.exceptions(std::ios::badbit | std::ios::failbit);
    auto offset = [&]() {
        const auto pos = file.tellp();
        if (pos < 0 || pos > std::streamoff(UINT32_MAX)) throw std::runtime_error("VSC1 exceeds 4 GiB");
        return uint32_t(pos);
    };
    auto write = [&](const void* data, size_t bytes) {
        if (bytes) file.write(static_cast<const char*>(data), std::streamsize(bytes));
    };
    std::string strings;
    auto text = [&](const std::string& name) {
        const auto at = strings.size();
        strings.append(name).push_back('\0');
        if (strings.size() > UINT32_MAX) throw std::runtime_error("VSC1 string table too large");
        return uint32_t(at);
    };
    std::array<uint32_t, 24> header{};
    std::memcpy(header.data(), "VSC1", 4);
    header[1] = (96u << 16) | 3;
    header[2] = s.flags;
    header[3] = uint32_t(s.vertices.size());
    header[4] = uint32_t(s.indices.size());
    header[5] = uint32_t(s.draws.size());
    header[6] = uint32_t(s.materials.size());
    header[7] = uint32_t(s.textures.size());
    std::memcpy(&header[8], s.bounds_min, 12);
    std::memcpy(&header[11], s.bounds_max, 12);
    write(header.data(), sizeof header);
    header[14] = offset();
    write(s.vertices.data(), s.vertices.size() * sizeof(vita::SceneVertex));
    header[15] = offset();
    write(s.indices.data(), s.indices.size() * sizeof(uint16_t));
    header[16] = offset();
    for (const auto& d : s.draws) {
        if (d.binding_index < -1 || d.binding_index >= int64_t(s.bindings.size()))
            throw std::runtime_error("invalid VSC1 actor binding");
        const uint32_t row[] = {d.first_index, d.index_count, d.first_vertex, d.vertex_count,
                                uint32_t(d.material_index), d.flags, uint32_t(d.lightmap_index),
                                uint32_t(d.binding_index + 1)};
        write(row, sizeof row);
    }
    header[17] = offset();
    for (const auto& m : s.materials) {
        const uint32_t row[] = {uint32_t(m.texture_index), m.flags, text(vita::surface_name(m.name,m.surface))};
        write(row, sizeof row);
        write(m.loi_color, sizeof m.loi_color);
        if ((s.flags & vita::kSceneRunnerActors) && (m.flags & vita::kMaterialRunnerVision)) {
            if (m.runner_actor.empty() || !(s.flags & vita::kSceneDistinctMaterials))
                throw std::runtime_error("invalid Runner Vision actor binding");
            text(m.runner_actor);
        }
    }
    header[18] = offset();
    for (const auto& name : s.textures) {
        const uint32_t at = text(name);
        write(&at, sizeof at);
    }
    header[21] = uint32_t(s.lightmaps.size());
    header[22] = offset();
    for (const auto& lm : s.lightmaps) {
        const int32_t refs[] = {lm.texture_index, lm.directional_texture_index};
        write(refs, sizeof refs);
        write(lm.color_scale, sizeof lm.color_scale);
        write(lm.directional_scale, sizeof lm.directional_scale);
        write(lm.uv_scale, sizeof lm.uv_scale);
        write(lm.uv_bias, sizeof lm.uv_bias);
        const uint32_t tail[] = {lm.flags, text(lm.name)};
        write(tail, sizeof tail);
    }
    header[23] = offset();
    const auto count = uint32_t(s.bindings.size());
    write(&count, sizeof count);
    for (const auto& b : s.bindings) {
        const uint32_t names[] = {text(b.actor), text(b.component), text(b.level)};
        write(names, sizeof names);
        write(b.baked_actor, sizeof b.baked_actor);
    }
    header[19] = offset();
    write(strings.data(), strings.size());
    header[20] = offset() - header[19];
    file.seekp(0);
    write(header.data(), sizeof header);
    file.close();
}

}  // namespace amr::me
