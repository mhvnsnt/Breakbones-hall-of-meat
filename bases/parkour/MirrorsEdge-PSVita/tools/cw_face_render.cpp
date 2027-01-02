// Host head/face renderer for the CW eye investigation.
//
// It draws SK_AliceL through the *production* character path, not a diffuse
// preview: the vertex program's half-Lambert wrap of the instance probe light
// (tex_char_v.cg) and the fragment program's alpha test, tint, Xbox PWL
// transfer and scene grade (tex_char_f.cg), with render.cpp's two passes
// (opaque + masked first, translucent second) and its per-section flags.
//
// Textures come from the staged `.vtex` containers the console uploads, so the
// sampled bytes are the device bytes. Character light is
// character_light_from_grid() on the same irradiance probe file, sampled around
// the skinned bounds, exactly as Renderer::update_character_light does.
//
//   amr_cw_face_render --packages DIR --vtex DIR --probes FILE --out DIR
//       [--mesh Path] [--anim-set Path] [--anim-seq Name] [--pose-time S]
//       [--camera-loc X Y Z] [--camera-rot pitch yaw] [--fov-h 90]
//       [--actor-loc X Y Z] [--actor-yaw ROT] [--size W H] [--zoom F]
//       [--center X Y Z] [--arms a,b,...] [--shadow-rgb r g b] [--shadow-alpha a]
//
// Arms are the section toggles and the FakeEyeShadow reconstructions tested in
// REPORT-CW. Each arm writes one PNG plus one line of measurements.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/anim.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/material.h"
#include "core/package.h"
#include "core/props.h"
#include "core/skelmesh.h"
#include "core/texture.h"
#include "vita/alice_file.h"
#include "vita/camera.h"
#include "vita/npc_light.h"

namespace {

using amr::AnimSet;
using amr::AnimSequence;
using amr::AnimTrack;
using amr::BoneXform;
using amr::InstanceStats;
using amr::Linker;
using amr::MaterialBlend;
using amr::MaterialInfo;
using amr::Mat4;
using amr::Object;
using amr::Package;
using amr::SkelMesh;
using amr::SkelSection;
using amr::TextureData;
using amr::TextureMip;
using amr::decode_texture_mip;
using amr::instantiate_all;
using amr::load_anim_set;
using amr::load_skeletal_mesh;
using amr::mat4_from_xform;
using amr::mat4_mul;
using amr::mat4_rigid_inverse;
using amr::names;
using amr::read_vita_texture;
using amr::resolve_material;
using amr::sample_track;
using amr::skel_bind_world;
using amr::skin_vertex;
using amr::xform_mul;
using amr::vita::CharacterLight;
using amr::vita::LightProbeGrid;
using amr::vita::alice_actor_matrix;
using amr::vita::camera_vertical_fov;
using amr::vita::character_light_from_grid;

const char* kBasePackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                               "AliceGame"};

