#pragma once

#include "core/particle_half.h"

namespace amr::vita {

// The reference planner owns private scratch vectors and stable_sort can
// allocate. Keep its layout rules and public result types, but give the
// submission thread its own preallocated workspace. Compare against
// particles::HalfPlan::make in the host smoke test.
struct SmokePlan {
    using Reference = particles::HalfPlan;
    using HalfPart = particles::HalfPart;
    using VisualFrame = particles::VisualFrame;
    using VisualView = particles::VisualView;
    static constexpr int kSide = Reference::kSide, kTile = Reference::kTile;
    static constexpr float kFew = Reference::kFew, kDeep = Reference::kDeep, kThick = Reference::kThick;
    static constexpr size_t kMost = Reference::kMost;

    std::vector<HalfPart> parts;
    std::vector<Reference::Span> taken;
    std::vector<particles::ParticleVertex> sorted;
    double before = 0, small = 0, quads = 0;

    void reserve(size_t quads) {
        parts.reserve(kMost);
        taken.reserve(quads);
        sorted.reserve(quads*4);
        sprites_.reserve(quads);
        rows_.reserve(kMost);
        rows_before_.reserve(kMost);
    }
    void make(const VisualFrame& frame, const VisualView& view);

private:
    static float lower(float a, float b) { return b < a ? b : a; }
    static float upper(float a, float b) { return a < b ? b : a; }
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

inline void SmokePlan::make(const VisualFrame& frame, const VisualView& v) {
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
                const float depth = along(0), inverse = 1/upper(depth,v.near);
                s.depth += depth*.25f;
                nearest = lower(nearest,depth);
                const float x = along(1)*per_x*inverse, y = along(2)*per_y*inverse;
                s.x0 = lower(s.x0,x); s.x1 = upper(s.x1,x); s.y0 = lower(s.y0,y); s.y1 = upper(s.y1,y);
            }
            if (!std::isfinite(s.depth)) break;
            if (nearest < v.near) s.x0 = s.y0 = -1, s.x1 = s.y1 = 1;
            s.x0 = upper(s.x0,-1.f); s.y0 = upper(s.y0,-1.f); s.x1 = lower(s.x1,1.f); s.y1 = lower(s.y1,1.f);
            if (s.x1 > s.x0 && s.y1 > s.y0) covered += double(s.x1-s.x0)*(s.y1-s.y0)*half_w*half_h;
            else s.x0 = s.x1 = s.y0 = s.y1 = 2;  // not in view: it takes no place
            sprites_.push_back(s);
        }
        if (sprites_.size() != batch.count || covered < kFew*v.width*v.height) continue;
        // The original quad index breaks ties in input order without a temporary buffer.
        std::sort(sprites_.begin(),sprites_.end(),[](const Sprite& a, const Sprite& c) {
            return a.depth == c.depth ? a.quad < c.quad : a.depth > c.depth;
        });
        const size_t kept = parts.size();
        rows_before_ = rows_;
        const int used = used_;
        double in_picture = 0, in_frame = 0;
        bool fits = true;
        for (size_t from = 0, to; fits && from < sprites_.size(); from = to) {
            const float deep = upper(kThick,kDeep*sprites_[from].depth);
            float x0 = 1, y0 = 1, x1 = -1, y1 = -1;
            double own = 0;
            for (to = from; to < sprites_.size() && sprites_[from].depth-sprites_[to].depth <= deep; ++to) {
                const auto& s = sprites_[to];
                if (s.x0 > 1) continue;
                x0 = lower(x0,s.x0); y0 = lower(y0,s.y0); x1 = upper(x1,s.x1); y1 = upper(y1,s.y1);
                own += double(s.x1-s.x0)*(s.y1-s.y0)*half_w*half_h;
            }
            if (!(x1 > x0 && y1 > y0)) continue;
            HalfPart p{uint32_t(b),uint32_t(batch.first+from),uint32_t(to-from)};
            const auto left = int(std::floor((x0+1)*half_w*.5f)), top = int(std::floor((1-y1)*half_h*.5f));
            const auto right = int(std::ceil((x1+1)*half_w*.5f)), bottom = int(std::ceil((1-y0)*half_h*.5f));
            p.x = left-1; p.y = top-1;  // a pixel around it: the picture is read between its pixels
            p.w = (right-p.x+1+kTile-1)/kTile*kTile; p.h = (bottom-p.y+1+kTile-1)/kTile*kTile;
            p.depth = upper((sprites_[from].depth+sprites_[to-1].depth)*.5f,v.near);
            fits = parts.size() < kMost && place(p);
            if (fits) parts.push_back(p);
            in_picture += own*.25;
            in_frame += double(right-left)*(bottom-top)*4;
        }
        if (!fits || in_picture+in_frame > .7*covered) {
            parts.resize(kept); rows_ = rows_before_; used_ = used;
            continue;
        }
        taken.push_back({batch.first,batch.count});
        for (size_t i = kept; i < parts.size(); ++i)
            for (uint32_t q = 0; q < parts[i].count; ++q)
                parts[i].bright = upper(parts[i].bright,frame.vertices[sprites_[parts[i].first-batch.first+q].quad*4].rgb_scale());
        for (const auto& s : sprites_) sorted.insert(sorted.end(),frame.vertices.begin()+s.quad*4,frame.vertices.begin()+s.quad*4+4);
        before += covered; small += in_picture; quads += in_frame;
    }
}

} // namespace amr::vita
