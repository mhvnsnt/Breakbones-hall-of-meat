#include "core/vfs.h"
#include "vita/npc_light.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace amr {
namespace vita {
namespace {

constexpr char kMagic[8] = {'A', 'M', 'R', 'P', '1', 0, 0, 0};
constexpr float kRoomStep = 96.0f;  // uu: one probe cell, the room-scale offset

void put_u32(std::vector<uint8_t>* out, uint32_t v) {
    for (int k = 0; k < 4; ++k) out->push_back(uint8_t(v >> (k * 8)));
}
void put_f32(std::vector<uint8_t>* out, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    put_u32(out, bits);
}
uint32_t get_u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}
float get_f32(const uint8_t* p) {
    const uint32_t bits = get_u32(p);
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}

}  // namespace

size_t LightProbeGrid::occupied() const {
    size_t n = 0;
    for (uint8_t c : count)
        if (c) ++n;
    return n;
}

void LightProbeGrid::reset(const float bounds_min_in[3], const float bounds_max_in[3],
                           float cell_size) {
    samples = 0;
    for (int k = 0; k < 3; ++k) {
        bounds_min[k] = std::min(bounds_min_in[k], bounds_max_in[k]);
        bounds_max[k] = std::max(bounds_min_in[k], bounds_max_in[k]);
    }
    float extent[3];
    for (int k = 0; k < 3; ++k) extent[k] = bounds_max[k] - bounds_min[k];
    const float largest = std::max(extent[0], std::max(extent[1], extent[2]));
    // At most 48 cells on the longest axis keeps the dense grid near 120 KB,
    // which is what the device can afford next to the level's own allocations.
    cell = std::max(cell_size, largest / 48.0f);
    if (!(cell > 0.0f)) cell = 64.0f;
    for (int k = 0; k < 3; ++k) {
        const int n = int(std::floor(extent[k] / cell)) + 1;
        dims[k] = std::max(1, std::min(n, 64));
    }
    rgb.assign(size_t(dims[0]) * size_t(dims[1]) * size_t(dims[2]) * 3, 0.0f);
    count.assign(size_t(dims[0]) * size_t(dims[1]) * size_t(dims[2]), 0);
    sample_counts_.assign(count.size(), 0);
}

void LightProbeGrid::add(const float p[3], const float rgb_in[3]) {
    if (sample_counts_.empty()) return;
    int c[3];
    for (int k = 0; k < 3; ++k) {
        const float f = std::floor((p[k] - bounds_min[k]) / cell);
        if (!(f >= 0.0f)) return;
        c[k] = int(f);
        if (c[k] >= dims[k]) {
            // A floating-point position exactly on the far bound lands one cell
            // past the grid; clamp it instead of dropping the sample.
            if (c[k] != dims[k] || p[k] > bounds_max[k] + cell) return;
            c[k] = dims[k] - 1;
        }
    }
    const size_t at = (size_t(c[2]) * size_t(dims[1]) + size_t(c[1])) * size_t(dims[0]) +
                      size_t(c[0]);
    float* dst = &rgb[at * 3];
    for (int k = 0; k < 3; ++k) dst[k] += rgb_in[k];
    count[at] = 1;
    ++sample_counts_[at];
    ++samples;
}

void LightProbeGrid::finalize() {
    for (size_t i = 0; i < sample_counts_.size(); ++i) {
        if (!sample_counts_[i]) continue;
        const float inv = 1.0f / float(sample_counts_[i]);
        for (int k = 0; k < 3; ++k) rgb[i * 3 + size_t(k)] *= inv;
    }
    std::vector<uint32_t>().swap(sample_counts_);
}

