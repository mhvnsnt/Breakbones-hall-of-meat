// Built separately from the timed probe. Reuse the host preview rasterizer
// with its own draw sort bypassed and a raw RGBA sink instead of PNG files.
#include "vita/camera.h"
#include "preview.inc"

void pixels(const std::string& path, const vita::SceneData& data,
            const std::vector<vita::SceneDraw>& ordered, const std::vector<uint16_t>& indices,
            const vita::Camera& view, float hfov, std::ostream& out) {
    // Each process visits exactly one zone. Decode only referenced textures.
    static Scene scene;
    static std::vector<Image> images;
    if (scene.vertices.empty()) {
        preview_cull = "negative";
        scene.irradiance = true;
        for (const auto& file : data.textures)
            scene.textures.push_back(std::filesystem::path(file).stem().string());
        images.resize(data.textures.size());
        for (const auto& m : data.materials) {
            SceneMaterial mat;
            if (m.texture_index >= 0) mat.texture = scene.textures.at(m.texture_index);
            mat.two_sided = m.flags & vita::kMaterialTwoSided;
            mat.masked = m.flags & vita::kMaterialMasked;
            mat.translucent = m.flags & vita::kMaterialTranslucent;
            mat.additive = m.flags & vita::kMaterialAdditive;
            mat.modulate = m.flags & vita::kMaterialModulate;
            scene.materials.push_back(mat);
        }
        for (const auto& lm : data.lightmaps) {
            SceneLightmap light;
            if (lm.texture_index >= 0) light.texture = scene.textures.at(lm.texture_index);
            if (lm.directional_texture_index >= 0)
                light.directional_texture = scene.textures.at(lm.directional_texture_index);
            std::copy_n(lm.color_scale, 3, light.color_scale);
            std::copy_n(lm.directional_scale, 3, light.directional_scale);
            scene.lightmaps.push_back(light);
        }
        scene.vertices.reserve(data.vertices.size());
        for (const auto& v : data.vertices) {
            RenderVertex vertex{};
            vertex.pos = {v.x, v.y, v.z};
            vertex.u = half_to_float(v.u);
            vertex.v = half_to_float(v.v);
            vita::irradiance_vertex_uv(v, &vertex.u2, &vertex.v2);
            scene.vertices.push_back(vertex);
        }
    }
    const auto dir = std::filesystem::path(path).parent_path().parent_path().parent_path() / "textures";
    auto load = [&](int slot) {
        if (slot >= 0 && images.at(slot).rgba.empty() &&
            !load_image(dir.string(), scene.textures.at(slot), &images.at(slot)))
            throw std::runtime_error("texture decoding failed");
    };
    scene.indices = indices;
    scene.draws.clear();
    for (const auto& d : ordered) {
        if (d.material_index >= 0) load(data.materials.at(d.material_index).texture_index);
        if (d.lightmap_index >= 0) {
            const auto& lm = data.lightmaps.at(d.lightmap_index);
            load(lm.texture_index);
            load(lm.directional_texture_index);
        }
        scene.draws.push_back({d.binding_index, d.first_index, d.index_count, d.first_vertex,
                               d.vertex_count, d.material_index, d.lightmap_index, d.flags});
    }
    Camera cam;
    cam.eye = {view.x, view.y, view.z};
    cam.fwd = {std::cos(view.yaw) * std::cos(view.pitch), std::sin(view.yaw) * std::cos(view.pitch),
               std::sin(view.pitch)};
    cam.right = {-std::sin(view.yaw), std::cos(view.yaw), 0};
    cam.up = cross(cam.fwd, cam.right);
    cam.width = 960;
    cam.height = 544;
    cam.focal = 480.f / std::tan(hfov * float(M_PI) / 360);
    pixel_sink = &out;
    render_view(scene, images, cam, "", false, false, nullptr, false, false, "post", 2.2f,
                vita::post_volume_for_scene(path), true);
    if (!out) throw std::runtime_error("pixel output failed");
}
