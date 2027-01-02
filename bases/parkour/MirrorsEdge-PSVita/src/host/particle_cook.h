#pragma once

#include <map>
#include <set>

#include "core/particle_image.h"

namespace amr {
class Linker;
class Package;
struct Object;

namespace apt {

struct ParticleMaterial;

struct Deadline {
    Completion completion = Completion::Unclassified;
    float seconds = 0;
    uint32_t draws = 0;
    std::string reason;
};

Deadline classify_template(const Object* system);
uint32_t texture_cap(const Object* texture);

struct CookedPackage {
    Bytes bytes;
    std::map<int32_t, Deadline> templates;
    std::map<int32_t, std::set<Object*>> template_materials;
    std::set<Object*> textures;
    std::map<std::string,std::pair<size_t,size_t>> mesh_triangles;
    size_t tables = 0;
    size_t omitted = 0;
};

CookedPackage cook_package(Linker& linker, const Package& package,
                           std::map<Object*, ParticleMaterial>& materials);

} // namespace apt
} // namespace amr
