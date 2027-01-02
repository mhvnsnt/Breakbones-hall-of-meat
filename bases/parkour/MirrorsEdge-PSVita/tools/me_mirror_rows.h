// The materials of a cook that show a real reflection: mirrors.tsv of its scenes (me_sp01_cook --mirrors).
#pragma once

#include "vita/mirror_file.h"
#include "vita/scene_file.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

namespace amr::me::mirror {

struct Row { vita::MirrorLook look; std::string sky; float amount = 0; };

struct Rows {
    std::map<std::string, Row> materials;  // by name and picture
    std::map<std::string, std::filesystem::path> skies;
    float least = 0;  // what adds less light than this keeps its mean

    void read(const std::filesystem::path& scene) {
        std::ifstream in(scene / "mirrors.tsv");
        std::string line;
        if (!std::getline(in, line)) return;
        const auto need = [&](bool ok, const char* why) { if (!ok) throw std::runtime_error(why + (" in " + scene.string()) + ": " + line); };
        need(line == "material\ttexture\tcube\tsky\tmoves\tleft\tat\tby\tmean\topacity", "another mirrors.tsv");
        while (std::getline(in, line)) {
            std::istringstream s(line);
            std::string name, texture, cube;
            Row r;
            std::getline(s, name, '\t');
            std::getline(s, texture, '\t');
            std::getline(s, cube, '\t');
            std::getline(s, r.sky, '\t');
            float left;
            s >> r.amount >> left;
            for (auto* v : {r.look.at, r.look.by, r.look.mean, r.look.opacity}) s >> v[0] >> v[1] >> v[2];
            need(bool(s), "bad row");
            skies.emplace(r.sky, scene / r.sky);
            materials.emplace(name + '\t' + texture, r);
        }
    }
    void read(const std::filesystem::path& stage, size_t zones) {
        for (size_t i = 0; i < zones; ++i) read(stage / ("E" + std::to_string(i)) / "scene");
        if (materials.empty()) throw std::runtime_error("no mirrors.tsv: cook the scenes with --mirrors");
    }

    // What the console draws with a reflection.
    const std::pair<const std::string, Row>* of(const vita::SceneData& scene, const vita::SceneDraw& d) const {
        if (d.material_index < 0 || d.flags & vita::kSceneDecal || vita::scene_draw_moves(d)) return nullptr;
        const auto& m = scene.materials[size_t(d.material_index)];
        if (m.flags & (vita::kMaterialMasked | vita::kMaterialAdditive | vita::kMaterialModulate | vita::kMaterialRunnerVision)) return nullptr;
        const auto row = materials.find(m.name + '\t' + (m.texture_index < 0 ? "-" : scene.textures[size_t(m.texture_index)]));
        return row == materials.end() || row->second.amount < least ? nullptr : &*row;
    }
};

} // namespace amr::me::mirror
