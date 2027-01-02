#pragma once

#include <string>
#include <utility>
#include <vector>

#include "core/stream.h"

namespace amr {
class Linker;
struct Object;

namespace apt {

struct ParticleMaterial {
    Object* parent = nullptr; // Direct source Parent field.
    std::vector<Object*> resource_textures; // Direct native array order, including nulls.
    std::vector<std::pair<std::string, Object*>> overrides; // Direct authored array order.
    Object* root = nullptr;
    // Effective 2D dependencies, in selection order. The first is a candidate
    // for the simplified future renderer. The original shader is stripped.
    std::vector<Object*> textures;
    uint8_t blend = 0xff, lighting = 0xff;
    bool two_sided = false, distortion = false, sub_uv = false;
    bool resource_read = false;
    std::string status;
};

// Reads the v690 FMaterialResource prefix through UniformExpressionTextures.
bool material_resource_refs(Reader tail, std::vector<int32_t>* refs);
ParticleMaterial resolve_particle_material(Linker& linker, Object* material);

} // namespace apt
} // namespace amr