bool LightProbeGrid::sample(const float p[3], float out[3]) const {
    if (count.empty() || !samples) return false;
    float cell_pos[3];
    float t[3];
    int base[3];
    for (int k = 0; k < 3; ++k) {
        cell_pos[k] = (p[k] - bounds_min[k]) / cell - 0.5f;
        const float f = std::floor(cell_pos[k]);
        base[k] = int(f);
        t[k] = cell_pos[k] - f;
        base[k] = std::max(-1, std::min(base[k], dims[k] - 1));
    }
    float sum[3] = {0, 0, 0};
    float weight = 0.0f;
    for (int dz = 0; dz < 2; ++dz)
        for (int dy = 0; dy < 2; ++dy)
            for (int dx = 0; dx < 2; ++dx) {
                const int c[3] = {base[0] + dx, base[1] + dy, base[2] + dz};
                if (c[0] < 0 || c[0] >= dims[0] || c[1] < 0 || c[1] >= dims[1] ||
                    c[2] < 0 || c[2] >= dims[2])
                    continue;
                const size_t at = (size_t(c[2]) * size_t(dims[1]) + size_t(c[1])) *
                                      size_t(dims[0]) + size_t(c[0]);
                if (!count[at]) continue;
                const float wx = dx ? t[0] : 1.0f - t[0];
                const float wy = dy ? t[1] : 1.0f - t[1];
                const float wz = dz ? t[2] : 1.0f - t[2];
                const float w = std::max(0.0f, wx * wy * wz);
                if (w <= 0.0f) continue;
                for (int k = 0; k < 3; ++k) sum[k] += rgb[at * 3 + size_t(k)] * w;
                weight += w;
            }
    if (weight > 1e-6f) {
        for (int k = 0; k < 3; ++k) out[k] = sum[k] / weight;
        return true;
    }
    // No occupied corner: take the nearest occupied cell within a few rings.
    int centre[3];
    for (int k = 0; k < 3; ++k)
        centre[k] = std::max(0, std::min(int(std::floor((p[k] - bounds_min[k]) / cell)),
                                         dims[k] - 1));
    for (int ring = 1; ring <= 6; ++ring) {
        float best = 1e30f;
        for (int dz = -ring; dz <= ring; ++dz)
            for (int dy = -ring; dy <= ring; ++dy)
                for (int dx = -ring; dx <= ring; ++dx) {
                    if (std::max(std::abs(dx), std::max(std::abs(dy), std::abs(dz))) != ring)
                        continue;  // only the shell of this ring
                    const int c[3] = {centre[0] + dx, centre[1] + dy, centre[2] + dz};
                    if (c[0] < 0 || c[0] >= dims[0] || c[1] < 0 || c[1] >= dims[1] ||
                        c[2] < 0 || c[2] >= dims[2])
                        continue;
                    const size_t at = (size_t(c[2]) * size_t(dims[1]) + size_t(c[1])) *
                                          size_t(dims[0]) + size_t(c[0]);
                    if (!count[at]) continue;
                    const float d = float(dx * dx + dy * dy + dz * dz);
                    if (d < best) {
                        best = d;
                        for (int k = 0; k < 3; ++k) out[k] = rgb[at * 3 + size_t(k)];
                    }
                }
        if (best < 1e29f) return true;
    }
    // Last resort: the grid mean.
    double mean[3] = {0, 0, 0};
    size_t n = 0;
    for (size_t i = 0; i < count.size(); ++i) {
        if (!count[i]) continue;
        for (int k = 0; k < 3; ++k) mean[k] += double(rgb[i * 3 + size_t(k)]);
        ++n;
    }
    if (!n) return false;
    for (int k = 0; k < 3; ++k) out[k] = float(mean[k] / double(n));
    return true;
}

bool LightProbeGrid::save(const std::string& path, std::string* error) const {
    std::vector<uint8_t> out;
    out.insert(out.end(), kMagic, kMagic + sizeof kMagic);
    put_u32(&out, 1u);
    for (int k = 0; k < 3; ++k) put_u32(&out, uint32_t(dims[k]));
    for (int k = 0; k < 3; ++k) put_f32(&out, bounds_min[k]);
    for (int k = 0; k < 3; ++k) put_f32(&out, bounds_max[k]);
    put_f32(&out, cell);
    put_u32(&out, samples);
    put_u32(&out, uint32_t(occupied()));
    for (int z = 0; z < dims[2]; ++z)
        for (int y = 0; y < dims[1]; ++y)
            for (int x = 0; x < dims[0]; ++x) {
                const size_t at = (size_t(z) * size_t(dims[1]) + size_t(y)) * size_t(dims[0]) +
                                  size_t(x);
                if (!count[at]) continue;
                out.push_back(uint8_t(x & 0xff));
                out.push_back(uint8_t((x >> 8) & 0xff));
                out.push_back(uint8_t(y & 0xff));
                out.push_back(uint8_t((y >> 8) & 0xff));
                out.push_back(uint8_t(z & 0xff));
                out.push_back(uint8_t((z >> 8) & 0xff));
                for (int k = 0; k < 3; ++k) put_f32(&out, rgb[at * 3 + size_t(k)]);
            }
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    const size_t wrote = std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (wrote != out.size()) {
        if (error) *error = "short write " + path;
        return false;
    }
    return true;
}

