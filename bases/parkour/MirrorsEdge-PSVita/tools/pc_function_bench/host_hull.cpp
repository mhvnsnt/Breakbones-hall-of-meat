// A box against one convex hull.
#if __has_include("core/hull_check.h")
#include "core/hull_check.h"
#include "host.h"

#include <vector>

using namespace amr;
using pcbench::Bench;

namespace {
struct Vectors {
    std::vector<const float*> from;
    std::vector<Vec3> now;
    Vectors(Bench& b, const std::string& name, int most) : now(size_t(most)) {
        for (int k = 0; k < 3 * most; ++k) from.push_back(&b.number(name + "+" + std::to_string(4 * k)));
    }
    const Vec3* read() {
        for (size_t k = 0; k < now.size(); ++k) now[k] = {*from[3 * k], *from[3 * k + 1], *from[3 * k + 2]};
        return now.data();
    }
};

const pcbench::Register box_hull("box_hull", [](Bench& b) {
    struct Inputs { Vectors points, faces, edges, start, end, extent; };
    auto in = std::make_shared<Inputs>(Inputs{{b, "points", 32}, {b, "faces", 44}, {b, "edges", 64}, {b, "start", 1}, {b, "end", 1}, {b, "extent", 1}});
    return [&b, in] {
        const HullView hull{in->points.read(), b.loose("hull+4"), in->faces.read(), b.loose("hull+52"), in->edges.read(), b.loose("hull+40")};
        Vec3 axes[3];
        for (int k = 0; k < 3; ++k) {
            const auto at = [&](int n) { return b.number("axes+" + std::to_string(16 * k + 4 * n)); };
            axes[k] = {at(0), at(1), at(2)};
        }
        const auto got = box_hull_check(hull, axes, *in->start.read(), *in->end.read(), *in->extent.read(), b.number("hit+32"));
        b.loose("ret") = got.kind == HullAnswer::Miss;
        b.number("hit+32") = got.time;
        if (got.kind == HullAnswer::Miss) return;
        b.number("hit+20") = got.normal.x;
        b.number("hit+24") = got.normal.y;
        b.number("hit+28") = got.normal.z;
        if (got.kind == HullAnswer::Inside) b.loose("hit+68") = 1;
        if (got.kind == HullAnswer::Close) b.loose("hit+72") = 1;
    };
});
}  // namespace
#endif
