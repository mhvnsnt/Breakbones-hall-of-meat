// The colour of the place under the player, for the second light of her arms and legs: docs/engine/rule-character-light.md.
//
// The PC takes a picture of 2 by 2 pixels straight down, 160 degrees wide, from 20 to 1000 below. Four pixels are four lines.
// So only what one of them meets is drawn, into a picture of 32 by 32 in which the lines go through the middle of a pixel.
#pragma once

#include "vita/lightmap_math.h"
#include "vita/second_view.h"

#include <algorithm>
#include <cmath>

namespace amr { namespace vita {

struct PictureBelow {
    static constexpr unsigned kSize = 32, kNear = 7, kFar = 24;  // the row and the column of the four pixels
    static constexpr float kDeep = 1000, kGrey = .215861f;       // CH_Dummy_GREY of the package, until there is a picture
    static constexpr double kFade = .5;

    static SecondView view(const float eye[3]) {
        const float half = std::tan(80*3.14159265f/180);
        Camera c;
        c.x = eye[0], c.y = eye[1], c.z = eye[2];
        c.pitch = -1.5707963f;
        c.fov_y = 2*std::atan(half*.5f/(float(2*kFar + 1)/kSize - 1));
        c.znear = 20, c.zfar = kDeep;
        auto v = second_view(c, kSize, kSize);
        v.blended = false;
        v.lines = half*.5f, v.deep = kDeep;
        return v;
    }

    // The mean of the four pixels, as light. Without an exposure they say nothing.
    static void read(const SmallPicture& p, float out[3]) {
        if (!(p.exposure > 0)) return void(std::fill_n(out, 3, kGrey));
        for (int k = 0; k < 3; ++k) {
            float sum = 0;
            for (const unsigned y : {kNear, kFar}) for (const unsigned x : {kNear, kFar})
                sum += xbox_gamma_to_linear_fast(float(p.pixels[(y*p.width + x)*4 + unsigned(k)])/255);
            out[k] = sum/4/p.exposure;
        }
    }

    // 0x00f96e70: a new one after a second and 245 units. `ask` takes the view and an id, and says no while it is busy.
    template <class Ask> void tick(double now, const float eye[3], const SmallPicture& got, const Ask& ask) {
        if (now < pace.last) pace.made = false, since = now - kFade;  // another game began
        if (waits && got.pixels && got.id == id) {
            float next[3];
            read(got, next);
            if (seen) colour(now, from);
            else std::copy_n(next, 3, from);
            std::copy_n(next, 3, to);
            since = now, seen = true, waits = false;
        }
        if (waits || !pace.due(now, eye)) return;
        if (!ask(view(eye), id + 1)) return;
        ++id, waits = true;
        pace.done(now, eye);
    }

    // 0x00f9f092: the old picture goes over to the new one in half a second.
    void colour(double now, float out[3]) const {
        const float t = float(std::clamp((now - since)/kFade, 0., 1.));
        for (int k = 0; k < 3; ++k) out[k] = from[k] + (to[k] - from[k])*t;
    }

    SecondPace pace{1, 244.949f};
    uint64_t id = 0;
    bool waits = false, seen = false;
    double since = 0;
    float from[3] = {kGrey, kGrey, kGrey}, to[3] = {kGrey, kGrey, kGrey};
};

}}  // namespace amr::vita
