// The haze toward the sun, the fog of a level and the blur of speed: their values, picture by picture.
#include <algorithm>
#include <cmath>

#include "me_parkour.h"
#include "me_post.h"

namespace amr {
bool MeHaze::shown() const {
    return on && std::sqrt((sun[0]*sun[0] + sun[1]*sun[1]) + sun[2]*sun[2]) > 0.f;
}

void MeHaze::toward_sun(const float eye[3], float out[3]) const {
    const Vec3 to = me_safe_normal_zyx({sun[0] - eye[0], sun[1] - eye[1], sun[2] - eye[2]});
    out[0] = to.x;
    out[1] = to.y;
    out[2] = to.z;
}

// The pixel shader of the haze.
void MeHaze::light(float facing, float distance, float out[3]) const {
    distance = std::min(65535.f, distance);
    const float depth = std::clamp(std::pow(distance / distance_divider, distance_curve), 0.f, 500.f);
    const float angle = std::pow(std::clamp((facing + angle_start) / (1 + angle_start), 0.f, angle_high), angle_curve);
    const float high = distance > far_distance ? far_high : close_high;
    for (int k = 0; k < 3; ++k) out[k] = multiplier * std::min(std::max(angle * color[k] * depth, low), high);
}

// The scene of the PC keeps them sorted (0x00bc3900) and draws the four highest.
void MeHeightFog::add(const MeFogLayer& fog) {
    int at = count;
    while (at > 0 && layer[at - 1].height < fog.height) --at;
    if (at >= most) return;
    count = std::min(count + 1, most);
    for (int i = count - 1; i > at; --i) layer[i] = layer[i - 1];
    layer[at] = fog;
}

int MeHeightFog::terms(float eye_z, Term out[most]) const {
    int made = 0;
    const auto take = [&](int i) {
        const auto& from = layer[i];
        auto& to = out[made++];
        to.top = from.height - eye_z;
        to.low = (i + 1 < count ? layer[i + 1].height : -262144.f) - eye_z;
        to.scale = std::log2(1.f - from.density);
        for (int k = 0; k < 3; ++k) to.light[k] = from.light[k] * float(1 / std::log(2.));
        to.reach = from.reach;
        to.start = std::max(0.f, from.start);
    };
    int i = count - 1;
    for (; i >= 0 && layer[i].height <= eye_z; --i) take(i);
    for (int k = 0; k <= i; ++k) take(k);
    return made;
}

float MeHeightFog::Term::left(float along, float up) const {
    along = std::clamp(along, 1.f, 65535.f);
    if (std::fabs(up) < .001f) up = .001f;
    const float inside = std::fabs(std::clamp(top / up, 0.f, 1.f) - std::clamp(low / up, 0.f, 1.f));
    const float way = std::max(0.f, along - start) * inside;
    return way < reach ? std::exp2(way * scale) : 0.f;
}

void MeSpeedBlur::step(const MeSpeedBlurSettings& s, const float eye[3], const float ahead[3], float seconds) {
    constexpr float full = 720.f;
    const float per_second = 1.f / (seconds > .001f ? seconds : .001f);
    float speed[3], turn[3];
    for (int k = 0; k < 3; ++k) {
        const float moved = s.forced ? s.forced_way[k] : eye[k] - last[k];
        last[k] = eye[k];
        speed[k] = per_second * moved;
        turn[k] = speed[k] - heading[k];
    }
    // The height counts less, and the look pulls the way of the blur to itself.
    const Vec3 way = me_normalized({turn[0], turn[1], turn[2] * .8f});
    const float to[3] = {way.x, way.y, way.z};
    for (int k = 0; k < 3; ++k) {
        speed[k] = std::clamp(speed[k], -full, full);
        heading[k] = (to[k] * .7f + ahead[k] * .3f) * .1f + heading[k];
    }
    const Vec3 away = me_normalized({heading[0], heading[1], heading[2]});
    heading[0] = away.x;
    heading[1] = away.y;
    heading[2] = away.z;
    const float square = (speed[2]*speed[2] + speed[1]*speed[1]) + speed[0]*speed[0];
    const float span = full - s.start_speed;
    const float over = float(std::sqrt(double(square)) - s.start_speed);
    const float now = std::min(span, std::max(0.f, over)) / span;
    strength = now * .2f + strength * .8f;
    const Vec3 way_now = me_safe_normal_zyx({speed[0], speed[1], speed[2]});
    const Vec3 look = me_safe_normal_zyx({ahead[0], ahead[1], ahead[2]});
    facing = (way_now.z*look.z + way_now.y*look.y) + way_now.x*look.x;
}
}  // namespace amr
