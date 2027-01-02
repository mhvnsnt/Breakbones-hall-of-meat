#pragma once
// Which smoke is drawn at half the size. The sprites of one emitter lie over each other: each covers the screen again. So a part of
// a batch goes into a rectangle of a small picture first, a quarter of the pixels, and one quad puts it into the frame.
// The quad stands at one depth, so the sprites of a part lie close behind each other. docs/engine/rule-particle-half-smoke.md
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/particle_look.h"
#include "core/particle_visual.h"

namespace amr::particles {

struct HalfPart {
    uint32_t batch = 0, first = 0, count = 0;  // quads
    int x = 0, y = 0, w = 0, h = 0;            // place in the frame, in half pixels from the top left. May reach over its edge.
    int at_x = 0, at_y = 0;                    // place in the picture
    float depth = 0;                           // of the quad, along the view: the middle of the part
    float bright = 1;                          // the picture holds the colours divided by this
};

struct HalfPlan {
    static constexpr int kSide = 512, kTile = 32;    // GXM clips by tiles of 32 pixels, so each rectangle starts and ends with one
    static constexpr float kFew = .125f;             // of the screen: a batch that covers less is not worth it
    static constexpr float kDeep = .1f, kThick = 50; // how far a part may reach in depth: a share of its distance, or units
    static constexpr size_t kMost = 24;
    std::vector<HalfPart> parts;                     // in the order of the batches, each batch from far to near
    double before = 0, small = 0, quads = 0;         // pixels: full size as it was, in the picture, of the quads

    // The sprites of the batches that it takes, from far to near: they go to the places that the frame gave them.
    struct Span { uint32_t first, count; };  // quads of the frame, one after the other in `sorted`
    std::vector<Span> taken;
    std::vector<ParticleVertex> sorted;

