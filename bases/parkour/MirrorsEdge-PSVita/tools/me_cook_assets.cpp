// GOG asset acceptance against the same package graph used by the Vita.
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/gxm_swizzle.h"
#include "core/me_runtime.h"
#include "core/mesh.h"
#include "core/texture.h"

namespace fs = std::filesystem;

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3) {
        std::fprintf(stderr, "usage: me_cook_assets <data root> [new texture directory]\n");
        return 2;
    }
    const auto cooked = fs::path(argv[1]) / "game/TdGame/CookedPC";
    amr::TextureCacheSet caches(cooked.string(), amr::TexturePlatform::GogPC);
    for (const auto& file : fs::recursive_directory_iterator(cooked)) {
        if (file.is_regular_file() && amr::NameTable::lower(file.path().extension().string()) == ".upk")
            caches.add_pc_owner(file.path().stem().string(), file.path().string());
    }
    if (argc == 3 && !fs::create_directory(argv[2])) {
        std::fprintf(stderr, "use a new directory outside the source tree\n");
        return 2;
    }
    amr::MeRuntime runtime;
    auto log = [](const std::string& line) { std::puts(line.c_str()); };
    if (!runtime.boot(argv[1], "INT", log, amr::MeRuntime::Use::OfflineCook)) return 1;
    auto& lk = runtime.linker;
    size_t maps = 0, meshes = 0, vertices = 0, triangles = 0;
    size_t atlas = 0, vertex = 0, samples = 0;
    size_t models = 0, nodes = 0, surfaces = 0, bsp_faces = 0;
    size_t textures = 0, external = 0, inline_mips = 0, swizzled = 0, written = 0;
    for (size_t i = 0; i < lk.packages().size(); ++i) {
        auto& pkg = *lk.packages()[i];
        if (pkg.name().compare(0, 9, "Tutorial_") != 0) continue;
        ++maps;
        for (auto* obj : lk.package_exports(i)) {
            if (!obj) continue;
            const auto kind = pkg.class_name_of_export(obj->export_index);
            std::string error;
            if (kind == "Model" && obj->outer && obj->outer->cls &&
                obj->outer->cls->name == amr::names().make("Level")) {
                amr::BspMesh bsp;
                if (!amr::load_bsp(lk, obj, &bsp, &error)) {
                    std::fprintf(stderr, "%s: %s\n", obj->path().c_str(), error.c_str());
                    return 1;
                }
                ++models;
                nodes += bsp.nodes;
                surfaces += bsp.surfaces;
                bsp_faces += bsp.triangles;
                continue;
            }
            if (kind == "Texture2D" || kind == "LightMapTexture2D") {
                amr::TextureData tex;
                if (!amr::load_texture(obj, caches, 0, &tex, &error)) {
                    std::fprintf(stderr, "%s: %s\n", obj->path().c_str(), error.c_str());
                    return 1;
                }
                ++textures;
                for (const auto& mip : tex.mips) {
                    if (mip.compressed) ++external;
                    else ++inline_mips;
                    if (tex.format == amr::TextureFormat::DXT1 || tex.format == amr::TextureFormat::DXT5) {
                        std::vector<uint8_t> gpu;
                        const auto bytes = tex.format == amr::TextureFormat::DXT1 ? 8 : 16;
                        if (!amr::gxm_swizzle_mip(mip.data.data(), mip.data.size(), (mip.width + 3) / 4,
                                                  (mip.height + 3) / 4, bytes, &gpu, &error)) {
                            std::fprintf(stderr, "%s: %s\n", obj->path().c_str(), error.c_str());
                            return 1;
                        }
                        ++swizzled;
                    }
                }
                if (argc == 3) {
                    // Keep VTX1 payloads linear. The GXM uploader swizzles
                    // compressed levels exactly once, at upload time.
                    const auto name = pkg.name() + "-" + std::to_string(obj->export_index + 1) + ".vtex";
                    const auto path = (fs::path(argv[2]) / name).string();
                    amr::TextureData readback;
                    if (!amr::write_vita_texture(tex, path, &error) ||
                        !amr::read_vita_texture(path, &readback, &error) ||
                        readback.format != tex.format || readback.mips.size() != tex.mips.size()) {
                        std::fprintf(stderr, "%s: VTX1 roundtrip failed: %s\n", name.c_str(), error.c_str());
                        return 1;
                    }
                    for (size_t k = 0; k < tex.mips.size(); ++k) {
                        if (tex.mips[k].data != readback.mips[k].data) {
                            std::fprintf(stderr, "%s: mip %zu changed\n", name.c_str(), k);
                            return 1;
                        }
                    }
                    ++written;
                }
                continue;
            }
            if (kind == "StaticMeshComponent") {
                std::vector<amr::MeLightMap> maps;
                if (!amr::read_me_lightmaps(lk, obj, &maps, &error)) {
                    std::fprintf(stderr, "%s: %s\n", obj->path().c_str(), error.c_str());
                    return 1;
                }
                if (maps.empty()) continue;
                atlas += maps.front().type == amr::MeLightMap::Type::Atlas;
                vertex += maps.front().type == amr::MeLightMap::Type::Vertex;
                samples += maps.front().directional.size();
                continue;
            }
            if (kind != "StaticMesh") continue;
            amr::RenderMesh mesh;
            if (!amr::load_static_mesh(lk, obj, &mesh, &error)) {
                std::fprintf(stderr, "%s: %s\n", obj->path().c_str(), error.c_str());
                return 1;
            }
            ++meshes;
            vertices += mesh.vertices.size();
            triangles += mesh.indices.size() / 3;
        }
    }
    std::printf("SP00 maps=%zu meshes=%zu vertices=%zu triangles=%zu\n",
                maps, meshes, vertices, triangles);
    std::printf("SP00 LOD0 atlas=%zu vertex=%zu vertex_samples=%zu\n", atlas, vertex, samples);
    std::printf("SP00 BSP levels=%zu nodes=%zu surfaces=%zu triangles=%zu\n",
                models, nodes, surfaces, bsp_faces);
    std::printf("SP00 textures=%zu inline=%zu LZO=%zu swizzled=%zu VTX1=%zu\n",
                textures, inline_mips, external, swizzled, written);
    return maps == 7 && models == 7 && nodes == 46 && surfaces == 34 && bsp_faces == 113 &&
           meshes == 413 && vertices == 404733 && triangles == 262453 &&
           atlas == 1492 && vertex == 1047 && samples == 367488 && textures == 1010 &&
           external == 2648 && inline_mips == 7310 && swizzled == 9908 ? 0 : 1;
}
