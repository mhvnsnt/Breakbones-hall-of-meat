#include "core/vfs.h"
#include "vita/me_mark_draw.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

#include "core/me_decal_marks.h"
#include "core/mesh.h"
#include "core/world.h"

namespace amr::vita {

float MarkShine::strength(const float eye[3]) const {
    if (!(power > 0)) return 1.f;
    const float to[3] = {eye[0] - at[0], eye[1] - at[1], eye[2] - at[2]};
    const float far = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    const float along = far > 0 ? std::fabs(to[0] * normal[0] + to[1] * normal[1] + to[2] * normal[2]) / far : 1.f;
    return std::pow(std::max(0.f, 1.f - along), power);
}

namespace {
// Its middle, and the normal of its largest face.
MarkShine shine_of(const DecalMark& mark, size_t first, float power) {
    MarkShine out;
    out.first = uint16_t(first), out.count = uint16_t(mark.corners.size()), out.power = power;
    for (const auto& c : mark.corners) {
        const float share = 1.f / float(mark.corners.size());
        out.at[0] += c.at.x * share, out.at[1] += c.at.y * share, out.at[2] += c.at.z * share;
    }
    float most = 0;
    for (size_t i = 0; i + 2 < mark.corners.size(); i += 3) {
        const auto &a = mark.corners[i].at, &b = mark.corners[i + 1].at, &c = mark.corners[i + 2].at;
        const float p[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, q[3] = {c.x - a.x, c.y - a.y, c.z - a.z};
        const float n[3] = {p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]};
        const float size = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (size <= most) continue;
        most = size;
        for (int k = 0; k < 3; ++k) out.normal[k] = n[k] / size;
    }
    return out;
}
}  // namespace

bool MeMarkDraw::load(World& w, const std::string& dir, std::string& error) {
    auto* marks = w.decal_marks();
    if (!marks || no_bullet_marks) return error = "marks are off", false;
    auto in = amr::vfs::input(dir + "/marks.tsv");
    if (!in) return error = "no marks.tsv", false;
    std::string line, path;
    int cells = 0;
    marks->pictures.clear();
    powers_.clear();
    shine_gain_ = 0;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        int cell = -1;
        if (!std::getline(row, path, '\t') || !(row >> cell)) return error = "marks.tsv: " + line, false;
        if (path == "sheet") {
            across_ = cell;
            if (across_ < 1 || across_ > 64 || !(row >> brightens_)) return error = "marks.tsv: " + line, false;
        } else if (path == "shines") {
            shine_across_ = cell;
            if (shine_across_ < 1 || shine_across_ > 64 || !(row >> shine_gain_)) return error = "marks.tsv: " + line, false;
        } else if (float power = 0; row >> power) {
            if (cell < 0 || cell >= shine_across_ * shine_across_ || !(shine_gain_ > 0)) return error = "marks.tsv: " + line, false;
            powers_.resize(std::max(powers_.size(), size_t(cell) + 1));
            powers_[size_t(cell)] = power;
            marks->pictures[path] = kShines + cell;
            ++cells;
        } else {
            if (cell >= across_ * across_) return error = "marks.tsv: " + line, false;
            cells += cell >= 0;
            marks->pictures[path] = cell;
        }
    }
    if (!cells) return error = "marks.tsv names no picture", false;
    now_.resize(kCorners);
    if (shine_gain_ > 0) shines_.prepare();
    return true;
}

void MeMarkDraw::capture(const World& w) {
    const auto* marks = w.decal_marks();
    hidden_ = !marks;
    if (!marks || revision_ == marks->revision()) return;
    revision_ = marks->revision();
    ++serial_;
    corners_ = 0;
    left_out_ = 0;
    shines_.clear();
    // The factors multiply and the lights add, so the order does not show. It says who stays without room.
    for (const bool light : {false, true}) {
        const int across = light ? shine_across_ : across_;
        const float cell = 1.f / float(across);
        for (auto* mark = marks->newest(); mark; mark = marks->older(*mark)) {
            if (mark->picture < 0 || !mark->shown || (mark->picture >= kShines) != light) continue;
            if (mark->corners.size() > now_.size() - corners_) {
                ++left_out_;
                continue;
            }
            const int place = mark->picture % kShines;
            const float left = float(place % across), top = float(place / across);
            if (light && !shines_.append(shine_of(*mark, corners_, powers_[size_t(place)]))) {
                ++left_out_;
                continue;
            }
            for (const auto& c : mark->corners) {
                SceneVertex v;
                v.x = c.at.x, v.y = c.at.y, v.z = c.at.z;
                v.u = float_to_half((left + std::min(1.f, std::max(0.f, c.u))) * cell);
                v.v = float_to_half((top + std::min(1.f, std::max(0.f, c.v))) * cell);
                static const uint16_t white[4] = {0x3C00, 0x3C00, 0x3C00, 0x3C00};
                std::memcpy(&v.nx, white, sizeof white);
                now_[corners_++] = v;
            }
        }
        if (!light) plain_ = corners_;
    }
}

size_t MeMarkDraw::write(unsigned bank, SceneVertex* out) {
    if (hidden_ || !out) return 0;
    if (bank_serial_[bank & 1] != serial_ && corners_) std::memcpy(out, now_.data(), corners_ * sizeof(SceneVertex));
    bank_serial_[bank & 1] = serial_;
    return corners_;
}

}  // namespace amr::vita
