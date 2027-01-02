#pragma once
// The materials of the scene on screen, and what each of them shows now.

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/scene_binding.h"
#include "vita/scene_file.h"
#include "vita/scene_worn.h"

namespace amr::vita {

// The table of looks has no other owner than the materials, so it cannot stay behind them.
class SceneMaterials {
public:
    void reset(std::vector<SceneMaterial> materials) {
        all_ = std::move(materials);
        look_.resize(all_.size());
        off_.assign(all_.size(), 0);
        WornMaterial worn;
        for (size_t i = 0; i < look_.size(); ++i) {
            look_[i] = int(i);
            off_[i] = worn.parse(all_[i].name) && !worn.asked.empty();
        }
    }
    size_t size() const { return all_.size(); }
#ifdef AMR_TEST_SWITCHES
    void lose_looks() { look_.clear(); }
#endif
    SceneMaterial& operator[](size_t i) { return all_[i]; }
    const SceneMaterial& operator[](size_t i) const { return all_[i]; }

    // Draws with `material` show the material `look` instead.
    void show(size_t material, size_t look) {
        if (material < look_.size() && look < look_.size()) look_[material] = int(look);
    }
    // Draws with `material` are not drawn while it is off.
    void turn(size_t material, bool on) { if (material < off_.size()) off_[material] = !on; }
    bool off(int material) const { return material >= 0 && size_t(material) < off_.size() && off_[size_t(material)]; }
    // The material that a draw shows, -1 when the scene does not have it.
    int shown(int material) const {
        return material >= 0 && size_t(material) < look_.size() ? look_[size_t(material)] : -1;
    }

private:
    std::vector<SceneMaterial> all_;
    std::vector<int> look_;
    std::vector<uint8_t> off_;
};

// All that a draw of the scene reads: its material, the look it shows now, its images, its mover.
// Both ways to put a scene on screen (a whole zone, or streamed levels) fill every table in one call of
// publish(). There is no other way to replace one of them.
class SceneTables {
public:
    // slot_of_name[i] is the place in memory of the image names[i], -1 when it is missing.
    void publish(const SceneData& scene, const std::vector<std::string>& names, const std::vector<int>& slot_of_name) {
        // A streamed zone has about 1,900 users of 450 images: find each image once.
        std::map<std::string, int> found;
        for (size_t n = 0; n < names.size(); ++n) found.emplace(names[n], slot_of_name[n]);
        const auto slot = [&](int texture) {
            if (texture < 0 || size_t(texture) >= scene.textures.size()) return -1;
            const auto it = found.find(scene.textures[size_t(texture)]);
            return it == found.end() ? -1 : it->second;
        };
        auto material_rows=scene.materials;
        for (auto& m : material_rows) {
            m.remap_emission(slot);
            map_water(m.surface, slot);
        }
        materials_.reset(std::move(material_rows));
        base_.clear();
        for (const auto& m : scene.materials) base_.push_back(slot(m.texture_index));
        light_.clear();
        for (const auto& l : scene.lightmaps) light_.push_back(slot(l.texture_index));
        bindings_ = scene.bindings;
        movers_.assign(bindings_.size(), SceneBindingState{});
    }

    // The same for streamed levels, whose textures are places in memory already. The tables take the
    // texts of the scene: a copy of the names of a thousand materials takes longer than all the rest.
    void publish_levels(SceneData&& scene, size_t images) {
        const auto slot = [&](int texture) { return texture >= 0 && size_t(texture) < images ? texture : -1; };
        base_.clear();
        for (const auto& m : scene.materials) base_.push_back(slot(m.texture_index));
        light_.clear();
        for (const auto& l : scene.lightmaps) light_.push_back(slot(l.texture_index));
        materials_.reset(std::move(scene.materials));
        bindings_ = std::move(scene.bindings);
        movers_.assign(bindings_.size(), SceneBindingState{});
    }

    struct Picture {
        const SceneMaterial* material = nullptr;
        int base = -1, light = -1;  // places in memory, -1 none
    };
    Picture picture(const SceneDraw& draw) const {
        Picture out;
        const int look = materials_.shown(draw.material_index);
        if (look >= 0) {
            out.material = &materials_[size_t(look)];
            out.base = base_[size_t(look)];
        }
        const bool vertex_light = out.material && (out.material->flags & kMaterialVertexLight);
        if (!vertex_light && draw.lightmap_index >= 0 && size_t(draw.lightmap_index) < light_.size())
            out.light = light_[size_t(draw.lightmap_index)];
        return out;
    }

#ifdef AMR_TEST_SWITCHES
    void lose_looks() { materials_.lose_looks(); }
#endif
    const SceneMaterials& materials() const { return materials_; }
    void show(size_t material, size_t look) { materials_.show(material, look); }
    void turn(size_t material, bool on) { materials_.turn(material, on); }
    bool off(const SceneDraw& draw) const { return materials_.off(draw.material_index); }
    void crossfade(size_t first, size_t second, float weight) {
        if (first >= materials_.size() || second >= materials_.size()) return;
        materials_[first].fade_texture = base_[second];
        materials_[first].fade_weight = weight;
    }
    void set_runner_strength(size_t material, float strength) {
        if (material < materials_.size()) materials_[material].runner_strength = strength;
    }
    void set_opacity(size_t material, float scale) {
        if (material < materials_.size()) materials_[material].opacity_scale = scale;
    }
    // Of a material that has a base tint.
    void set_colour(size_t material, const float* rgb) {
        if (material < materials_.size() && materials_[material].has_base_tint()) std::copy_n(rgb, 3, materials_[material].loi_color);
    }
    void add_flags(size_t material, uint32_t flags) { materials_[material].flags |= flags; }
    int base(size_t material) const { return base_[material]; }
    // Another view of the image, for this material alone.
    void set_base(size_t material, int slot) { base_[material] = slot; }

    const std::vector<SceneBinding>& bindings() const { return bindings_; }
    const std::vector<SceneBindingState>& movers() const { return movers_; }
    void set_movers(std::vector<SceneBindingState> states) { movers_ = std::move(states); }

private:
    SceneMaterials materials_;
    std::vector<int> base_, light_;  // material and lightmap -> place in memory
    std::vector<SceneBinding> bindings_;
    std::vector<SceneBindingState> movers_;
};

// Counts the visible draws that cannot look as cooked. Both counts are zero in a right picture.
struct SceneMaterialAudit {
    uint64_t frames = 0, draws = 0, no_material = 0, no_texture = 0;
    std::string first;  // the first draw that lacks something

    // `slot` is the base texture in memory, -1 when there is none. Returns true for the first lack.
    bool draw(const SceneMaterial* material, int slot, int index) {
        ++draws;
        if (material && (material->texture_index < 0 || slot >= 0)) return false;
        ++(material ? no_texture : no_material);
        if (!first.empty()) return false;
        first = material ? material->name : "material " + std::to_string(index);
        return true;
    }
    bool lacks() const { return no_material || no_texture; }
};

}  // namespace amr::vita
