// Host tool: converts the three diffuse textures named by `alice.vsk` into the
// Vita container, and checks the mesh/animation files the Vita game mode reads
// (docs/VITA_RENDER.md, docs/SKELETAL.md).
//
//   amr_alice_assets [options]
//     --packages DIR   package folder   (../amr-data/packages)
//     --tfc DIR        texture caches   (../mac-run/game/AliceGame/CookedXenon)
//     --skel DIR       VSK/VAN folder   (../amr-data/vita-skel)
//     --out DIR        .vtex output     (<skel>/textures)
//                      generated hair textures (AliceLHair_DM / AliceWHair_DM)
//                      are validated, and copied here from <skel>/textures
//                      when --out is another folder
//     --cap N          largest kept dimension (512)
//     --list           inventory only, write nothing
//
// The texture objects live in AliceGame (the pawn's material instances name
// them), so this reads the same seven script packages as amr_skel and writes
// only under --out.
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "core/anim.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/names.h"
#include "core/texture.h"
#include "vita/alice_file.h"

using namespace amr;

namespace {

struct Options {
    std::string packages = "../amr-data/packages";
    std::string tfc = "../mac-run/game/AliceGame/CookedXenon";
    std::string skel = "../amr-data/vita-skel";
    std::string out;
    int cap = 512;
    bool list_only = false;
};

const char* kPackages[] = {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI",
                           "Kynapse", "AliceGame"};

// A generated .vtex the hair mesh names must be a readable VTX1 container whose
// every level carries exactly the payload its format and size need; anything
// less makes the Vita renderer fall back to a solid white strand texture.
bool check_generated_vtex(const std::string& path, const std::string& name,
                          std::string* error) {
    TextureData tex;
    std::string why;
    if (!read_vita_texture(path, &tex, &why)) {
        *error = path + ": " + why;
        return false;
    }
    if (tex.mips.empty() || tex.name != name) {
        *error = path + ": container names '" + tex.name + "', expected " + name;
        return false;
    }
    for (size_t i = 0; i < tex.mips.size(); ++i) {
        const TextureMip& m = tex.mips[i];
        const size_t want = vita_texture_level_bytes(uint8_t(tex.format), m.width, m.height);
        if (want == 0 || m.data.size() != want) {
            *error = path + ": level " + std::to_string(i) + " holds " +
                     std::to_string(m.data.size()) + " B, its format needs " +
                     std::to_string(want) + " B";
            return false;
        }
    }
    return true;
}

bool same_directory(const std::string& a, const std::string& b) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(a, ec) && fs::exists(b, ec)) {
        const bool eq = fs::equivalent(a, b, ec);
        if (!ec) return eq;
    }
    ec.clear();
    const fs::path ca = fs::weakly_canonical(fs::absolute(a, ec), ec);
    const fs::path cb = fs::weakly_canonical(fs::absolute(b, ec), ec);
    return ca.lexically_normal() == cb.lexically_normal();
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--packages") opt.packages = next();
        else if (a == "--tfc") opt.tfc = next();
        else if (a == "--skel") opt.skel = next();
        else if (a == "--out") opt.out = next();
        else if (a == "--cap") opt.cap = std::stoi(next());
        else if (a == "--list") opt.list_only = true;
        else {
            std::fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    if (opt.out.empty()) opt.out = opt.skel + "/textures";

    vita::AliceMesh mesh;
    std::string err;
    if (!vita::load_alice_mesh(opt.skel + "/alice.vsk", &mesh, &err)) {
        std::fprintf(stderr, "alice.vsk: %s\n", err.c_str());
        return 1;
    }
    std::printf("alice.vsk %u B: %u bones, %u vertices, %u indices, %u sections, "
                "%u materials, %u textures, bounds (%.2f %.2f %.2f)..(%.2f %.2f %.2f), "
                "root %d\n",
                unsigned(mesh.file_bytes), unsigned(mesh.bones.size()),
                unsigned(mesh.vertices.size()), unsigned(mesh.indices.size()),
                unsigned(mesh.sections.size()), unsigned(mesh.materials.size()),
                unsigned(mesh.textures.size()), mesh.bounds_min.x, mesh.bounds_min.y,
                mesh.bounds_min.z, mesh.bounds_max.x, mesh.bounds_max.y, mesh.bounds_max.z,
                mesh.root_bone);
    for (const std::string& name : mesh.textures) std::printf("  texture %s\n", name.c_str());
    const char* anim_files[] = {"alice_idle.van", "alice_run.van", "alice_walk.van"};
    for (const char* file : anim_files) {
        vita::AliceAnim anim;
        if (!vita::load_alice_anim(opt.skel + "/" + file, &anim, &err)) {
            std::printf("  %s: %s\n", file, err.c_str());
            continue;
        }
        std::printf("%s %u B: %s, %u tracks, %u frames, %.3f s, %u keys\n", file,
                    unsigned(anim.file_bytes), anim.name.c_str(), unsigned(anim.tracks.size()),
                    anim.frames, double(anim.duration), unsigned(anim.key_count));
    }

    // Skin the bind pose and the run clip at t=0 to check that the reader and
    // the palette produce the mesh's documented extent (feet at z ~0).
    vita::AliceAnim run;
    if (vita::load_alice_anim(opt.skel + "/alice_run.van", &run, &err)) {
        std::vector<BoneXform> pose;
        vita::alice_pose(mesh, run, 0.0f, true, true, &pose);
        const Mat4 identity;
        std::vector<Mat4> palette;
        vita::alice_skin_palette(mesh, pose, identity, &palette);
        std::vector<vita::AliceDrawVertex> verts;
        vita::alice_skin_vertices(mesh, palette, &verts);
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        for (const vita::AliceDrawVertex& v : verts) {
            const float p[3] = {v.x, v.y, v.z};
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        }
        std::printf("run f0 skinned bounds (%.2f %.2f %.2f)..(%.2f %.2f %.2f)\n", lo[0],
                    lo[1], lo[2], hi[0], hi[1], hi[2]);
    }

    Linker lk;
    for (const char* name : kPackages) {
        auto p = Package::load_file(opt.packages + "/" + name + ".upk", &err);
        if (!p) {
            std::fprintf(stderr, "%s: %s\n", name, err.c_str());
            return 1;
        }
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats inst;
    instantiate_all(lk, &inst);

    // The mesh's RotOrigin is a component-level yaw the cooked tail stores after
    // MeshOrigin; the bind data keeps the model's own axes, so the Vita pass
    // needs it to face the pawn's forward.
    for (Object* o : lk.objects()) {
        if (!o || names().str(o->name) != "SK_AliceW" || o->export_index < 0) continue;
        CookedBody body;
        if (!read_cooked_body(*o->package, size_t(o->export_index), &body)) {
            std::printf("SK_AliceW body: %s\n", body.error.c_str());
            break;
        }
        size_t at = body.tail + 28;  // FBoxSphereBounds
        const uint8_t* p = body.data;
        auto be32 = [](const uint8_t* q) {
            return (uint32_t(q[0]) << 24) | (uint32_t(q[1]) << 16) | (uint32_t(q[2]) << 8) |
                   uint32_t(q[3]);
        };
        if (at + 4 > body.size) break;
        const uint32_t mats = be32(p + at);
        at += 4 + size_t(mats) * 4 + 12;  // Materials, MeshOrigin
        if (mats > 64 || at + 12 > body.size) break;
        float origin[3];
        int32_t rot[3];
        for (int k = 0; k < 3; ++k) {
            const uint32_t bits = be32(p + at - 12 + size_t(k) * 4);
            std::memcpy(&origin[k], &bits, sizeof origin[k]);
            rot[k] = int32_t(be32(p + at + size_t(k) * 4));
        }
        std::printf("SK_AliceW: %u materials, MeshOrigin (%.4f %.4f %.4f), RotOrigin (%d %d %d)\n",
                    mats, double(origin[0]), double(origin[1]), double(origin[2]), rot[0],
                    rot[1], rot[2]);
        break;
    }

    std::vector<Object*> wanted;
    auto add_texture = [&](const std::string& name) {
        if (name.empty()) return;
        for (Object* o : wanted)
            if (o && names().str(o->name) == name) return;
        Object* found = nullptr;
        for (Object* o : lk.objects())
            if (o && is_texture_object(o) && names().str(o->name) == name) found = o;
        if (!found) {
            std::printf("texture %s not found in AliceGame\n", name.c_str());
            return;
        }
        wanted.push_back(found);
    };
    for (const std::string& name : mesh.textures) add_texture(name);
    // The pawn's outfit meshes (skirt/bow/ribbon) name their own textures.
    const char* kOutfitFiles[] = {"alice_skirt.vsk", "alice_bow.vsk", "alice_ribbon.vsk"};
    for (const char* file : kOutfitFiles) {
        vita::AliceMesh outfit;
        if (!vita::load_alice_mesh(opt.skel + "/" + file, &outfit, &err)) {
            std::printf("%s: %s\n", file, err.c_str());
            continue;
        }
        std::printf("%s %u B: %u bones, %u vertices, %u indices, %u materials, "
                    "%u textures\n",
                    file, unsigned(outfit.file_bytes), unsigned(outfit.bones.size()),
                    unsigned(outfit.vertices.size()), unsigned(outfit.indices.size()),
                    unsigned(outfit.materials.size()), unsigned(outfit.textures.size()));
        for (const std::string& name : outfit.textures) add_texture(name);
    }
    // The hair is an optional fourth piece (London AliceLHair, Wonderland
    // AliceWHair); its strand texture is generated by amr_skel into
    // <skel>/textures, so it is not looked up in the packages. When the hair
    // mesh is present its texture is mandatory: packaging fails rather than let
    // the Vita renderer draw the hair solid white.
    std::vector<std::string> generated;
    {
        const std::string hair_path = opt.skel + "/alice_hair.vsk";
        errno = 0;
        std::FILE* hair_probe = std::fopen(hair_path.c_str(), "rb");
        const int hair_errno = errno;
        const bool hair_present = hair_probe != nullptr;
        if (hair_probe) std::fclose(hair_probe);
        if (!hair_present && hair_errno != ENOENT) {
            std::fprintf(stderr, "FAIL cannot open %s: %s\n",
                         hair_path.c_str(), std::strerror(hair_errno));
            return 1;
        }
        vita::AliceMesh hair;
        if (hair_present && !vita::load_alice_mesh(hair_path, &hair, &err)) {
            std::fprintf(stderr, "FAIL %s is present but unreadable: %s\n",
                         hair_path.c_str(), err.c_str());
            return 1;
        }
        if (hair_present) {
            std::printf("alice_hair.vsk %u B: %u bones, %u vertices, %u indices, "
                        "%u materials, %u textures\n",
                        unsigned(hair.file_bytes), unsigned(hair.bones.size()),
                        unsigned(hair.vertices.size()), unsigned(hair.indices.size()),
                        unsigned(hair.materials.size()), unsigned(hair.textures.size()));
            // The Vita outfit pass binds each piece bone to the nearest body
            // bone in bind space (skin_workers outfit_attach); show where the
            // hair lands. The Wonderland hair's bones sit on Head/Neck/Spine.
            if (hair.bones.size() <= 16 && !mesh.bind_world.empty()) {
                for (size_t i = 0; i < hair.bones.size() && i < hair.bind_world.size(); ++i) {
                    const Vec3 p = hair.bind_world[i].pos;
                    int best = -1;
                    float best_d2 = 1e30f;
                    for (size_t j = 0; j < mesh.bones.size() && j < mesh.bind_world.size(); ++j) {
                        const Vec3 q = mesh.bind_world[j].pos;
                        const float dx = p.x - q.x, dy = p.y - q.y, dz = p.z - q.z;
                        const float d2 = dx * dx + dy * dy + dz * dz;
                        if (d2 < best_d2) { best_d2 = d2; best = int(j); }
                    }
                    std::printf("  hair bone %s -> body bone %s (distance %.4f)\n",
                                hair.bones[i].name.c_str(),
                                best >= 0 ? mesh.bones[size_t(best)].name.c_str() : "none",
                                double(std::sqrt(best_d2)));
                }
            }
            for (const std::string& name : hair.textures) {
                if (name == "AliceLHair_DM" || name == "AliceWHair_DM") {
                    if (std::find(generated.begin(), generated.end(), name) ==
                        generated.end())
                        generated.push_back(name);
                    continue;
                }
                add_texture(name);
            }
        }
    }
    // The light beams' diffuse texture lives in AliceGame, not with the 194
    // level textures; the level converter accepts it from the same folder.
    add_texture("Noise_Clouds_A");
    if (!opt.list_only) {
        std::string cmd = "mkdir -p '" + opt.out + "'";
        if (std::system(cmd.c_str()) != 0) {
            std::fprintf(stderr, "cannot create %s\n", opt.out.c_str());
            return 1;
        }
    }
    // Generated hair textures: validate the amr_skel output, then copy it into
    // a separate --out and validate the copy as well.
    {
        const std::string gen_dir = opt.skel + "/textures";
        const bool in_place = same_directory(gen_dir, opt.out);
        for (const std::string& name : generated) {
            const std::string src = gen_dir + "/" + name + ".vtex";
            std::string why;
            if (!check_generated_vtex(src, name, &why)) {
                std::fprintf(stderr,
                             "FAIL alice_hair.vsk needs generated texture %s: %s "
                             "(run amr_skel for this skeleton)\n",
                             name.c_str(), why.c_str());
                return 1;
            }
            if (in_place || opt.list_only) {
                std::printf("  generated texture %s: valid in %s%s\n", name.c_str(),
                            gen_dir.c_str(), in_place ? "" : " (--list: not copied)");
                continue;
            }
            const std::string dst = opt.out + "/" + name + ".vtex";
            std::error_code ec;
            std::filesystem::copy_file(src, dst,
                                       std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                std::fprintf(stderr, "FAIL copy %s -> %s: %s\n", src.c_str(), dst.c_str(),
                             ec.message().c_str());
                return 1;
            }
            if (!check_generated_vtex(dst, name, &why)) {
                std::fprintf(stderr, "FAIL copied generated texture %s: %s\n", name.c_str(),
                             why.c_str());
                return 1;
            }
            std::printf("  generated texture %s: copied to %s\n", name.c_str(), dst.c_str());
        }
    }
    TextureCacheSet caches(opt.tfc);
    int written = 0;
    for (Object* o : wanted) {
        TextureData tex;
        if (!load_texture(o, caches, opt.cap, &tex, &err)) {
            std::printf("FAIL %s: %s\n", o->path().c_str(), err.c_str());
            continue;
        }
        uint64_t bytes = 0;
        for (const TextureMip& m : tex.mips) bytes += m.data.size();
        std::printf("%-24s %-5s %4dx%-4d base %4dx%-4d mips %d %8llu B\n",
                    tex.name.c_str(), texture_format_name(tex.format), tex.width,
                    tex.height, tex.mips[0].width, tex.mips[0].height,
                    int(tex.mips.size()), (unsigned long long)bytes);
        if (!opt.list_only) {
            const std::string path = opt.out + "/" + tex.name + ".vtex";
            if (!write_vita_texture(tex, path, &err)) {
                std::printf("FAIL write %s: %s\n", path.c_str(), err.c_str());
                continue;
            }
            ++written;
        }
    }
    if (!opt.list_only) std::printf("wrote %d .vtex in %s\n", written, opt.out.c_str());
    return 0;
}
