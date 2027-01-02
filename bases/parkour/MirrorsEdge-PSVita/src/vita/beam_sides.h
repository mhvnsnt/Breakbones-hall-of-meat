#pragma once
// Which beams of light are dark from behind.
//
// A shaft adds nothing where its surface turns away from the eye, and on a tube that is half of its pixels, each
// with the whole program. The materials show both sides, because on a strongly stretched mesh the normals lean over
// the edge of the triangles and the back has light too. So the mesh decides when its level is read: a draw is
// marked when `me::beam::dark_behind` holds for every triangle of every level of detail, else it keeps both sides.
#include "core/me_beam.h"
#include "vita/scene_file.h"

namespace amr {
namespace vita {

class BeamSides {
    struct Beam {
        uint32_t draw;
        bool dark = true;
        size_t triangles = 0;
        std::vector<me::beam::V3> at;
        std::vector<me::beam::Corner> corners;
    };
    std::vector<Beam> beams_;
    std::vector<int32_t> beam_of_;

public:
    // `vertices` can be slow memory: each vertex of a beam is read once, in order.
    BeamSides(const std::vector<SceneDraw>& draws, const std::vector<SceneMaterial>& materials, const SceneVertex* vertices)
        : beam_of_(draws.size(), -1) {
        std::vector<SceneVertex> copy;
        for (size_t d = 0; d < draws.size(); ++d) {
            const auto& draw = draws[d];
            if (!vertices || draw.material_index < 0) continue;
            const auto& m = materials[size_t(draw.material_index)];
            if (!m.is_beam() || !(m.flags & kMaterialTwoSided)) continue;
            const auto kind = me::beam::unpack(m.flags).kind;
            // The plane needs cos(view) > 1 - 2^(-1/0.8) > 0.5. The shaft
            // bound already proves cos(view) <= 0.5 over the whole back.
            if (!me::beam::shaft(kind) && !me::beam::plane(kind)) continue;
            // An actor can stretch or mirror its mesh, and the rule holds for the shape that was cooked.
            if (scene_draw_moves(draw)) continue;
            Beam beam{};
            beam.draw = uint32_t(d);
            copy.assign(vertices + draw.first_vertex, vertices + draw.first_vertex + draw.vertex_count);
            for (const auto& v : copy) {
                beam.at.push_back({v.x, v.y, v.z});
                beam.corners.push_back(me::beam::unpack(reinterpret_cast<const uint8_t*>(&v) + 12));
            }
            beam_of_[d] = int32_t(beams_.size());
            beams_.push_back(std::move(beam));
        }
    }

    size_t beams() const { return beams_.size(); }

    // Triangles of a draw, at any level of detail. at(k) is the vertex of corner k, counted from the first of the draw.
    template<class At>
    void add(uint32_t draw, uint32_t count, At at) {
        if (beam_of_[draw] < 0) return;
        auto& beam = beams_[size_t(beam_of_[draw])];
        for (uint32_t k = 0; beam.dark && k + 2 < count; k += 3) {
            const uint32_t i[3] = {at(k), at(k + 1), at(k + 2)};
            beam.dark = me::beam::dark_behind({beam.at[i[0]], beam.at[i[1]], beam.at[i[2]]},
                                              {beam.corners[i[0]], beam.corners[i[1]], beam.corners[i[2]]});
            ++beam.triangles;
        }
    }

    // Returns the number of draws that now show one side.
    unsigned mark(std::vector<SceneDraw>& draws) const {
        unsigned marked = 0;
        for (const auto& beam : beams_) if (beam.dark && beam.triangles) {
            draws[beam.draw].flags |= kSceneDarkBehind;
            ++marked;
        }
        return marked;
    }
};

} // namespace vita
} // namespace amr
