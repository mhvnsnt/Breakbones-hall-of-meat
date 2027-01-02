// Draws the people of a people file into a picture of me_path_view, by depth, with one of three lights.
#pragma once

#include "me_path_view.h"
#include "me_people_file.h"
#include "vita/me_aircraft.h"

namespace amr::me::path_view {

using CharacterTextures = std::function<const Chain*(const std::string&)>;

// Renderer::draw_body_shadows, before the people: each pixel once, where the surface lies on the floor of the body.
inline void add_shadows(const std::vector<Person>& people, const View& view, Picture& out) {
    const float tx = std::tan(view.fov*3.14159265f/360), ty = tx*out.h/out.w;
    const float cy = std::cos(view.yaw), sy = std::sin(view.yaw), cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    const float fwd[3] = {cy*cp, sy*cp, sp}, right[3] = {-sy, cy, 0}, up[3] = {-cy*sp, -sy*sp, cp};
    for (const auto& person : people) {
        const auto& s = person.shadow;
        if (!s.on) continue;
        const auto height = [&](float x, float y, float z) { return s.plane[0]*x + s.plane[1]*y + s.plane[2]*z - s.plane[3]; };
        const float eye = height(view.eye[0], view.eye[1], view.eye[2]), lamp = height(s.light.x, s.light.y, s.light.z);
        if (eye <= vita::kShadowSlack + 1) continue;
        struct Corner { float x, y, z; };
        std::vector<Corner> seen;
        for (const auto& v : person.vertices) {
            const float t = lamp/(lamp - height(v.x, v.y, v.z));
            const float q[3] = {s.light.x + (v.x-s.light.x)*t - view.eye[0], s.light.y + (v.y-s.light.y)*t - view.eye[1],
                                s.light.z + (v.z-s.light.z)*t - view.eye[2]};
            const float z = q[0]*fwd[0] + q[1]*fwd[1] + q[2]*fwd[2];
            seen.push_back({((q[0]*right[0] + q[1]*right[1])/tx/z + 1)*out.w/2, (1 - (q[0]*up[0] + q[1]*up[1] + q[2]*up[2])/ty/z)*out.h/2, z});
        }
        std::vector<uint8_t> done(out.depth.size());
        for (size_t i = 0; i + 2 < person.shadow_indices.size(); i += 3) {
            const Corner &a = seen.at(person.shadow_indices[i]), &b = seen.at(person.shadow_indices[i+1]), &c = seen.at(person.shadow_indices[i+2]);
            const float area = (b.x-a.x)*(c.y-a.y) - (c.x-a.x)*(b.y-a.y);
            if (a.z < 5 || b.z < 5 || c.z < 5 || std::abs(area) < 1e-6f) continue;
            const int x0 = std::max(0, int(std::min({a.x, b.x, c.x}))), x1 = std::min(out.w-1, int(std::max({a.x, b.x, c.x})));
            const int y0 = std::max(0, int(std::min({a.y, b.y, c.y}))), y1 = std::min(out.h-1, int(std::max({a.y, b.y, c.y})));
            for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                const float px = x+.5f, py = y+.5f;
                const float v = ((px-a.x)*(c.y-a.y) - (c.x-a.x)*(py-a.y))/area, w = ((b.x-a.x)*(py-a.y) - (px-a.x)*(b.y-a.y))/area;
                const size_t pixel = size_t(y)*out.w + x;
                if (v < 0 || w < 0 || v + w > 1 || done[pixel]) continue;
                const float z = 1/((1-v-w)/a.z + v/b.z + w/c.z);
                if (std::abs(eye*(1 - out.depth[pixel]/z)) > vita::kShadowSlack) continue;  // how high the surface is over the plane
                done[pixel] = 1;
                for (int k = 0; k < 3; ++k)  // the picture of the console ends at white, before the shadow comes
                    out.rgb[pixel*3+k] = std::min(1.f, out.rgb[pixel*3+k])*s.frame[k]*s.frame[k];
            }
        }
    }
}

