// The people of one moment of a route, as drawn and with the light that reaches them. me_auto_player writes it
// (ME_LIGHT_PEOPLE), me_path_view --people puts them into the picture of the zone.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/character_light.h"
#include "core/mesh.h"
#include "vita/alice_file.h"
#include "vita/body_shadow.h"
#include "vita/npc_light.h"

namespace amr::me {

struct PersonSection { std::string texture; uint32_t flags = 0, first = 0, count = 0, second = 0; };
struct Person {
    std::string name;
    LightSphere light;
    std::vector<vita::AliceDrawVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<PersonSection> sections;
    float strength = 0;
    std::vector<std::string> paint;  // normal, mask, +X,-X,+Y,-Y,+Z,-Z
    void capture_paint(const vita::AliceMesh& mesh, float amount) {
        paint.clear();
        if (mesh.tangents.empty()) return;
        strength = amount;
        for (size_t j = 1; j < 9; ++j) paint.push_back(mesh.textures.at(mesh.materials.at(j).texture));
    }
    vita::BodyShadow shadow;
    std::vector<uint16_t> shadow_indices;  // vita::shadow_triangles
};

class PeopleFile {
    std::FILE* f_;
    bool write_;
    template<class T> void raw(T* p, size_t n) {
        if (n && (write_ ? std::fwrite(p, sizeof(T), n, f_) : std::fread(p, sizeof(T), n, f_)) != n)
            throw std::runtime_error("people file: short");
    }
    template<class T> void list(T& v) {
        uint32_t n = uint32_t(v.size());
        raw(&n, 1);
        v.resize(n);
        raw(v.data(), n);
    }
public:
    PeopleFile(const std::string& path, bool write) : f_(std::fopen(path.c_str(), write ? "wb" : "rb")), write_(write) {
        if (!f_) throw std::runtime_error("cannot open " + path);
    }
    PeopleFile(const PeopleFile&) = delete;
    ~PeopleFile() { std::fclose(f_); }
    void people(std::vector<Person>& all) {
        uint32_t n = uint32_t(all.size());
        if (write_ && std::any_of(all.begin(),all.end(),[](const auto& p) { return !p.paint.empty(); })) n |= 0x80000000u;
        raw(&n, 1);
        const bool painted = (n & 0x80000000u) != 0;
        all.resize(n & 0x7fffffffu);
        for (auto& p : all) {
            list(p.name);
            raw(&p.light, 1);
            list(p.vertices);
            list(p.indices);
            n = uint32_t(p.sections.size());
            raw(&n, 1);
            p.sections.resize(n);
            for (auto& s : p.sections) { list(s.texture); raw(&s.flags, 4); }
            raw(&p.shadow, 1);
            list(p.shadow_indices);
            if (painted) {
                raw(&p.strength,1);
                uint32_t count = uint32_t(p.paint.size());
                raw(&count,1);
                if (count && count != 8) throw std::runtime_error("people file: bad paint textures");
                p.paint.resize(count);
                for (auto& name : p.paint) list(name);
            } else if (!write_) {
                p.paint.clear();
                p.strength = 0;
            }
        }
    }
};

enum class PeopleLight { Rooftop, Shade, Exact };

// The light on a normal as tex_char_v makes it, or as the PC draws it: one lamp and a sphere, for each pixel.
struct PeopleShading {
    CharacterShade shade;
    LightSphere::Lamp lamp;
    LightSphere rest;
    PeopleLight way;
    PeopleShading(const LightSphere& light, PeopleLight way) : way(way) {
        lamp = light.main_lamp(&rest);
        if (way == PeopleLight::Shade) shade = character_shade(light);
        for (float& c : shade.second) c = way == PeopleLight::Rooftop ? 0 : .215861f;  // the grey of the package
        if (way == PeopleLight::Rooftop)  // kRooftopLight of src/vita/render.cpp
            shade = {{.72f, .755f, .775f}, {.72f*.28f, .755f*.28f, .775f*.28f}, {.48f, -.36f, .80f}, -1};
    }
    void operator()(Vec3 n, float out[3], uint32_t second_row = 0) const {
        const float length = std::sqrt(n.x*n.x + n.y*n.y + n.z*n.z);
        n = length > 1e-4f ? Vec3{n.x/length, n.y/length, n.z/length} : Vec3{0, 0, 1};
        if (way == PeopleLight::Exact) {
            rest.value(n, out);
            const float x = std::max(0.f, n.x*lamp.towards.x + n.y*lamp.towards.y + n.z*lamp.towards.z);
            for (int k = 0; k < 3; ++k) out[k] = std::max(0.f, out[k] + lamp.color[k]*x);
        } else {
            const auto& d = shade.direction;
            const float x = std::max(shade.floor, n.x*d.x + n.y*d.y + n.z*d.z);
            for (int k = 0; k < 3; ++k) out[k] = shade.ambient[k] + shade.lamp[k]*x;
        }
        const auto second = vita::vertex_shade(shade, vita::second_light(second_row));
        for (int k = 0; k < 3; ++k)
            out[k] += second.scale*(second.ground[k]*std::clamp(second.up[3]-n.z, 0.f, 1.f) + second.sky[k]*std::clamp(second.up[3]+n.z, 0.f, 1.f));
    }
};

} // namespace amr::me