    void make(const VisualFrame& frame, const VisualView& view);

private:
    struct Row { int y, h, x; };
    struct Sprite { float depth, x0, y0, x1, y1; uint32_t quad; };
    std::vector<Sprite> sprites_;
    std::vector<Row> rows_, rows_before_;
    int used_ = 0;
    bool place(HalfPart& p) {
        for (auto& r : rows_)
            if (r.h >= p.h && r.h <= 2*p.h && r.x+p.w <= kSide) { p.at_x = r.x; p.at_y = r.y; r.x += p.w; return true; }
        if (used_+p.h > kSide || p.w > kSide) return false;
        rows_.push_back({used_,p.h,p.w});
        p.at_x = 0; p.at_y = used_;
        used_ += p.h;
        return true;
    }
};

// The small picture holds the colours and the opacity of the sprites over each other, before any light. The quad makes of them what
// `shade` makes of one sprite. It has one colour, so the picture and the light behind cannot both have that of the particle, and an
// edge that is cut out would get soft.
inline bool can_be_half(const VisualBatch& b) {
    const Look* const l = b.material ? b.material->look.get() : nullptr;
    if (!l || b.mesh || l->clip > 0) return false;
    const bool picture = l->picture != Look::Rgb{0,0,0} || l->picture_behind != 0, behind = l->behind != Look::Rgb{0,0,0};
    return !(behind && l->tint_behind && picture);
}

// The numbers of the two steps. `cover`, `color`: what the sprites leave in the picture. `opacity` is that of the look when it does not
// follow the light behind, and then the quad has 1.
struct HalfLook {
    bool tint = false;                       // the colour of the particle is in the picture
    float opacity = 1;                       // in the picture
    float share = 1, share_behind = 0;       // of the quad: share + share_behind x the brightness behind
    Look::Rgb own{}, scene{}, behind{};      // light = color x own + there x (color x scene + cover x behind)
    float keep = 1;                          // 0: light is added
};
inline HalfLook half_look(const Look& l, float bright) {
    HalfLook h;
    const bool picture = l.picture != Look::Rgb{0,0,0} || l.picture_behind != 0;
    h.tint = picture ? l.tint_picture : l.tint_behind;
    if (l.opacity_behind != 0) h.share = l.opacity, h.share_behind = l.opacity_behind;
    else h.opacity = l.opacity;
    for (size_t k = 0; k < 3; ++k) {
        h.own[k] = l.picture[k]*bright;
        h.scene[k] = picture ? l.picture_behind*bright : l.behind[k]*bright;  // without a picture its texture is white
        h.behind[k] = picture ? l.behind[k] : 0;
    }
    h.keep = l.add ? 0.f : 1.f;
    return h;
}
// The reference of shaders/particle_smoke_f.cg: one sprite more in the picture. `alpha` is the opacity of its texel.
inline void half_add(const HalfLook& h, bool add, const Look::Rgb& texel, float alpha, const Look::Rgb& particle, float bright, std::array<float,4>* held) {
    const float a = std::min(std::max(alpha*h.opacity,0.f),1.f);
    for (size_t k = 0; k < 3; ++k) (*held)[k] = (*held)[k]*(add ? 1 : 1-a)+a*texel[k]*(h.tint ? particle[k] : 1)/bright;
    (*held)[3] = 1-(1-(*held)[3])*(1-a);
}
// The reference of shaders/particle_join_f.cg.
inline Look::Rgb half_join(const HalfLook& h, const std::array<float,4>& held, const Look::Rgb& there) {
    const float o = std::min(std::max(h.share+h.share_behind*brightness(there),0.f),1/std::max(held[3],1e-3f));
    Look::Rgb out;
    for (size_t k = 0; k < 3; ++k)
        out[k] = there[k]*(1-held[3]*o*h.keep)+o*(held[k]*h.own[k]+there[k]*(held[k]*h.scene[k]+held[3]*h.behind[k]));
    return out;
}

inline void HalfPlan::make(const VisualFrame& frame, const VisualView& v) {
    parts.clear(); taken.clear(); sorted.clear(); rows_.clear(); used_ = 0;
    before = small = quads = 0;
    const float half_w = v.width*.5f, half_h = v.height*.5f;
    const float per_y = 1/v.tan_half_vertical, per_x = per_y/v.aspect;
    for (size_t b = 0; b < frame.batches.size(); ++b) {
        const auto& batch = frame.batches[b];
        if (!can_be_half(batch) || batch.count < 2) continue;
        sprites_.clear();
        double covered = 0;
        for (uint32_t q = batch.first; q < batch.first+batch.count; ++q) {
            Sprite s{0,1,1,-1,-1,q};
            float nearest = v.far;
            for (unsigned k = 0; k < 4; ++k) {
                const Vec3 p = frame.vertices[q*4+k].position;
                const Vec3 d{p.x-v.camera.origin.x,p.y-v.camera.origin.y,p.z-v.camera.origin.z};
                const auto along = [&](int axis) { const Vec3& a = v.camera.axes[axis]; return d.x*a.x+d.y*a.y+d.z*a.z; };
                const float depth = along(0), inverse = 1/std::max(depth,v.near);
                s.depth += depth*.25f;
                nearest = std::min(nearest,depth);
                const float x = along(1)*per_x*inverse, y = along(2)*per_y*inverse;
                s.x0 = std::min(s.x0,x); s.x1 = std::max(s.x1,x); s.y0 = std::min(s.y0,y); s.y1 = std::max(s.y1,y);
            }
            if (nearest < v.near) s.x0 = s.y0 = -1, s.x1 = s.y1 = 1;
            s.x0 = std::max(s.x0,-1.f); s.y0 = std::max(s.y0,-1.f); s.x1 = std::min(s.x1,1.f); s.y1 = std::min(s.y1,1.f);
            if (s.x1 > s.x0 && s.y1 > s.y0) covered += double(s.x1-s.x0)*(s.y1-s.y0)*half_w*half_h;
            else s.x0 = s.x1 = s.y0 = s.y1 = 2;  // not in view: it takes no place
            sprites_.push_back(s);
        }
        if (covered < kFew*v.width*v.height) continue;
        std::stable_sort(sprites_.begin(),sprites_.end(),[](const Sprite& a, const Sprite& c) { return a.depth > c.depth; });
        const size_t kept = parts.size();
        rows_before_ = rows_;
        const int used = used_;
        double in_picture = 0, in_frame = 0;
        bool fits = true;
        for (size_t from = 0, to; fits && from < sprites_.size(); from = to) {
            const float deep = std::max(kThick,kDeep*sprites_[from].depth);
            float x0 = 1, y0 = 1, x1 = -1, y1 = -1;
            double own = 0;
            for (to = from; to < sprites_.size() && sprites_[from].depth-sprites_[to].depth <= deep; ++to) {
                const auto& s = sprites_[to];
                if (s.x0 > 1) continue;
                x0 = std::min(x0,s.x0); y0 = std::min(y0,s.y0); x1 = std::max(x1,s.x1); y1 = std::max(y1,s.y1);
                own += double(s.x1-s.x0)*(s.y1-s.y0)*half_w*half_h;
            }
            if (!(x1 > x0 && y1 > y0)) continue;
            HalfPart p{uint32_t(b),uint32_t(batch.first+from),uint32_t(to-from)};
            const auto left = int(std::floor((x0+1)*half_w*.5f)), top = int(std::floor((1-y1)*half_h*.5f));
            const auto right = int(std::ceil((x1+1)*half_w*.5f)), bottom = int(std::ceil((1-y0)*half_h*.5f));
            p.x = left-1; p.y = top-1;  // a pixel around it: the picture is read between its pixels
            p.w = (right-p.x+1+kTile-1)/kTile*kTile; p.h = (bottom-p.y+1+kTile-1)/kTile*kTile;
            p.depth = std::max((sprites_[from].depth+sprites_[to-1].depth)*.5f,v.near);
            fits = parts.size() < kMost && place(p);
            if (fits) parts.push_back(p);
            in_picture += own*.25;
            in_frame += double(right-left)*(bottom-top)*4;
        }
        if (!fits || in_picture+in_frame > .7*covered) {  // GUESS: the change of the target costs a little too
            parts.resize(kept); rows_ = rows_before_; used_ = used;
            continue;
        }
        taken.push_back({batch.first,batch.count});
        for (size_t i = kept; i < parts.size(); ++i)
            for (uint32_t q = 0; q < parts[i].count; ++q)
                parts[i].bright = std::max(parts[i].bright,frame.vertices[sprites_[parts[i].first-batch.first+q].quad*4].rgb_scale());
        for (const auto& s : sprites_) sorted.insert(sorted.end(),frame.vertices.begin()+s.quad*4,frame.vertices.begin()+s.quad*4+4);
        before += covered; small += in_picture; quads += in_frame;
    }
}

// The corners of the quad that puts a part into the frame. `first` and `second` count tiles of the picture.
inline void join_corners(const HalfPart& p, const VisualView& v, ParticleVertex out[4]) {
    const float high = v.tan_half_vertical*p.depth, wide = high*v.aspect;
    for (uint8_t k = 0; k < 4; ++k) {
        const int right = k&1 ? p.w : 0, down = k&2 ? p.h : 0;
        const float x = (float(p.x+right)*4/v.width-1)*wide, y = (1-float(p.y+down)*4/v.height)*high;
        const auto& [ahead,side,up] = v.camera.axes;
        const Vec3& o = v.camera.origin;
        out[k] = {{o.x+ahead.x*p.depth+side.x*x+up.x*y,o.y+ahead.y*p.depth+side.y*x+up.y*y,o.z+ahead.z*p.depth+side.z*x+up.z*y},
                  {255,255,255,255},uint8_t((p.at_x+right)/HalfPlan::kTile),uint8_t((p.at_y+down)/HalfPlan::kTile),k,0};
    }
}

} // namespace amr::particles
