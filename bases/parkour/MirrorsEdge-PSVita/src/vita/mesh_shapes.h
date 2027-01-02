// The shapes of a mesh (morph targets), put on its bind pose before the bones move it.
#pragma once

#include <string>
#include <vector>

#include "core/morph.h"
#include "vita/alice_file.h"

namespace amr::vita {

class MeshShapes {
public:
    // The mesh is as the loader left it, and has the vertices of the package in their order.
    bool add(const AliceMesh& mesh, const MorphShape& shape, std::string* error);
    bool empty() const { return shapes_.empty(); }
    struct Counts { uint64_t applied = 0; float most = 0.f; size_t vertices = 0; };
    const Counts& counts() const { return counts_; }
    // Sum of the active shapes times their weights, on the mesh of add(). A name that no shape has does nothing.
    // The same weights as last time: nothing to do. No other thread may read the mesh meanwhile.
    void apply(AliceMesh& mesh, const std::vector<ActiveMorph>& active);

private:
    struct Row {
        uint32_t vertex;
        Vec3 position;     // of the bind pose
        uint8_t normal[3];
        Vec3 decoded;
        uint32_t mask;     // shapes that can change this vertex
        uint32_t end;      // past this vertex in moves_
    };
    struct Move {
        uint32_t row, shape;
        Vec3 position, normal;
    };
    struct Shape {
        Name name;
        size_t count;
        uint32_t bit;
        float weight = 0.f, next = 0.f;
    };
    std::vector<Row> rows_;
    std::vector<Shape> shapes_;
    std::vector<Move> moves_;
    uint32_t released_ = 0;
    Counts counts_;
};

}  // namespace amr::vita