bool LightProbeGrid::load(const std::string& path, std::string* error) {
    std::FILE* f = amr::vfs::open_stdio(path.c_str());
    if (!f) {
        if (error) *error = "cannot read " + path;
        return false;
    }
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::rewind(f);
    if (size <= 40 || size > 8 * 1024 * 1024) {
        std::fclose(f);
        if (error) *error = "bad probe size " + path;
        return false;
    }
    std::vector<uint8_t> data(static_cast<size_t>(size));
    const size_t got = std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    if (got != data.size() || std::memcmp(data.data(), kMagic, sizeof kMagic) != 0) {
        if (error) *error = "bad probe header " + path;
        return false;
    }
    if (get_u32(&data[8]) != 1u) {
        if (error) *error = "unsupported probe version " + path;
        return false;
    }
    LightProbeGrid grid;
    for (int k = 0; k < 3; ++k) grid.dims[k] = int(get_u32(&data[12 + 4 * k]));
    for (int k = 0; k < 3; ++k) grid.bounds_min[k] = get_f32(&data[24 + 4 * k]);
    for (int k = 0; k < 3; ++k) grid.bounds_max[k] = get_f32(&data[36 + 4 * k]);
    grid.cell = get_f32(&data[48]);
    grid.samples = get_u32(&data[52]);
    const uint32_t occupied = get_u32(&data[56]);
    if (grid.dims[0] <= 0 || grid.dims[1] <= 0 || grid.dims[2] <= 0 || grid.dims[0] > 64 ||
        grid.dims[1] > 64 || grid.dims[2] > 64 || !(grid.cell > 0.0f) || !grid.samples) {
        if (error) *error = "bad probe fields " + path;
        return false;
    }
    const size_t cells = size_t(grid.dims[0]) * size_t(grid.dims[1]) * size_t(grid.dims[2]);
    if (data.size() != 60 + size_t(occupied) * 18 || occupied > cells) {
        if (error) *error = "bad probe cell table " + path;
        return false;
    }
    grid.rgb.assign(cells * 3, 0.0f);
    grid.count.assign(cells, 0);
    std::vector<uint8_t> seen(cells, 0);
    const uint8_t* p = data.data() + 60;
    for (uint32_t i = 0; i < occupied; ++i, p += 18) {
        const int x = int(p[0] | (p[1] << 8)), y = int(p[2] | (p[3] << 8)),
                  z = int(p[4] | (p[5] << 8));
        if (x >= grid.dims[0] || y >= grid.dims[1] || z >= grid.dims[2]) {
            if (error) *error = "probe cell out of range " + path;
            return false;
        }
        const size_t at = (size_t(z) * size_t(grid.dims[1]) + size_t(y)) * size_t(grid.dims[0]) +
                          size_t(x);
        if (seen[at]) {
            std::fprintf(stderr, "npc_light: duplicate probe cell %d,%d,%d in %s\n", x, y, z,
                         path.c_str());
            if (error) *error = "duplicate probe cell " + path;
            return false;
        }
        seen[at] = 1;
        for (int k = 0; k < 3; ++k) grid.rgb[at * 3 + size_t(k)] = get_f32(p + 6 + 4 * k);
        grid.count[at] = 1;
    }
    // The decoded cell table must agree with the header and the grid dims:
    // every occupied cell distinct and in range, one colour triple per cell,
    // and at least one sample behind each occupied cell. Anything else is a
    // torn or foreign file; index into it would be out of bounds.
    if (grid.count.size() != cells || grid.rgb.size() != cells * 3 ||
        grid.occupied() != size_t(occupied) || grid.samples < occupied) {
        std::fprintf(stderr, "npc_light: inconsistent probe cell table (%u cells, %u colors) in %s\n",
                     unsigned(occupied), unsigned(grid.rgb.size()), path.c_str());
        if (error) *error = "bad probe cell table " + path;
        return false;
    }
    *this = std::move(grid);
    return true;
}