inline void add_people(const std::vector<Person>& people, PeopleLight way, const CharacterTextures& texture,
                       const View& view, Picture& out) {
    const float tx = std::tan(view.fov*3.14159265f/360), ty = tx*out.h/out.w;
    const float cy = std::cos(view.yaw), sy = std::sin(view.yaw), cp = std::cos(view.pitch), sp = std::sin(view.pitch);
    const float fwd[3] = {cy*cp, sy*cp, sp}, right[3] = {-sy, cy, 0}, up[3] = {-cy*sp, -sy*sp, cp};
    vita::MeAircraftSurface aircraft;
    aircraft.update(view.seconds);
    // Finish opaque depth before blending the unlit discs. Do not write their depth.
    for (int pass = 0; pass < 2; ++pass) for (const auto& person : people) {
        if (pass && std::none_of(person.sections.begin(), person.sections.end(), [](const auto& s) {
                return s.flags & (vita::kMeRotorPan | vita::kMeRotorSpin);
            })) continue;
        const PeopleShading shade(person.light, way);
        const Chain* paint[8]{};
        for (size_t j = 0; j < person.paint.size(); ++j) {
            paint[j] = texture(person.paint[j]);
            if (!paint[j] || paint[j]->levels.empty()) throw std::runtime_error("missing reflective paint input");
        }
        struct Corner { float x, y, z, u, v; Vec3 n, eye; };
        std::vector<Corner> seen;
        for (const auto& v : person.vertices) {
            const float q[3] = {v.x-view.eye[0], v.y-view.eye[1], v.z-view.eye[2]};
            const float z = q[0]*fwd[0] + q[1]*fwd[1] + q[2]*fwd[2];
            seen.push_back({((q[0]*right[0] + q[1]*right[1])/tx/z + 1)*out.w/2,
                            (1 - (q[0]*up[0] + q[1]*up[1] + q[2]*up[2])/ty/z)*out.h/2, z, half_to_float(v.u), half_to_float(v.v),
                            {v.nx/127.5f-1, v.ny/127.5f-1, v.nz/127.5f-1}, {}});
            if (paint[0]) {
                const auto* t = reinterpret_cast<const uint8_t*>(&v) + offsetof(vita::AliceDrawVertex,u2);
                const auto unit = [](Vec3 a) {
                    const float l = std::max(1e-6f,std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z));
                    return Vec3{a.x/l,a.y/l,a.z/l};
                };
                const auto x = unit({t[0]/127.5f-1,t[1]/127.5f-1,t[2]/127.5f-1});
                const auto n = unit(seen.back().n);
                const Vec3 y{n.y*x.z-n.z*x.y,n.z*x.x-n.x*x.z,n.x*x.y-n.y*x.x};
                const auto dot = [&](Vec3 a) { return -q[0]*a.x-q[1]*a.y-q[2]*a.z; };
                seen.back().eye = {dot(x),dot(y)*(t[3]/127.5f-1),dot(n)};
            }
        }
        for (const auto& s : person.sections) {
            const bool rotor = s.flags & (vita::kMeRotorPan | vita::kMeRotorSpin);
            if (rotor != (pass == 1) || (!rotor && (s.flags & vita::kAliceTranslucent))) continue;
            const Chain* chain = s.texture.empty() ? nullptr : texture(s.texture);
            const auto& motion = aircraft.motion(s.flags);
            if (rotor && !chain) throw std::runtime_error("missing rotor texture");
            for (uint32_t i = s.first; i + 2 < s.first + s.count; i += 3) {
                const Corner* c[3];
                for (int k = 0; k < 3; ++k) c[k] = &seen.at(person.indices.at(i+k));
                if (c[0]->z < 5 || c[1]->z < 5 || c[2]->z < 5) continue;
                const float area = (c[1]->x-c[0]->x)*(c[2]->y-c[0]->y) - (c[2]->x-c[0]->x)*(c[1]->y-c[0]->y);
                if (std::abs(area) < 1e-6f) continue;
                // The two sides of each Blackhawk disc are separate, oppositely wound
                // triangles. GXM culls clockwise faces (screen y points down).
                if (rotor && !vita::draws_inner_faces(s.flags) && area > 0) continue;
                const int x0 = std::max(0, int(std::floor(std::min({c[0]->x, c[1]->x, c[2]->x}))));
                const int x1 = std::min(out.w-1, int(std::ceil(std::max({c[0]->x, c[1]->x, c[2]->x}))));
                const int y0 = std::max(0, int(std::floor(std::min({c[0]->y, c[1]->y, c[2]->y}))));
                const int y1 = std::min(out.h-1, int(std::ceil(std::max({c[0]->y, c[1]->y, c[2]->y}))));
                float du = 0, dv = 0;  // texture units over one pixel, the same for the whole triangle
                {
                    const float eu = std::hypot(c[1]->u-c[0]->u, c[2]->u-c[0]->u), ev = std::hypot(c[1]->v-c[0]->v, c[2]->v-c[0]->v);
                    const float size = std::sqrt(std::abs(area));
                    du = eu/size, dv = ev/size;
                }
                for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
                    const float px = x+.5f, py = y+.5f;
                    float w[3];
                    w[1] = ((px-c[0]->x)*(c[2]->y-c[0]->y) - (c[2]->x-c[0]->x)*(py-c[0]->y))/area;
                    w[2] = ((c[1]->x-c[0]->x)*(py-c[0]->y) - (px-c[0]->x)*(c[1]->y-c[0]->y))/area;
                    w[0] = 1-w[1]-w[2];
                    if (w[0] < 0 || w[1] < 0 || w[2] < 0) continue;
                    float near_ = 0;
                    for (int k = 0; k < 3; ++k) near_ += w[k] /= c[k]->z;
                    const float z = 1/near_;
                    const size_t pixel = size_t(y)*out.w + x;
                    if (z >= out.depth[pixel]) continue;
                    float u = 0, v = 0, light[3]{}, texel[4] = {.55f, .55f, .55f, 1};
                    Vec3 n{};
                    for (int k = 0; k < 3; ++k) {
                        w[k] *= z;
                        u += w[k]*c[k]->u, v += w[k]*c[k]->v;
                        n.x += w[k]*c[k]->n.x, n.y += w[k]*c[k]->n.y, n.z += w[k]*c[k]->n.z;
                    }
                    if (rotor) {
                        // Differentiate the perspective divide before rotating the UV gradients.
                        // A disc seen edge-on has a much larger footprint along one axis.
                        float a[2]{}, b[2]{};
                        for (int k = 0; k < 3; ++k) {
                            const auto& next = *c[(k+1)%3];
                            const auto& prev = *c[(k+2)%3];
                            const float scale = z / (area * c[k]->z);
                            const float dx = (next.y - prev.y) * scale, dy = (prev.x - next.x) * scale;
                            const float s0 = c[k]->u - u, s1 = c[k]->v - v;
                            const float ru = motion[0]*s0 - motion[1]*s1, rv = motion[1]*s0 + motion[0]*s1;
                            a[0] += dx*ru; a[1] += dy*ru;
                            b[0] += dx*rv; b[1] += dy*rv;
                        }
                        const float xuv = .5f + motion[0]*(u-.5f) - motion[1]*(v-.5f) + motion[2];
                        const float yuv = .5f + motion[1]*(u-.5f) + motion[0]*(v-.5f);
                        chain->sample(xuv, yuv, a, b, texel, s.flags & vita::kMeRotorSpin);
                        for (int k = 0; k < 3; ++k) {
                            auto& dst = out.rgb[pixel*3+k];
                            dst += texel[3] * (texel[k] - dst);
                        }
                        continue;
                    }
                    if (chain) {
                        const float a[2] = {du, 0}, b[2] = {0, dv};
                        chain->sample(u, v, a, b, texel);
                    }
                    if ((s.flags & vita::kAliceMasked) && texel[3] < .5f) continue;
                    if (way == PeopleLight::Exact) shade(n, light, s.second);
                    else for (int k = 0; k < 3; ++k) {  // the console lights the corners
                        float one[3];
                        shade(c[k]->n, one, s.second);
                        for (int j = 0; j < 3; ++j) light[j] += w[k]*one[j];
                    }
                    if (paint[0]) {
                        const float a[2] = {du,0}, b[2] = {0,dv};
                        float normal[4], mask[4], cube[4], eye[3]{};
                        paint[0]->sample(u,v,a,b,normal);
                        paint[1]->sample(u,v,a,b,mask);
                        float dot = 0, len = 0;
                        for (int k = 0; k < 3; ++k) {
                            eye[0] += w[k]*c[k]->eye.x;
                            eye[1] += w[k]*c[k]->eye.y;
                            eye[2] += w[k]*c[k]->eye.z;
                            normal[k] = 2*normal[k]-1;
                            len += normal[k]*normal[k];
                        }
                        for (int k = 0; k < 3; ++k) dot += eye[k]*normal[k];
                        for (int k = 0; k < 3; ++k) eye[k] -= 2*normal[k]*dot/std::max(len,1e-6f);
                        const float x = eye[0], y = eye[2], z = eye[1];
                        const float m = std::max({std::abs(x),std::abs(y),std::abs(z),1e-6f});
                        const int face = std::abs(x) == m ? (x >= 0 ? 0 : 1) :
                                         std::abs(y) == m ? (y >= 0 ? 2 : 3) : (z >= 0 ? 4 : 5);
                        const float sx = face == 0 ? -z : face == 1 ? z : face == 5 ? -x : x;
                        const float sy = face == 2 ? z : face == 3 ? -z : -y;
                        const auto& image = *paint[face+2];
                        const auto& top = image.levels.front();
                        const float edge = .5f/top.w;
                        image.bilinear(top,std::clamp(.5f+.5f*sx/m,edge,1-edge),std::clamp(.5f+.5f*sy/m,edge,1-edge),cube);
                        for (int k = 0; k < 3; ++k) {
                            const float base = std::pow(texel[k],2.2f) + .05f*std::pow(cube[k]*mask[k],2.2f);
                            const float target = vita::loi_tint_channel(s.flags,k,1)*std::min(base+.6f,1.f);
                            out.rgb[pixel*3+k] = (base + person.strength*(target-base))*(light[k]+.1f*person.strength);
                        }
                    } else for (int k = 0; k < 3; ++k)
                        out.rgb[pixel*3+k] = (chain && chain->srgb ? decode_srgb(texel[k]) : texel[k])*light[k];
                    out.depth[pixel] = z;
                    out.added[pixel] = out.covered[pixel] = 0;
                }
            }
        }
    }
}

} // namespace amr::me::path_view