constexpr float kPi = 3.14159265358979323846f;
constexpr float kRotToRad = kPi / 32768.0f;
// render.cpp's untextured-material tint (slot < 0).
constexpr float kUntexturedTint = 0.55f;

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
Vec3 vadd(const Vec3& a, const Vec3& b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
Vec3 vsub(const Vec3& a, const Vec3& b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
Vec3 vmul(const Vec3& a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vcross(const Vec3& a, const Vec3& b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
Vec3 vnorm(const Vec3& a) {
    const float l = std::sqrt(vdot(a, a));
    return l > 1e-9f ? vmul(a, 1.0f / l) : v3(0, 0, 1);
}

// --- tex_char_f.cg ----------------------------------------------------------
float encode_xbox_channel(float x) {
    const float a = x * (1023.0f / 255.0f);
    const float b = x * (511.5f / 255.0f) + 32.0f / 255.0f;
    const float c = x * (255.75f / 255.0f) + 64.0f / 255.0f;
    const float d = x * (127.875f / 255.0f) + 128.0f / 255.0f;
    return std::min(1.0f, std::min(std::min(a, b), std::min(c, d)));
}
float decode_xbox_channel(float x) {
    const float a = x * (255.0f / 1023.0f);
    const float b = x * (510.0f / 1023.0f) - 64.0f / 1023.0f;
    const float c = x * (387.0f * 255.0f / (96.0f * 1023.0f)) - 259.0f / 1023.0f;
    const float d = x * (508.0f * 255.0f / (63.0f * 1023.0f)) + 1.0f -
                    508.0f * 255.0f / (63.0f * 1023.0f);
    return std::max(std::max(a, b), std::max(c, d));
}
Vec3 grade_scene(Vec3 c) {
    const float l = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    const float l2 = l * l;
    c.x = c.x * (1.0f + 0.5f * l - l2) + (1.0f - l) * (1.0f - l) * 0.0015f;
    c.y = c.y * (1.0f + 0.5f * l - l2) + (1.0f - l) * (1.0f - l) * 0.0005f;
    c.z = c.z * (1.0f + 0.3f * l - 0.3f * l2) - (1.0f - l) * (1.0f - l) * 0.00005f;
    c.x = std::min(1.0f, std::max(0.0f, c.x));
    c.y = std::min(1.0f, std::max(0.0f, c.y));
    c.z = std::min(1.0f, std::max(0.0f, c.z));
    const float n = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
    return v3(std::min(1.0f, std::max(0.0f, n + 0.65f * (c.x - n))),
              std::min(1.0f, std::max(0.0f, n + 0.65f * (c.y - n))),
              std::min(1.0f, std::max(0.0f, n + 0.65f * (c.z - n))));
}

// --- PNG -------------------------------------------------------------------
uint32_t crc32(const uint8_t* data, size_t n) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return crc ^ 0xFFFFFFFFu;
}
void put_be32(std::vector<uint8_t>* v, uint32_t x) {
    v->push_back(uint8_t(x >> 24));
    v->push_back(uint8_t(x >> 16));
    v->push_back(uint8_t(x >> 8));
    v->push_back(uint8_t(x));
}
void png_chunk(std::vector<uint8_t>* out, const char* type, const std::vector<uint8_t>& data) {
    put_be32(out, uint32_t(data.size()));
    const size_t start = out->size();
    out->insert(out->end(), type, type + 4);
    out->insert(out->end(), data.begin(), data.end());
    put_be32(out, crc32(out->data() + start, out->size() - start));
}
bool write_png(const std::string& path, const std::vector<uint8_t>& rgba, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    std::vector<uint8_t> raw;
    raw.reserve(size_t(height) * (1 + size_t(width) * 4));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0);
        const uint8_t* row = rgba.data() + size_t(y) * size_t(width) * 4;
        raw.insert(raw.end(), row, row + size_t(width) * 4);
    }
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t n = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + n == raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(uint8_t(n & 0xFF));
        zlib.push_back(uint8_t(n >> 8));
        zlib.push_back(uint8_t((~n) & 0xFF));
        zlib.push_back(uint8_t((~n) >> 8));
        zlib.insert(zlib.end(), raw.begin() + long(pos), raw.begin() + long(pos + n));
        pos += n;
    }
    uint32_t a = 1, b = 0;
    for (uint8_t c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    const uint32_t adler = (b << 16) | a;
    zlib.push_back(uint8_t(adler >> 24));
    zlib.push_back(uint8_t(adler >> 16));
    zlib.push_back(uint8_t(adler >> 8));
    zlib.push_back(uint8_t(adler));
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png_chunk(&out, "IHDR", {uint8_t(width >> 24), uint8_t(width >> 16), uint8_t(width >> 8),
                             uint8_t(width), uint8_t(height >> 24), uint8_t(height >> 16),
                             uint8_t(height >> 8), uint8_t(height), 8, 6, 0, 0, 0});
    png_chunk(&out, "IDAT", zlib);
    png_chunk(&out, "IEND", {});
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

// --- textures ---------------------------------------------------------------
struct Level {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

struct Image {
    int w = 0, h = 0;
    bool srgb = false;
    std::vector<Level> levels;  // level 0 is the base
};

// Reads the container exactly as deployed, tail level included, so an arm can
// reproduce the chain the console sampled before the reader dropped it.
bool load_vtex_raw(const std::string& path, Image* out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    unsigned char h[24];
    if (std::fread(h, 1, sizeof h, f) != sizeof h || std::memcmp(h, "VTX1", 4) != 0) {
        std::fclose(f);
        return false;
    }
    const uint16_t mip_count = uint16_t(h[12] | (h[13] << 8));
    const uint16_t name_len = uint16_t(h[14] | (h[15] << 8));
    const uint8_t format = h[6];
    out->srgb = (h[7] & 1) != 0;
    if (mip_count == 0 || mip_count > 64) {
        std::fclose(f);
        return false;
    }
    if (std::fseek(f, long(24 + name_len), SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }
    std::vector<uint8_t> table(size_t(mip_count) * 16);
    if (std::fread(table.data(), 1, table.size(), f) != table.size()) {
        std::fclose(f);
        return false;
    }
    for (size_t i = 0; i < mip_count; ++i) {
        const uint8_t* e = table.data() + i * 16;
        const uint32_t at = uint32_t(e[0]) | (uint32_t(e[1]) << 8) | (uint32_t(e[2]) << 16) |
                            (uint32_t(e[3]) << 24);
        const uint32_t bytes = uint32_t(e[4]) | (uint32_t(e[5]) << 8) | (uint32_t(e[6]) << 16) |
                               (uint32_t(e[7]) << 24);
        TextureMip mip;
        mip.width = int(e[8] | (e[9] << 8));
        mip.height = int(e[10] | (e[11] << 8));
        mip.data.resize(bytes);
        if (std::fseek(f, long(at), SEEK_SET) != 0 ||
            std::fread(mip.data.data(), 1, bytes, f) != bytes) {
            std::fclose(f);
            return false;
        }
        std::vector<uint8_t> rgba;
        std::string err;
        if (!decode_texture_mip(mip, amr::TextureFormat(format), &rgba, &err)) {
            std::fclose(f);
            return false;
        }
        Level level;
        level.w = mip.width;
        level.h = mip.height;
        level.rgba = std::move(rgba);
        out->levels.push_back(std::move(level));
    }
    std::fclose(f);
    out->w = out->levels.front().w;
    out->h = out->levels.front().h;
    return true;
}

bool load_vtex(const std::string& path, bool keep_tail, Image* out) {
    TextureData tex;
    std::string err;
    if (keep_tail) return load_vtex_raw(path, out);
    if (!read_vita_texture(path, &tex, &err) || tex.mips.empty()) return false;
    out->srgb = tex.srgb;
    for (const TextureMip& mip : tex.mips) {
        std::vector<uint8_t> rgba;
        if (!decode_texture_mip(mip, tex.format, &rgba, &err)) break;
        Level level;
        level.w = mip.width;
        level.h = mip.height;
        level.rgba = std::move(rgba);
        out->levels.push_back(std::move(level));
    }
    if (out->levels.empty()) return false;
    if (!keep_tail) {
        // The device chain the fixed reader builds (no all-zero packed tail).
        while (out->levels.size() > 1) {
            bool zero = true;
            for (uint8_t b : out->levels.back().rgba)
                if (b) { zero = false; break; }
            if (!zero) break;
            out->levels.pop_back();
        }
    }
    out->w = out->levels.front().w;
    out->h = out->levels.front().h;
    return true;
}

void sample_bilinear(const Image& img, int level, float u, float v, float out[4]) {
    const Level& lvl = img.levels[size_t(std::max(0, std::min<int>(level, int(img.levels.size()) - 1)))];
    const int iw = lvl.w, ih = lvl.h;
    if (iw <= 0) {
        out[0] = out[1] = out[2] = out[3] = 1.0f;
        return;
    }
    const float x = u * float(iw) - 0.5f;
    const float y = v * float(ih) - 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    auto texel = [&](int tx, int ty, float c[4]) {
        tx = ((tx % iw) + iw) % iw;
        ty = ((ty % ih) + ih) % ih;
        const uint8_t* p = &lvl.rgba[(size_t(ty) * size_t(iw) + size_t(tx)) * 4];
        c[0] = float(p[0]) / 255.0f;
        c[1] = float(p[1]) / 255.0f;
        c[2] = float(p[2]) / 255.0f;
        c[3] = float(p[3]) / 255.0f;
    };
    float c00[4], c10[4], c01[4], c11[4];
    texel(x0, y0, c00);
    texel(x0 + 1, y0, c10);
    texel(x0, y0 + 1, c01);
    texel(x0 + 1, y0 + 1, c11);
    for (int k = 0; k < 4; ++k)
        out[k] = (c00[k] * (1 - fx) + c10[k] * fx) * (1 - fy) +
                 (c01[k] * (1 - fx) + c11[k] * fx) * fy;
}

struct ManifestMaterial {
    std::string name;
    std::string texture;
    int blend = 0;
    bool two_sided = false;
    Image image;
};

struct PosedVertex {
    Vec3 pos;
    Vec3 normal;
    float u = 0, v = 0;
};

struct Arm {
    std::string name;
    bool skin = true, cloth = true, eye = true;
    // FakeEyeShadow: 0 skip, 1 the current untextured alpha-1 draw, 2 the
    // reconstructed low-opacity overlay after the eyes, 3 the naive
    // single-pass order (overlay before the eyeballs, depth write on).
    int shadow = 0;
};

struct Options {
    std::string packages = "../amr-data/packages";
    std::string vtex = "../amr-data/vita-skel-london/textures";
    std::string probes = "../amr-data/vita-textures/irradiance.probes";
    std::string out = "cw-proof";
    std::string mesh = "CH_Alice_Graphic.AliceL.SK_AliceL";
    std::string anim_set = "CH_Alice.AS_AliceL_Movement_MB";
    std::string anim_seq = "AliceL_Idle";
    std::string arms;
    float pose_time = 0.0f;
    float fov_h = 90.0f;
    float zoom = 1.0f;
    float camera_pull = 1.0f;  // scale the given camera distance from --center
    bool look_at_center = false;
    float shadow_rgb[3] = {0.10f, 0.08f, 0.07f};
    float shadow_alpha = 0.35f;
    int width = 640, height = 640;
    bool mips = true;
    bool keep_tail = false;
    bool have_camera = false, have_actor = false, have_center = false;
    Vec3 camera_loc{}, actor_loc{}, center{0, 0, 152.5f};
    int camera_pitch = 0, camera_yaw = 0, actor_yaw = 0;
};

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--vtex") opt.vtex = next();
        else if (a == "--probes") opt.probes = next();
        else if (a == "--out") opt.out = next();
        else if (a == "--mesh") opt.mesh = next();
        else if (a == "--anim-set") opt.anim_set = next();
        else if (a == "--anim-seq") opt.anim_seq = next();
        else if (a == "--pose-time") opt.pose_time = std::stof(next());
        else if (a == "--camera-loc") {
            opt.camera_loc = v3(std::stof(next()), std::stof(next()), std::stof(next()));
            opt.have_camera = true;
        } else if (a == "--camera-rot") {
            opt.camera_pitch = std::stoi(next());
            opt.camera_yaw = std::stoi(next());
        } else if (a == "--fov-h") opt.fov_h = std::stof(next());
        else if (a == "--actor-loc") {
            opt.actor_loc = v3(std::stof(next()), std::stof(next()), std::stof(next()));
            opt.have_actor = true;
        } else if (a == "--actor-yaw") opt.actor_yaw = std::stoi(next());
        else if (a == "--size") {
            opt.width = std::stoi(next());
            opt.height = std::stoi(next());
        } else if (a == "--zoom") opt.zoom = std::stof(next());
        else if (a == "--center") {
            opt.center = v3(std::stof(next()), std::stof(next()), std::stof(next()));
            opt.have_center = true;
        } else if (a == "--arms") opt.arms = next();
        else if (a == "--mips") opt.mips = std::stoi(next()) != 0;
        else if (a == "--tail") opt.keep_tail = std::stoi(next()) != 0;
        else if (a == "--camera-pull") opt.camera_pull = std::stof(next());
        else if (a == "--look-at-center") opt.look_at_center = std::stoi(next()) != 0;
        else if (a == "--shadow-rgb") {
            opt.shadow_rgb[0] = std::stof(next());
            opt.shadow_rgb[1] = std::stof(next());
            opt.shadow_rgb[2] = std::stof(next());
        } else if (a == "--shadow-alpha") opt.shadow_alpha = std::stof(next());
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }

    Linker lk;
    for (const char* name : kBasePackages) {
        std::string err;
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", Package::Mode::kWhole, &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);

    Object* mesh_object = lk.find(opt.mesh);
    SkelMesh mesh;
    std::string err;
    if (!mesh_object || !load_skeletal_mesh(lk, mesh_object, &mesh, &err)) {
        std::fprintf(stderr, "mesh: %s\n", err.c_str());
        return 1;
    }

    std::vector<ManifestMaterial> materials(mesh.materials.size());
    for (size_t i = 0; i < mesh.materials.size(); ++i) {
        const MaterialInfo info = resolve_material(lk, mesh.materials[i]);
        ManifestMaterial& m = materials[i];
        m.name = info.name;
        m.texture = info.texture_name;
        m.blend = int(info.blend);
        m.two_sided = info.two_sided;
        if (!m.texture.empty()) {
            const std::string path = opt.vtex + "/" + m.texture + ".vtex";
            if (!load_vtex(path, opt.keep_tail, &m.image))
                std::fprintf(stderr, "texture %s missing (%s)\n", m.texture.c_str(), path.c_str());
        }
    }

    Object* set_object = lk.find(opt.anim_set);
    AnimSet set;
    if (!set_object || !load_anim_set(lk, set_object, &set, &err)) {
        std::fprintf(stderr, "anim set: %s\n", err.c_str());
        return 1;
    }
    int sequence = -1;
    for (size_t i = 0; i < set.sequences.size(); ++i)
        if (set.sequences[i].name == opt.anim_seq) sequence = int(i);
    if (sequence < 0) {
        std::fprintf(stderr, "sequence %s not in %s\n", opt.anim_seq.c_str(), opt.anim_set.c_str());
        return 1;
    }
    const AnimSequence& seq = set.sequences[size_t(sequence)];
    float seq_time = opt.pose_time;
    if (seq.length > 1e-4f) seq_time = std::fmod(seq_time, seq.length);

    std::vector<BoneXform> local(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) local[i] = mesh.bones[i].ref;
    size_t matched = 0;
    for (size_t i = 0; i < set.bone_names.size() && i < seq.tracks.size(); ++i) {
        int bone = -1;
        if (i < mesh.bones.size() && mesh.bones[i].name == set.bone_names[i]) bone = int(i);
        if (bone < 0) {
            for (size_t b = 0; b < mesh.bones.size(); ++b)
                if (mesh.bones[b].name == set.bone_names[i]) {
                    bone = int(b);
                    break;
                }
        }
        if (bone < 0) continue;
        const AnimTrack& track = seq.tracks[i];
        if (track.pos.empty() && track.rot.empty()) continue;
        sample_track(track, seq_time, seq.length, true, &local[size_t(bone)].pos,
                     &local[size_t(bone)].rot);
        ++matched;
    }
    std::vector<BoneXform> world(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        if (mesh.bones[i].parent >= 0 && size_t(mesh.bones[i].parent) < i)
            world[i] = xform_mul(world[size_t(mesh.bones[i].parent)], local[i]);
        else
            world[i] = local[i];
    }
    std::vector<BoneXform> bind;
    skel_bind_world(mesh, &bind);
    std::vector<Mat4> skin(mesh.bones.size());
    for (size_t i = 0; i < mesh.bones.size(); ++i)
        skin[i] = mat4_mul(mat4_from_xform(world[i]), mat4_rigid_inverse(mat4_from_xform(bind[i])));

    Vec3 feet = opt.actor_loc;
    if (opt.have_actor) feet.z -= 78.0f;
    const Mat4 actor =
        alice_actor_matrix(amr::Vec3{feet.x, feet.y, feet.z}, opt.actor_yaw);

    auto actor_point = [&](const amr::Vec3& in) {
        return v3(in.x * actor.m[0] + in.y * actor.m[4] + in.z * actor.m[8] + actor.m[12],
                  in.x * actor.m[1] + in.y * actor.m[5] + in.z * actor.m[9] + actor.m[13],
                  in.x * actor.m[2] + in.y * actor.m[6] + in.z * actor.m[10] + actor.m[14]);
    };
    std::vector<PosedVertex> verts(mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        amr::Vec3 p, n;
        skin_vertex(mesh.vertices[i], skin, &p, &n);
        PosedVertex& pv = verts[i];
        pv.pos = actor_point(p);
        pv.normal = vnorm(v3(n.x * actor.m[0] + n.y * actor.m[4] + n.z * actor.m[8],
                             n.x * actor.m[1] + n.y * actor.m[5] + n.z * actor.m[9],
                             n.x * actor.m[2] + n.y * actor.m[6] + n.z * actor.m[10]));
        pv.u = mesh.vertices[i].u;
        pv.v = mesh.vertices[i].v;
    }

    LightProbeGrid grid;
    std::string gerr;
    if (!grid.load(opt.probes, &gerr))
        std::fprintf(stderr, "probes %s: %s\n", opt.probes.c_str(), gerr.c_str());
    Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const PosedVertex& pv : verts) {
        lo.x = std::min(lo.x, pv.pos.x); lo.y = std::min(lo.y, pv.pos.y); lo.z = std::min(lo.z, pv.pos.z);
        hi.x = std::max(hi.x, pv.pos.x); hi.y = std::max(hi.y, pv.pos.y); hi.z = std::max(hi.z, pv.pos.z);
    }
    const float centre[3] = {(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f};
    const float extent[3] = {(hi.x - lo.x) * 0.5f, (hi.y - lo.y) * 0.5f, (hi.z - lo.z) * 0.5f};
    const CharacterLight light = character_light_from_grid(grid, centre, extent);

    Vec3 eye, fwd, right, up;
    const float aspect = float(opt.width) / float(opt.height);
    const float fov_y = camera_vertical_fov(opt.fov_h, aspect);
    if (opt.have_camera) {
        eye = opt.camera_loc;
        if (opt.have_center && opt.camera_pull != 1.0f) {
            const Vec3 back = vsub(eye, opt.center);
            eye = vadd(opt.center, vmul(back, opt.camera_pull));
        }
        const float cp = std::cos(opt.camera_pitch * kRotToRad);
        const float sp = std::sin(opt.camera_pitch * kRotToRad);
        const float cy = std::cos(opt.camera_yaw * kRotToRad);
        const float sy = std::sin(opt.camera_yaw * kRotToRad);
        fwd = v3(cy * cp, sy * cp, sp);
        if (opt.look_at_center && opt.have_center) fwd = vnorm(vsub(opt.center, eye));
        right = vnorm(vcross(v3(0, 0, 1), fwd));
        up = vcross(fwd, right);
    } else {
        Vec3 face = v3(0, 1, 0);
        if (opt.have_actor) {
            // The mesh's bind facing is +Y; the actor yaw maps it to the pawn's
            // forward (+X at yaw 0).
            const float yaw = float(opt.actor_yaw) * kRotToRad;
            face = v3(std::cos(yaw), std::sin(yaw), 0.0f);
        }
        const Vec3 target = opt.have_center ? opt.center : v3(centre[0], centre[1], centre[2]);
        const float dist = 92.0f / std::max(0.15f, opt.zoom);
        eye = vadd(target, vmul(face, dist));
        fwd = vnorm(vsub(target, eye));
        right = vnorm(vcross(v3(0, 0, 1), fwd));
        up = vcross(fwd, right);
    }
    const float focal = float(opt.height) * 0.5f / std::tan(fov_y * 0.5f);

    // vColor = uAmbient * (1 + strength * (2 halfLambert - 1)), per vertex.
    std::vector<Vec3> vcolor(verts.size());
    for (size_t i = 0; i < verts.size(); ++i) {
        const Vec3 d = verts[i].normal;
        const float dot = d.x * light.direction[0] + d.y * light.direction[1] + d.z * light.direction[2];
        const float ndl = std::min(1.0f, std::max(0.0f, dot * 0.5f + 0.5f));
        const float k = 1.0f + light.strength * (ndl * 2.0f - 1.0f);
        vcolor[i] = v3(light.ambient[0] * k, light.ambient[1] * k, light.ambient[2] * k);
    }

    std::vector<Arm> arms;
    auto arm_by_name = [&](const std::string& n, Arm* a) {
        a->name = n;
        if (n == "all-current") a->shadow = 1;
        else if (n == "all-no-shadow") a->shadow = 0;
        else if (n == "all-overlay") a->shadow = 2;
        else if (n == "all-overlay-before") a->shadow = 3;
        else if (n == "skin") a->cloth = a->eye = false;
        else if (n == "cloth") a->skin = a->eye = false;
        else if (n == "eye") { a->skin = a->cloth = false; }
        else if (n == "shadow") { a->skin = a->cloth = a->eye = false; a->shadow = 1; }
        else return false;
        return true;
    };
    if (!opt.arms.empty()) {
        std::string cur;
        for (size_t i = 0; i <= opt.arms.size(); ++i) {
            if (i == opt.arms.size() || opt.arms[i] == ',') {
                if (!cur.empty()) {
                    Arm a;
                    if (!arm_by_name(cur, &a)) {
                        std::fprintf(stderr, "unknown arm %s\n", cur.c_str());
                        return 2;
                    }
                    arms.push_back(a);
                }
                cur.clear();
            } else
                cur.push_back(opt.arms[i]);
        }
    } else {
        for (const char* n : {"all-current", "skin", "cloth", "eye", "shadow", "all-no-shadow",
                              "all-overlay", "all-overlay-before"}) {
            Arm a;
            arm_by_name(n, &a);
            arms.push_back(a);
        }
    }

    std::fprintf(stderr,
                 "mesh %s: %zu verts, %zu sections; pose %s@%.3fs matched %zu tracks; light "
                 "ambient %.3f %.3f %.3f dir %.2f %.2f %.2f strength %.3f probes %u\n",
                 mesh.name.c_str(), mesh.vertices.size(), mesh.sections.size(),
                 opt.anim_seq.c_str(), double(seq_time), matched, double(light.ambient[0]),
                 double(light.ambient[1]), double(light.ambient[2]), double(light.direction[0]),
                 double(light.direction[1]), double(light.direction[2]), double(light.strength),
                 grid.samples);

    // Screen quad for the eye section (measurement box: the eye sockets).
    int eye_minx = 0, eye_maxx = 0, eye_miny = 0, eye_maxy = 0;
    bool have_eye_box = false;
    for (const SkelSection& s : mesh.sections) {
        if (s.material_index < 0 || size_t(s.material_index) >= materials.size()) continue;
        if (materials[size_t(s.material_index)].name.find("Eye_XXX") == std::string::npos) continue;
        for (uint32_t i = 0; i < s.index_count; ++i) {
            const uint32_t vi = mesh.indices[s.first_index + i];
            if (vi >= verts.size()) continue;
            const Vec3 rel = vsub(verts[vi].pos, eye);
            const float zv = vdot(rel, fwd);
            if (zv < 1.0f) continue;
            const int x = int(float(opt.width) * 0.5f + (vdot(rel, right) / zv) * focal);
            const int y = int(float(opt.height) * 0.5f - (vdot(rel, up) / zv) * focal);
            if (!have_eye_box) {
                eye_minx = eye_maxx = x;
                eye_miny = eye_maxy = y;
                have_eye_box = true;
            } else {
                eye_minx = std::min(eye_minx, x);
                eye_maxx = std::max(eye_maxx, x);
                eye_miny = std::min(eye_miny, y);
                eye_maxy = std::max(eye_maxy, y);
            }
        }
    }

    for (const Arm& arm : arms) {
        std::vector<uint8_t> color(size_t(opt.width) * size_t(opt.height) * 4);
        for (int y = 0; y < opt.height; ++y) {
            const float t = float(y) / float(opt.height);
            const uint8_t r = uint8_t(38 - 10 * t), g = uint8_t(42 - 10 * t),
                          b = uint8_t(46 - 10 * t);
            for (int x = 0; x < opt.width; ++x) {
                uint8_t* p = &color[(size_t(y) * size_t(opt.width) + size_t(x)) * 4];
                p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
            }
        }
        std::vector<float> depth(size_t(opt.width) * size_t(opt.height), 1e30f);
        int triangles = 0;
        long long eye_level_sum = 0;
        size_t eye_level_n = 0;
        long long lod_sum[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        long long lod_n[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        bool lod_seen[8] = {false, false, false, false, false, false, false, false};

        auto is_shadow_name = [&](const ManifestMaterial* m) {
            return m && m->name.find("FakeEyeShadow") != std::string::npos;
        };
        auto is_eye_ball = [&](const ManifestMaterial* m) {
            return m && m->name.find("Eye_XXX") != std::string::npos;
        };

        auto draw_section = [&](const SkelSection& s, bool translucent, Vec3 tint,
                                float alpha_override, bool depth_write) {
            const ManifestMaterial* m =
                (s.material_index >= 0 && size_t(s.material_index) < materials.size())
                    ? &materials[size_t(s.material_index)]
                    : nullptr;
            const float cutoff = (m && m->blend == int(MaterialBlend::Masked)) ? 0.5f : -1.0f;
            for (uint32_t i = 0; i + 2 < s.index_count; i += 3) {
                const uint32_t base = s.first_index + i;
                if (size_t(base) + 2 >= mesh.indices.size()) break;
                Vec3 wp[3];
                float uu[3], vv[3], iw[3];
                bool ok = true;
                for (int k = 0; k < 3; ++k) {
                    const uint32_t vi = mesh.indices[base + uint32_t(k)];
                    if (vi >= verts.size()) { ok = false; break; }
                    wp[k] = verts[vi].pos;
                    uu[k] = verts[vi].u;
                    vv[k] = verts[vi].v;
                }
                if (!ok) continue;
                float sx[3], sy[3];
                for (int k = 0; k < 3; ++k) {
                    const Vec3 rel = vsub(wp[k], eye);
                    const float zv = vdot(rel, fwd);
                    if (zv < 1.0f) { ok = false; break; }
                    sx[k] = float(opt.width) * 0.5f + (vdot(rel, right) / zv) * focal;
                    sy[k] = float(opt.height) * 0.5f - (vdot(rel, up) / zv) * focal;
                    iw[k] = 1.0f / zv;
                }
                if (!ok) continue;
                const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) -
                                   (sx[2] - sx[0]) * (sy[1] - sy[0]);
                if (std::fabs(area) < 1e-7f) continue;
                const int minx = std::max(0, int(std::floor(std::min({sx[0], sx[1], sx[2]}))));
                const int maxx = std::min(opt.width - 1, int(std::ceil(std::max({sx[0], sx[1], sx[2]}))));
                const int miny = std::max(0, int(std::floor(std::min({sy[0], sy[1], sy[2]}))));
                const int maxy = std::min(opt.height - 1, int(std::ceil(std::max({sy[0], sy[1], sy[2]}))));
                if (minx > maxx || miny > maxy) continue;
                // Texture LOD as the GXM sampler sees it: the UV footprint of
                // one pixel from the triangle's screen-space UV gradient.
                const float inv_area = 1.0f / area;
                const float dudx = ((uu[1] - uu[0]) * (sy[2] - sy[0]) -
                                    (uu[2] - uu[0]) * (sy[1] - sy[0])) * inv_area;
                const float dudy = ((uu[2] - uu[0]) * (sx[1] - sx[0]) -
                                    (uu[1] - uu[0]) * (sx[2] - sx[0])) * inv_area;
                const float dvdx = ((vv[1] - vv[0]) * (sy[2] - sy[0]) -
                                    (vv[2] - vv[0]) * (sy[1] - sy[0])) * inv_area;
                const float dvdy = ((vv[2] - vv[0]) * (sx[1] - sx[0]) -
                                    (vv[1] - vv[0]) * (sx[2] - sx[0])) * inv_area;
                int level = 0;
                if (opt.mips && m && !m->image.levels.empty()) {
                    const float tw = float(m->image.w), th = float(m->image.h);
                    const float footprint = std::max(std::sqrt(dudx * dudx + dudy * dudy) * tw,
                                                     std::sqrt(dvdx * dvdx + dvdy * dvdy) * th);
                    if (footprint > 1.0f)
                        level = int(std::floor(std::log2(footprint) + 0.5f));
                    level = std::max(0, std::min(level, int(m->image.levels.size()) - 1));
                }
                ++triangles;
                if (is_eye_ball(m)) { eye_level_sum += level; ++eye_level_n; }
                if (m && s.material_index >= 0 && s.material_index < 8) {
                    lod_sum[s.material_index] += level;
                    ++lod_n[s.material_index];
                    lod_seen[s.material_index] = true;
                }
                for (int y = miny; y <= maxy; ++y) {
                    for (int x = minx; x <= maxx; ++x) {
                        const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                        const float w0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                        const float w1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                        const float w2 = 1.0f - w0 - w1;
                        if (w0 < -1e-4f || w1 < -1e-4f || w2 < -1e-4f) continue;
                        const float invw = w0 * iw[0] + w1 * iw[1] + w2 * iw[2];
                        if (invw <= 0.0f) continue;
                        const float z = 1.0f / invw;
                        const size_t at = size_t(y) * size_t(opt.width) + size_t(x);
                        if (z > depth[at]) continue;
                        const float u = (w0 * uu[0] * iw[0] + w1 * uu[1] * iw[1] + w2 * uu[2] * iw[2]) / invw;
                        const float v = (w0 * vv[0] * iw[0] + w1 * vv[1] * iw[1] + w2 * vv[2] * iw[2]) / invw;
                        float texel[4] = {1, 1, 1, 1};
                        if (m && m->image.w > 0) sample_bilinear(m->image, level, u, v, texel);
                        if (texel[3] < cutoff) continue;
                        const int vi0 = mesh.indices[base + 0];
                        const int vi1 = mesh.indices[base + 1];
                        const int vi2 = mesh.indices[base + 2];
                        const float wa = w0 * iw[0] / invw, wb = w1 * iw[1] / invw,
                                    wc = w2 * iw[2] / invw;
                        const Vec3 lv = vadd(vadd(vmul(vcolor[size_t(vi0)], wa),
                                                  vmul(vcolor[size_t(vi1)], wb)),
                                             vmul(vcolor[size_t(vi2)], wc));
                        Vec3 outc;
                        if (m && m->image.srgb) {
                            outc = grade_scene(
                                v3(encode_xbox_channel(decode_xbox_channel(texel[0]) * lv.x * tint.x),
                                   encode_xbox_channel(decode_xbox_channel(texel[1]) * lv.y * tint.y),
                                   encode_xbox_channel(decode_xbox_channel(texel[2]) * lv.z * tint.z)));
                        } else {
                            outc = grade_scene(v3(texel[0] * lv.x * tint.x,
                                                  texel[1] * lv.y * tint.y,
                                                  texel[2] * lv.z * tint.z));
                        }
                        const float src_a = alpha_override >= 0.0f ? alpha_override : texel[3];
                        uint8_t* p = &color[at * 4];
                        if (translucent) {
                            const float ia = 1.0f - src_a;
                            p[0] = uint8_t(std::min(255.0f, std::max(0.0f,
                                        outc.x * 255.0f * src_a + float(p[0]) * ia)));
                            p[1] = uint8_t(std::min(255.0f, std::max(0.0f,
                                        outc.y * 255.0f * src_a + float(p[1]) * ia)));
                            p[2] = uint8_t(std::min(255.0f, std::max(0.0f,
                                        outc.z * 255.0f * src_a + float(p[2]) * ia)));
                        } else {
                            p[0] = uint8_t(std::min(255.0f, std::max(0.0f, outc.x * 255.0f)));
                            p[1] = uint8_t(std::min(255.0f, std::max(0.0f, outc.y * 255.0f)));
                            p[2] = uint8_t(std::min(255.0f, std::max(0.0f, outc.z * 255.0f)));
                        }
                        p[3] = 255;
                        if (depth_write) depth[at] = z;
                    }
                }
            }
        };

        // render.cpp order: opaque + masked in section order (depth write on),
        // then translucent sections (depth write off).
        for (const SkelSection& s : mesh.sections) {
            const ManifestMaterial* m =
                (s.material_index >= 0 && size_t(s.material_index) < materials.size())
                    ? &materials[size_t(s.material_index)]
                    : nullptr;
            const bool shadow = is_shadow_name(m);
            if (shadow && arm.shadow == 0) continue;
            if (shadow && arm.shadow == 3) {
                // Naive single pass: the overlay is drawn where it appears in
                // the section list, with depth write on, so the eyeballs behind
                // it are depth-rejected.
                draw_section(s, true, v3(opt.shadow_rgb[0], opt.shadow_rgb[1], opt.shadow_rgb[2]),
                             opt.shadow_alpha, true);
                continue;
            }
            if (shadow) continue;  // arms 1 and 2 draw it in the second pass
            if (m && m->blend == int(MaterialBlend::Translucent)) continue;
            if (!is_eye_ball(m) && !arm.skin && !arm.cloth) continue;
            if (is_eye_ball(m) && !arm.eye) continue;
            if (!is_eye_ball(m) && m && m->name.find("Skin") != std::string::npos && !arm.skin) continue;
            if (!is_eye_ball(m) && m && m->name.find("Cloth") != std::string::npos && !arm.cloth) continue;
            const Vec3 tint = (m && m->image.w > 0) ? v3(1, 1, 1)
                                                   : v3(kUntexturedTint, kUntexturedTint, kUntexturedTint);
            draw_section(s, false, tint, -1.0f, true);
        }
        if (arm.shadow == 1 || arm.shadow == 2) {
            const Vec3 tint = arm.shadow == 1
                                  ? v3(kUntexturedTint, kUntexturedTint, kUntexturedTint)
                                  : v3(opt.shadow_rgb[0], opt.shadow_rgb[1], opt.shadow_rgb[2]);
            const float alpha = arm.shadow == 1 ? -1.0f : opt.shadow_alpha;
            for (const SkelSection& s : mesh.sections) {
                const ManifestMaterial* m =
                    (s.material_index >= 0 && size_t(s.material_index) < materials.size())
                        ? &materials[size_t(s.material_index)]
                        : nullptr;
                if (!is_shadow_name(m)) continue;
                draw_section(s, true, tint, alpha, false);
            }
        }

        double luma = 0.0, eye_luma = 0.0;
        size_t pixels = 0, dark = 0, eye_pixels = 0;
        for (int y = 0; y < opt.height; ++y) {
            for (int x = 0; x < opt.width; ++x) {
                const uint8_t* p = &color[(size_t(y) * size_t(opt.width) + size_t(x)) * 4];
                const double l = 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
                luma += l;
                ++pixels;
                if (l < 24.0) ++dark;
                if (have_eye_box && x >= eye_minx && x <= eye_maxx && y >= eye_miny &&
                    y <= eye_maxy) {
                    eye_luma += l;
                    ++eye_pixels;
                }
            }
        }
        for (int m = 0; m < 8; ++m)
            if (lod_seen[m] && lod_n[m])
                std::printf("  material %d lod %.2f over %lld triangles\n", m,
                            double(lod_sum[m]) / double(lod_n[m]), lod_n[m]);
        const std::string path = opt.out + "/" + arm.name + ".png";
        write_png(path, color, opt.width, opt.height);
        std::printf("%-20s tris %6d  mean luma %6.2f  luma<24 %5.2f%%  eye box luma %6.2f  "
                    "eye lod %.2f  %s\n",
                    arm.name.c_str(), triangles, pixels ? luma / double(pixels) : 0.0,
                    pixels ? 100.0 * double(dark) / double(pixels) : 0.0,
                    eye_pixels ? eye_luma / double(eye_pixels) : -1.0,
                    eye_level_n ? double(eye_level_sum) / double(eye_level_n) : -1.0,
                    path.c_str());
    }
    return 0;
}
