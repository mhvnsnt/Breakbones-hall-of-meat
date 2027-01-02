#pragma once
// Cook side of the sliding waves, see core/me_waves.h. An additive material is one when its opacity is the product of
// two reads of one picture, each with its own tiles and speed, and nothing else in it moves or looks at the view.
#include <optional>

#include "core/me_waves.h"
#include "me_beam_material.h"

namespace amr::me::waves {

struct Match {
    Sheet sheet;
    graph::Vec light{};      // of the emission, without the picture
    graph::Program picture;  // the first channel of the picture alone, once over the surface
};

inline std::optional<Match> match(const graph::Program& p) {
    using graph::Op;
    if (!p.complete() || p.emission < 0 || p.coverage < 0 || p.sheen || p.emitter || p.textures.size() != 1 ||
        p.code[p.emission].streams) return {};
    const auto bare = [&](int id) {
        while (p.code[id].op == Op::Mask && (p.code[id].b & 1)) id = p.code[id].a;  // the first channel stays the first
        return id;
    };
    const auto& product = p.code[bare(p.coverage)];
    if (product.op != Op::Multiply) return {};
    Match out;
    for (auto [id, side] : {std::pair{bare(product.a), &out.sheet.first}, std::pair{bare(product.b), &out.sheet.second}}) {
        const auto& sample = p.code[id];
        if (sample.op != Op::Sample || sample.clamp_u || sample.clamp_v) return {};
        const auto& pan = p.code[sample.a];
        if (pan.op != Op::Pan || p.code[pan.a].op != Op::Coord) return {};
        const auto& coord = p.code[pan.a];
        if (coord.a || coord.value[2] || coord.value[3]) return {};
        *side = {coord.value[0], coord.value[1], pan.value[0], pan.value[1]};
    }
    out.picture.textures = p.textures;
    const int uv = out.picture.emit({Op::Coord,0,0,0,{1,1}});
    out.picture.color = out.picture.select(out.picture.emit({Op::Sample,uv,0}),1);

    // The graph and the formula of the shader must agree everywhere, with a made-up picture.
    beam::Dice dice;
    const std::vector<ads::Plane> images{beam::made_up_texture(dice)};
    std::vector<graph::Vec> reg;
    for (int i = 0; i < 64; ++i) {
        const float u = 4*dice()-2, v = 4*dice()-2, seconds = 100*dice();
        graph::Look look;
        look.time = seconds;
        graph::Streams at;
        at.fill({NAN,NAN});
        at[0] = {u,v};
        p.evaluate(at,images,reg,0.f,graph::scalar(1),100.f,&look);
        out.light = reg[p.emission];
        const float seen = reg[p.coverage][0];
        float ours = 1;
        for (const auto& side : {out.sheet.first,out.sheet.second}) {
            const auto now = placed(side,seconds);
            std::vector<graph::Vec> once;
            graph::Streams spot;
            spot.fill({NAN,NAN});
            spot[0] = {u*now[0]+now[2],v*now[1]+now[3]};
            out.picture.evaluate(spot,images,once);
            ours *= once[out.picture.color][0];
        }
        if (!(std::fabs(seen-ours) < 2e-3f)) return {};
    }
    return out;
}

}  // namespace amr::me::waves