CharacterLight character_light_from_grid(const LightProbeGrid& grid, const float center[3],
                                         const float extent[3]) {
    CharacterLight light;
    for (int k = 0; k < 3; ++k) light.direction[k] = k == 2 ? 1.0f : 0.0f;
    if (grid.empty() || !grid.samples) return light;
    // Room scale, not skin scale: a 1-2 m offset samples the light around the
    // actor instead of the single surface it stands on (a white bed sheet under
    // the window would otherwise light a child as brightly as the sheet).
    // Two probe cells is the minimum useful radius.
    float offset[3];
    for (int k = 0; k < 3; ++k)
        offset[k] = std::max(2.0f * kRoomStep, std::fabs(extent[k]) * 1.5f + kRoomStep);
    static const float kAxis[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                                      {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    // [0] is the centre; [1..6] are the axis samples, each with its own unit
    // offset so a failed sample cannot shift the others' direction.
    float samples[7][3];
    int count = 0;
    int axis_of[7] = {-1, -1, -1, -1, -1, -1, -1};
    if (grid.sample(center, samples[count])) {
        axis_of[count] = -1;
        ++count;
    }
    for (int a = 0; a < 6; ++a) {
        float p[3];
        for (int k = 0; k < 3; ++k) p[k] = center[k] + kAxis[a][k] * offset[k];
        if (grid.sample(p, samples[count])) {
            axis_of[count] = a;
            ++count;
        }
    }
    if (!count) return light;
    // One cell can hold an emissive or window texel that would light the whole
    // actor from a single sample. Reject samples above twice the median
    // luminance before averaging: the room's diffuse level is what the original
    // light environment carries, not a lamp's own surface.
    float luminance[7];
    for (int i = 0; i < count; ++i)
        luminance[i] = 0.2126f * samples[i][0] + 0.7152f * samples[i][1] +
                       0.0722f * samples[i][2];
    float sorted[7];
    for (int i = 0; i < count; ++i) sorted[i] = luminance[i];
    for (int i = 1; i < count; ++i)
        for (int j = i; j > 0 && sorted[j] < sorted[j - 1]; --j) {
            const float t = sorted[j];
            sorted[j] = sorted[j - 1];
            sorted[j - 1] = t;
        }
    const float median = sorted[count / 2];
    const float limit = median > 1e-5f ? median * 2.0f : 1e-5f;
    float mean[3] = {0, 0, 0};
    int used = 0;
    for (int i = 0; i < count; ++i) {
        if (luminance[i] > limit) continue;
        for (int k = 0; k < 3; ++k) mean[k] += samples[i][k];
        ++used;
    }
    if (!used) return light;
    for (int k = 0; k < 3; ++k) mean[k] /= float(used);
    // Dominant direction: the sum of the unit sample offsets weighted by how
    // much brighter that side is than the local mean.
    float grad[3] = {0, 0, 0};
    for (int i = 0; i < count; ++i) {
        const int a = axis_of[i];
        if (a < 0) continue;
        if (luminance[i] > limit) continue;
        const float lum = 0.2126f * (samples[i][0] - mean[0]) +
                          0.7152f * (samples[i][1] - mean[1]) +
                          0.0722f * (samples[i][2] - mean[2]);
        for (int k = 0; k < 3; ++k) grad[k] += kAxis[a][k] * lum;
    }
    const float grad_len = std::sqrt(grad[0] * grad[0] + grad[1] * grad[1] + grad[2] * grad[2]);
    const float mean_lum =
        std::max(0.2126f * mean[0] + 0.7152f * mean[1] + 0.0722f * mean[2], 1e-4f);
    for (int k = 0; k < 3; ++k) light.ambient[k] = mean[k];
    if (grad_len > 1e-5f) {
        for (int k = 0; k < 3; ++k) light.direction[k] = grad[k] / grad_len;
        light.strength = std::min(0.55f, 0.6f * grad_len / mean_lum);
    }
    return light;
}

void character_world_normals(const AliceDrawVertex* vertices, size_t vertex_count,
                             const uint16_t* indices, const std::vector<AliceSection>& sections,
                             float* out) {
    if (!vertices || !indices || !out || vertex_count < 3) return;
    // The rule itself lives in alice_file.cpp, because the meshes cache their
    // bind-space normals with it at load time.
    std::vector<float> positions(vertex_count * 3);
    for (size_t i = 0; i < vertex_count; ++i) {
        positions[i * 3 + 0] = vertices[i].x;
        positions[i * 3 + 1] = vertices[i].y;
        positions[i * 3 + 2] = vertices[i].z;
    }
    mesh_smooth_normals(positions.data(), vertex_count, indices, sections, out);
}

uint8_t pack_normal_byte(float c) { return pack_normal_unorm8(c); }

CharacterShade character_shade(const CharacterLight& light) {
    CharacterShade out;
    for (int k = 0; k < 3; ++k) {
        out.ambient[k] = light.ambient[k];
        out.lamp[k] = light.ambient[k] * light.strength;
    }
    out.direction = {light.direction[0], light.direction[1], light.direction[2]};
    out.floor = -1;
    return out;
}

VertexShade vertex_shade(const CharacterShade& s, const MeSecondLight& surface) {
    VertexShade out{};
    out.scale = 1;
    const bool second = surface.share > 0;
    if (second) {
        const float grey = .3f*s.second[0] + .59f*s.second[1] + .11f*s.second[2];
        for (int k = 0; k < 3; ++k) {
            const float ground = s.second[k] + surface.down*(grey - s.second[k]);
            const float sky = s.second[k] + surface.up*(grey - s.second[k]);
            out.ground[k] = ground > 0.f ? ground : 0.f;
            out.sky[k] = surface.share * (sky > 0.f ? sky : 0.f);
        }
    }
    for (int k = 0; k < 3; ++k) {
        float peak = s.ambient[k] + s.lamp[k];
        if (second) {
            // At an edge of half or less only the brighter side can win.
            const float g = out.ground[k], sky = out.sky[k];
            peak += surface.edge <= .5f ? (g < sky ? sky : g) : g + sky;
        }
        if (peak > out.scale) out.scale = peak;
    }
    // A unit scale is common indoors. For brighter draws keep the original
    // divisions: multiplying by a rounded reciprocal can change the varying.
    if (out.scale == 1.f) {
        std::memcpy(out.ambient, s.ambient, sizeof s.ambient);
        std::memcpy(out.lamp, s.lamp, sizeof s.lamp);
    } else {
        for (int k = 0; k < 3; ++k) {
            out.ambient[k] = s.ambient[k] / out.scale;
            out.lamp[k] = s.lamp[k] / out.scale;
            if (second) {
                out.ground[k] /= out.scale;
                out.sky[k] /= out.scale;
            }
        }
    }
    out.ambient[3] = 1;
    out.direction[0] = s.direction.x;
    out.direction[1] = s.direction.y;
    out.direction[2] = s.direction.z;
    out.direction[3] = s.floor;
    out.up[0] = s.up.x;
    out.up[1] = s.up.y;
    out.up[2] = s.up.z;
    out.up[3] = surface.edge;
    return out;
}

void character_vertex_light(const float* normals, size_t vertex_count,
                            const CharacterLight& light, float* out_rgb) {
    if (!out_rgb) return;
    for (size_t i = 0; i < vertex_count; ++i) {
        float ndl = 0.5f;  // a missing normal reads as straight up, like the shader
        if (normals) {
            const float d = normals[i * 3 + 0] * light.direction[0] +
                            normals[i * 3 + 1] * light.direction[1] +
                            normals[i * 3 + 2] * light.direction[2];
            // Only an unordered dot can have a NaN input. Preserve the
            // original clamp for an unordered dot from other causes.
            if (d == d) {
                const float h = d * 0.5f + 0.5f;
                ndl = h > 1.f ? 1.f : h > 0.f ? h : 0.f;
            } else if (!std::isnan(normals[i*3]) && !std::isnan(normals[i*3+1]) &&
                       !std::isnan(normals[i*3+2])) {
                ndl = 0.f;
            }
        }
        const float k = 1.0f + light.strength * (ndl * 2.0f - 1.0f);
        for (int c = 0; c < 3; ++c) out_rgb[i * 3 + size_t(c)] = light.ambient[c] * k;
    }
}

}  // namespace vita
}  // namespace amr
