#pragma once
// A flat mirror of a level: a SceneCaptureReflectActor and the surfaces whose material reads its picture at their own
// place on the screen. docs/engine/rule-mirrors-of-a-level.md.
//
// The cook writes the mirror behind the name of a material that no draw uses, "MIRROR=" in vita::MeMaterialLook. The image
// of that material is what the picture is multiplied by.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

namespace amr::me {

struct Mirror {
    float normal[3]{};    // the X axis of the actor
    float place[3]{};     // its Location
    float most = 0;       // MaxUpdateDist: from further away there is no picture. 0: no limit
    float reach = 0;      // FarCullingDistance: nothing further than this is in it
    float rate = 0;       // FrameRate: pictures per second, 0: only one
    bool lit = false;     // the light of the surface falls on the picture too: DiffuseColor, and not EmissiveColor
    bool room = false;    // it has a ReflectionVolume: no picture while the box below is out of sight
    float lo[3]{}, hi[3]{};

    float side(const float* p) const {
        float s = 0;
        for (int k = 0; k < 3; ++k) s += normal[k] * (p[k] - place[k]);
        return s;
    }
    // The PC still draws the picture up to 100 units behind the plane (0x00F9BC80).
    static constexpr float behind = 100;
    bool shows(const float* eye) const {
        if (side(eye) < -behind) return false;
        float d2 = 0;
        for (int k = 0; k < 3; ++k) d2 += (eye[k] - place[k]) * (eye[k] - place[k]);
        return !(most > 0) || d2 <= most * most;
    }

    std::string text() const {
        std::string out;
        const auto put = [&](float v) {
            char one[24];
            std::snprintf(one, sizeof one, "%.9g;", v);
            out += one;
        };
        for (float v : normal) put(v);
        for (float v : place) put(v);
        put(most), put(reach), put(rate), put(lit), put(room);
        if (room) {
            for (float v : lo) put(v);
            for (float v : hi) put(v);
        }
        out.pop_back();
        return out;
    }
    static std::optional<Mirror> read(const std::string& text) {
        float v[17]{};
        int n = 0;
        for (const char* at = text.c_str(); n < 17; ++at) {
            char* end = nullptr;
            v[n] = std::strtof(at, &end);
            if (end == at || !std::isfinite(v[n])) return {};
            ++n;
            at = end;
            if (!*at) break;
            if (*at != ';' || n == 17) return {};
        }
        Mirror m;
        std::copy_n(v, 3, m.normal);
        std::copy_n(v + 3, 3, m.place);
        m.most = v[6], m.reach = v[7], m.rate = v[8], m.lit = v[9] != 0, m.room = v[10] != 0;
        if (n != (m.room ? 17 : 11)) return {};
        std::copy_n(v + 11, 3, m.lo);
        std::copy_n(v + 14, 3, m.hi);
        return m;
    }
};

}  // namespace amr::me
