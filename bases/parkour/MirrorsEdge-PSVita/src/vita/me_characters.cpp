#include "core/vfs.h"
#include "vita/me_characters.h"
#include "vita/me_skin.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <string_view>

#include "core/animtree.h"
#include "core/linker.h"
#include "core/me_matinee.h"
#include "core/me_sp01.h"
#include "core/me_weapon_tick.h"
#include "core/me_world.h"
#include "core/particle_source.h"
#include "core/live_camera.h"
#include "core/player.h"
#include "core/texture.h"
#include "core/world.h"
#include "vita/npc_cull.h"

namespace amr::vita {
namespace {
Object* first_person(World& w) {
    auto* player = w.local_player();
    auto* pawn = player ? w.get_object(player->controller(), "Pawn") : nullptr;
    if (!w.is_live(pawn)) return nullptr;
    auto* p = w.prop_of(pawn, "Mesh1p");
    Object* mesh = nullptr;
    if (p && p->pk == PropKind::Component) std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
    return mesh && mesh->outer == pawn ? mesh : nullptr;
}

Mat4 scaled_transform(const BoneXform& transform, Vec3 scale) {
    Mat4 result = mat4_from_xform(transform);
    for (int i = 0; i < 3; ++i) {
        result.m[i] *= scale.x;
        result.m[4 + i] *= scale.y;
        result.m[8 + i] *= scale.z;
    }
    return result;
}

constexpr float kNpcNearSq = 1500.f * 1500.f;
constexpr float kNpcFarRate = 20.f;

void build_palette(const AliceMesh& mesh, const std::vector<BoneXform>& pose, const Mat4& world,
                   std::vector<Mat4>& palette, std::vector<float>& normals) {
    palette.resize(pose.size());
    for (size_t i = 0; i < pose.size(); ++i)
        palette[i] = mat4_mul(world, mat4_mul(mat4_from_xform(pose[i]), mesh.bones[i].inv_bind));
    me_skin::normal_palette(palette, normals);
}

// Skin [lo, hi) of the concatenated segment vertex list.
void skin_span(const me_skin::Segment* segments, size_t count, size_t lo, size_t hi) {
    size_t base = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& s = segments[i];
        const size_t b = std::max(lo, base), e = std::min(hi, base + s.count);
        if (b < e) me_skin::skin_range(s, b - base, e - base);
        base += s.count;
    }
}
}  // namespace

void MeCharacters::bind_celeste(World& w) {
    revision_ = w.actor_list_revision();
    celeste_ = nullptr;
    const auto* cast = w.vm().me_state ? w.vm().me_state->matinee_cast : nullptr;
    const auto* runner = cast ? cast->celeste() : nullptr;
    if (runner && w.is_live(runner->component()->outer)) celeste_ = runner->component();
}

PlayerShade player_shade(World& w, Object* arms) {
    PlayerShade out;
    Object* pawn = arms ? arms->outer : nullptr;
    if (rooftop_light || !w.vm().me_state || !pawn) return out;
    out.at = w.get_vec(pawn, "Location");
    out.time = w.time();
    const auto& light = w.vm().me_state->character_lights.sample(w, pawn, arms, out.at, out.time);
    out.lit = true;
    out.arms = character_shade(light.direct, light.bounce, light.glow);
    out.legs = character_shade(light.direct, CharacterLights::bounce(w, w.get_object(pawn, "Mesh1pLowerBody")), light.glow);
    return out;
}

bool arm_shapes_off = std::getenv("ME_ARM_SHAPES_OFF") != nullptr;

Object* me_weapon_mesh(World& w, const char* bot_template, bool local) {
    return me_weapon_mesh(w, w.linker().find_class(bot_template), local);
}

Object* me_weapon_mesh(World& w, const Class* bot, bool local) {
    return sp01::weapon_mesh(w.linker(), bot, local);
}

bool MeWeaponExport::source(const Object* asset) const {
    return asset && asset->export_index == index && asset->package && asset->package->name() == package;
}

bool MeWeaponExport::is(const Object* asset) const {
    if (path.empty()) return source(asset);
    // Compare Object::path from the leaf, without constructing a string or
    // interning names on the game thread. Include UE3 instance numbers.
    std::string_view left = path;
    for (auto* part = asset; part; part = part->outer) {
        const auto dot = left.rfind('.');
        auto leaf = left.substr(dot == left.npos ? 0 : dot + 1);
        if (part->name.number) {
            char digits[12];
            const auto end = std::to_chars(digits, digits + sizeof digits, uint32_t(part->name.number) - 1);
            const std::string_view suffix(digits, size_t(end.ptr - digits));
            if (leaf.size() <= suffix.size() || leaf.substr(leaf.size() - suffix.size()) != suffix) return false;
            leaf.remove_suffix(suffix.size());
            if (leaf.back() != '_') return false;
            leaf.remove_suffix(1);
        }
        if (!same_name(leaf, names().view(part->name.index))) return false;
        if (dot == left.npos) return !part->outer;
        left = left.substr(0, dot);
    }
    return false;
}

const MeWeaponExport* me_find_weapon(const std::vector<MeWeaponExport>& files, const Object* asset) {
    const MeWeaponExport* match = nullptr;
    for (const auto& file : files) {
        if (!file.is(asset)) continue;
        if (file.source(asset)) return &file;
        // The live rows may have moved ahead of the other files.
        if (!match || file.package < match->package || (file.package == match->package && file.index < match->index))
            match = &file;
    }
    return match;
}

std::vector<MeWeaponExport> me_cooked_weapons(const std::string& dir) {
    std::vector<MeWeaponExport> found;
    std::vector<std::string> files;
    if (!vfs::list_dir(dir,&files)) return found;
    std::map<std::string, std::string> paths;
    auto in = vfs::input(dir + "/" + kMeWeaponPaths);
    for (std::string file, path; in >> file >> path;) paths[file] = path;
    static constexpr std::string_view kPrefix = "weapon-", kSuffix = ".vsk";
    for (const auto& entry : files) {
        const std::string_view name = entry;
        if (name.size() <= kPrefix.size() + kSuffix.size() || name.substr(0, kPrefix.size()) != kPrefix ||
            name.substr(name.size() - kSuffix.size()) != kSuffix) continue;
        const auto stem = name.substr(kPrefix.size(), name.size() - kPrefix.size() - kSuffix.size());
        const auto dash = stem.rfind('-');
        int number = 0;
        if (dash == stem.npos || !dash) continue;
        const auto digits = stem.substr(dash + 1);
        const auto end = std::from_chars(digits.data(), digits.data() + digits.size(), number);
        if (end.ec != std::errc() || end.ptr != digits.data() + digits.size() || number < 1) continue;  // weapon-....l1.vsk
        found.push_back({std::string(stem.substr(0, dash)), number - 1, paths[entry]});
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.file() < b.file(); });
    return found;
}

std::map<std::string, int> me_weapon_holders(const std::string& dir) {
    std::map<std::string, int> out;
    auto in = amr::vfs::input(dir + "/" + kMeWeaponList);
    std::string file;
    for (int count = 0; in >> file >> count;) out[file] = count;
    return out;
}

std::vector<MeCookedBody> me_cooked_bodies(const std::string& dir) {
    std::vector<MeCookedBody> out;
    auto in = amr::vfs::input(dir + "/" + kMeBodyList);
    for (MeCookedBody row; in >> row.body >> row.head >> row.file >> row.men >> row.shield;) out.push_back(row);
    return out;
}

void write_me_cooked_bodies(const std::string& dir, const std::vector<MeCookedBody>& bodies) {
    std::ofstream out(dir + "/" + kMeBodyList, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    for (const auto& row : bodies)
        out << row.body << '\t' << row.head << '\t' << row.file << '\t' << row.men << '\t' << row.shield << '\n';
}

bool load_me_weapon_file(const std::string& dir, const std::string& file, AliceMesh& mesh, std::string& error,
                         SkinLayout layout) {
    if (!load_alice_mesh(dir + "/" + file, &mesh, &error, BindNormals::Authored, layout)) return false;
    for (const auto& texture : mesh.textures) {
        VitaTextureChain chain;
        if (!scan_vita_texture_chain(dir + "/" + texture + ".vtex", &chain, &error)) return false;
    }
    return true;
}

bool load_me_weapon_mesh(World& w, Object* asset, const std::string& dir, const std::string& file,
                         AliceMesh& mesh, std::string& error, SkinLayout layout) {
    if (!load_me_weapon_file(dir, file, mesh, error, layout)) return false;
    // Share this read with the weapon's tree when the factory fires.
    const auto* rig = animtree_cached_mesh(w.linker(), asset);
    if (!rig || mesh.bones.size() != rig->bones.size() ||
        !std::equal(mesh.bones.begin(), mesh.bones.end(), rig->bones.begin(),
                    [](const auto& a, const auto& b) {
                        return same_name(a.name, b.name) && a.parent == b.parent;
                    })) {
        error = "incompatible weapon skeleton in " + file;
        return false;
    }
    return true;
}

bool MeCharacters::load_weapons(World& w, const std::string& dir) {
    const auto files = me_cooked_weapons(dir);
    // Hers, that of her partner, and the one on the floor: the course has a single kind of weapon.
    for (size_t i = 0; i < weapons_.size(); ++i) {
        auto& weapon = weapons_[i];
        auto* asset = me_weapon_mesh(w, "TdGame.AITemplate_Tutorial", i == 0);
        if (!asset || !asset->package || asset->export_index < 0) {
            weapon_warning_ = "missing AITemplate_Tutorial weapon mesh";
            return false;
        }
        weapon_mesh_[i] = asset;
        const auto same = size_t(std::find(weapon_mesh_.begin(), weapon_mesh_.begin() + i, asset) - weapon_mesh_.begin());
        if (same < i) {
            instance_meshes.push_back(instance_meshes[same + 1]);
        } else {
            instance_meshes.push_back(int(npcs.size()));
            const auto* file = me_find_weapon(files, asset);
            if (!file) {
                weapon_warning_ = "missing weapon mesh " + asset->path();
                return false;
            }
            if (!load_me_weapon_mesh(w, asset, dir, file->file(), npcs.emplace_back(), weapon_warning_)) return false;
        }
        const auto bones = npcs[instance_meshes.back()].bones.size();
        weapon.pose.reserve(bones);
        weapon.palette.reserve(bones);
        weapon.normals.reserve(9 * bones + 1);
    }
    return true;
}

void MeCharacters::capture_weapon(World& w, size_t index, Object* body, const Mat4& placement) {
    auto& weapon = weapons_[index];
    if (weapon.capture(w, body, index == 0, placement) == weapon_mesh_[index] &&
        weapon.pose.size() == npcs[instance_meshes[index + 1]].bones.size())
        visible[index + 1] = 1;
}

void MeCharacters::capture_dropped(World& w) {
    const size_t row = weapons_.size();  // the last one
    dropped_lit_ = false;
    if (visible.size() <= row) return;
    auto& weapon = weapons_[row - 1];
    for (const auto& lying : me_dropped_weapons(w)) {
        bool moved = false;
        const bool drawn = weapon.capture_dropped(w, lying, &moved) == weapon_mesh_[row - 1] &&
                           weapon.pose.size() == npcs[instance_meshes[row]].bones.size();
        if (moved) ++dropped_serial_;
        if (!drawn) continue;
        visible[row] = 1;
        dropped_made_ = lying.made;
        dropped_rests_ = lying.rests;
        if (rooftop_light) return;
        const auto* m = weapon.placement.m;
        const auto& lit = w.vm().me_state->character_lights.sample(w, lying.actor, lying.component, {m[12], m[13], m[14]}, w.time());
        dropped_lit_ = true;
        dropped_shade_ = character_shade(lit.direct, lit.bounce, lit.glow);
        return;
    }
}

bool MeCharacters::take_dropped_light() {
    if (visible.size() <= weapons_.size() || !visible[weapons_.size()] ||
        (lit_made_ == dropped_made_ && lit_rests_ == dropped_rests_)) return false;
    lit_made_ = dropped_made_;
    lit_rests_ = dropped_rests_;
    return true;
}

Object* MeWeaponPose::capture(World& w, Object* body, bool local, const Mat4& body_placement, bool refresh,
                               const char* holder, const char* mesh) {
    const auto* saved_component = component_;
    component_ = nullptr;
    auto* actor = w.get_object(body->outer, holder);
    if (!w.is_live(actor) || !w.actor_render_visible(actor)) return nullptr;
    // A shield stays a hidden item of the inventory. Its mesh belongs to the man it is attached to, who is visible.
    const bool weapon = std::string_view(holder) == "Weapon";
    // The local pawn also has a Mesh3p attachment. Only the active weapon
    // mesh attached to the body being drawn belongs to this view.
    auto* component = apt::property(actor, mesh).object();
    const auto attachment = w.skeletal_attachment(component);
    if (attachment.parent != body || attachment.socket.none() || w.get_bool(component, "HiddenGame") ||
        (weapon && w.get_bool(actor, "bHidden") && !w.get_bool(component, "bIgnoreOwnerHidden")) ||
        (local && w.get_bool(component, "bOwnerNoSee")) ||
        (!local && (w.get_bool(component, "bOnlyOwnerSee") || w.get_bool(actor, "bOnlyOwnerSee"))))
        return nullptr;
    auto* asset = w.get_object(component, "SkeletalMesh");
    if (!asset) return nullptr;
    red = weapon ? me_weapon_red(w, actor) : 0.f;
    if (!refresh) {
        if (saved_component != component || asset_ != asset) return nullptr;
        component_ = component;
        return asset;
    }
    const auto* parent = w.find_animtree_runtime(body);
    const auto* tree = w.find_animtree_runtime(component);
    BoneXform socket;
    Vec3 socket_scale;
    if (!parent || !parent->render_socket_transform(attachment.socket, &socket, &socket_scale)) return nullptr;
    const auto* rig = tree ? tree->mesh() : nullptr;
    if (!tree || !tree->live_render_bones(&pose)) {
        // A mesh without a tree, such as a shield, keeps the bones of its package. It may have no runtime at all.
        if (w.get_object(component, "AnimTreeTemplate") || w.get_object(component, "Animations")) return nullptr;
        rig = animtree_cached_mesh(w.linker(), asset);
        if (!rig) return nullptr;
        pose.resize(rig->bones.size());
        for (size_t i = 0; i < pose.size(); ++i) {
            const auto& bone = rig->bones[i];
            pose[i] = bone.parent >= 0 && size_t(bone.parent) < i ? xform_mul(pose[size_t(bone.parent)], bone.ref) : bone.ref;
        }
    }
    if (!rig || pose.size() != rig->bones.size()) return nullptr;

    // The socket lives in the parent's rendered mesh space. Apply the
    // child's component transform followed by its PC mesh import basis.
    const auto* r = rig->rot_origin;
    const auto basis = quat_from_rot({r[0], r[1], r[2]});
    const auto imported = mat4_from_xform({basis, quat_rotate(basis, rig->mesh_origin)});
    const auto scale = w.get_vec(component, "Scale3D");
    const float s = w.get_float(component, "Scale");
    const auto relative = scaled_transform({quat_from_rot(w.get_rot(component, "Rotation")),
                                            w.get_vec(component, "Translation")},
                                           {scale.x*s, scale.y*s, scale.z*s});
    placement = mat4_mul(mat4_mul(body_placement, scaled_transform(socket, socket_scale)),
                         mat4_mul(relative, imported));
    component_ = component;
    asset_ = asset;
    return asset;
}

Object* MeWeaponPose::capture_dropped(World& w, const MeDroppedWeapon& weapon, bool* moved) {
    *moved = false;
    auto* component = weapon.component;
    auto* asset = w.get_object(component, "SkeletalMesh");
    if (asset && weapon.still && weapon.still == still_ && component_ == component && asset_ == asset) return asset;
    still_ = 0;
    auto* tree = asset ? animtree_runtime(w, component) : nullptr;
    const auto* rig = tree ? tree->mesh() : nullptr;
    if (!rig) return component_ = nullptr;
    const auto* r = rig->rot_origin;
    Mat4 now;
    std::vector<BoneXform> bones;
    // Nothing moves the tree of a pickup before somebody asks for its pose.
    if (!(tree->live_render_bones(&bones) || tree->render_bones(&bones)) || bones.size() != rig->bones.size() ||
        !animtree_mesh_matrix(w, component, rig->mesh_origin, {r[0], r[1], r[2]}, now)) return component_ = nullptr;
    *moved = made_ != weapon.made || component_ != component || asset_ != asset || pose.size() != bones.size() ||
             std::memcmp(&placement, &now, sizeof now) ||
             std::memcmp(pose.data(), bones.data(), bones.size() * sizeof(BoneXform));
    placement = now;
    pose.swap(bones);
    red = 0;  // The PC reddens the mesh in a hand only (TdWeapon.InitLOIMtrlInstances).
    component_ = component;
    asset_ = asset;
    made_ = weapon.made;
    still_ = weapon.still;
    return asset;
}

bool dropped_weapons_off = std::getenv("ME_DROPPED_WEAPONS_OFF") != nullptr;

std::vector<MeDroppedWeapon> me_dropped_weapons(World& w) {
    std::vector<MeDroppedWeapon> seen;
    if (dropped_weapons_off || !w.vm().me_state || !w.vm().me_state->rigid_bodies.size()) return seen;
    auto* player = w.local_player();
    PlayerCameraPOV view;
    if (!player || !player->camera_pov(&view)) return seen;
    Camera eye;
    eye.znear = 0.f;
    eye.zfar = 1000000.f;
    camera_set_view(eye, view.location, view.rotation, view.fov, 960.f / 544.f);
    const auto frustum = frustum_from_camera(eye, 960.f / 544.f);
    w.vm().me_state->rigid_bodies.pickups([&](Object* actor, Object* component, const MeRigidBodies::Body& body) {
        if (!w.is_live(actor) || !w.actor_render_visible(actor) || w.get_bool(actor, "bHidden") ||
            w.get_bool(component, "HiddenGame")) return;
        Vec3 at, half;
        body.bounds(&at, &half);
        if (!sphere_in_frustum(frustum, at, std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z))) return;
        const float x = at.x - view.location.x, y = at.y - view.location.y, z = at.z - view.location.z;
        seen.push_back({actor, component, body.asleep, x * x + y * y + z * z, body.made, body.still});
        w.set_float(actor, "LastRenderTime", float(w.time()));
    });
    std::sort(seen.begin(), seen.end(), [](const auto& a, const auto& b) {
        return a.distance_sq != b.distance_sq ? a.distance_sq < b.distance_sq : a.made < b.made; });
    return seen;
}

void MeWeaponPose::prepare(const AliceMesh& mesh) {
    if (!mesh.lines.empty()) {
        bones.build(pose.size(), [&](size_t i) {
            return mat4_mul(placement, mat4_mul(mat4_from_xform(pose[i]), mesh.bones[i].inv_bind));
        });
        return;
    }
    build_palette(mesh, pose, placement, palette, normals);
}

bool MeCharacters::load(World& w, const std::string& dir, std::string& error) {
    parts.resize(1);
    npcs.resize(1);
    if (!load_alice_mesh(dir + "/faith-upper.vsk", &upper, &error, BindNormals::Authored) ||
        !load_alice_mesh(dir + "/faith-lower.vsk", &parts[0], &error, BindNormals::Authored) ||
        !load_alice_mesh(dir + "/celeste.vsk", &npcs[0], &error, BindNormals::Authored) ||
        !load_alice_anim(dir + "/celeste-stand.van", &stand_, &error)) return false;
    bind_celeste(w);
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    if (!celeste_ || !mesh || mesh->bones.size() != upper.bones.size() ||
        parts[0].bones.size() != upper.bones.size() ||
        npcs[0].bones.size() != w.vm().me_state->matinee_cast->celeste()->mesh().bones.size() ||
        stand_.tracks.size() != npcs[0].bones.size()) {
        error = "SP00 character rig or actor mismatch";
        return false;
    }
    const auto& skeleton = w.vm().me_state->matinee_cast->celeste()->mesh().bones;
    for (size_t i = 0; i < skeleton.size(); ++i) {
        if (!same_name(npcs[0].bones[i].name, skeleton[i].name) || npcs[0].bones[i].parent != skeleton[i].parent) {
            error = "incompatible Celeste bone " + std::to_string(i);
            return false;
        }
    }
    for (size_t i = 0; i < mesh->bones.size(); ++i) {
        for (const auto* m : {&upper, &parts[0]}) {
            if (!same_name(m->bones[i].name, mesh->bones[i].name) || m->bones[i].parent != mesh->bones[i].parent) {
                error = "incompatible first-person bone " + std::to_string(i);
                return false;
            }
        }
    }
    // Older packs contain just the player and partner. Keep them playable
    // and report the incomplete optional pack once, before the first tick.
    instance_meshes.assign(1, 0);
    weapon_warning_.clear();
    if (!load_weapons(w, dir)) {
        npcs.resize(1);
        instance_meshes.resize(1);
    }
    visible.assign(instance_meshes.size(), 0);
    // Populate fixed-size buffers before either character first appears.
    pose_.reserve(upper.bones.size());
    next_pose_.reserve(upper.bones.size());
    palette_.reserve(upper.bones.size());
    normals_.reserve(upper.bones.size() * 9 + 1);
    npc_pose_.reserve(npcs[0].bones.size());
    npc_composed_.reserve(npcs[0].bones.size());
    npc_palette_.reserve(npcs[0].bones.size());
    npc_normals_.reserve(npcs[0].bones.size() * 9 + 1);
    npc_stage_.resize(npcs[0].vertices.size());
    workers_ = std::make_unique<SkinWorkers>(2);
    return true;
}

bool MeCharacters::capture(World& w) {
    std::fill(visible.begin(), visible.end(), uint8_t(0));
    auto* component = first_person(w);
    auto* tree = component ? animtree_runtime(w, component) : nullptr;
    const auto* mesh = tree ? tree->mesh() : nullptr;
    // UnPossess and the first tick of a new mesh can both lack live bones.
    // Publish a complete pose and transform together, keeping the previous
    // pair available for the skin workers while the draw is hidden.
    first_person_visible_ = false;
    lit_ = false;
    player_shade_ = player_shade(w, component);
    const auto light = [&](Object* actor, Object* body, const Vec3& at) {
        if (rooftop_light) return;
        lit_ = true;
        const auto& lit = w.vm().me_state->character_lights.sample(w, actor, body, at, w.time());
        shade_ = character_shade(lit.direct, lit.bounce, lit.glow);
    };
    if (mesh && tree->live_render_bones(&next_pose_) && next_pose_.size() == upper.bones.size()) {
        const auto* r = mesh->rot_origin;
        Mat4 placement;
        if (animtree_mesh_matrix(w, component, mesh->mesh_origin, {r[0],r[1],r[2]}, placement)) {
            placement_ = placement;
            pose_.swap(next_pose_);
            first_person_visible_ = me_owner_looks(w, component);
        }
    }
    if (pose_.empty()) return false;
    if (first_person_visible_ && visible.size() > 1)
        capture_weapon(w, 0, component, placement_);
    capture_dropped(w);
    if (revision_ != w.actor_list_revision()) bind_celeste(w);
    // Kismet hides the placed runner and spawns a possessed tutorial pawn
    // for combat. Both actors use the same cooked Celeste rig and draw slot.
    npc_component_pose_ = false;
    auto* game = w.get_object(w.world_info(), "Game");
    auto* ai = w.get_object(game, "AiTutorialController");
    auto* partner = w.get_object(ai, "Pawn");
    if (w.is_live(partner) && w.actor_render_visible(partner) && !w.get_bool(partner, "bHidden")) {
        auto* body = apt::property(partner, "Mesh3p").object();
        if (!body || w.get_bool(body, "HiddenGame")) return true;
        if (w.get_object(body, "SkeletalMesh") != w.get_object(celeste_, "SkeletalMesh")) return false;
        const auto* live = w.find_animtree_runtime(body);
        if (!live || !live->live_render_bones(&npc_pose_)) return true;
        const auto& rig = w.vm().me_state->matinee_cast->celeste()->mesh();
        const auto* r = rig.rot_origin;
        if (npc_pose_.size() != npcs[0].bones.size() ||
            !animtree_mesh_matrix(w, body, rig.mesh_origin, {r[0],r[1],r[2]}, npc_placement_)) return false;
        npc_component_pose_ = true;
        npc_clip_ = partner->id;
        npc_time_ = float(w.time());
        visible[0] = true;
        if (visible.size() > 1) capture_weapon(w, 1, body, npc_placement_);
        light(partner, body, w.get_vec(partner, "Location"));
        // MaintainEnemyList only admits recently rendered pawns. A hidden
        // or unposed factory spawn must not become a snatch target.
        w.set_float(partner, "LastRenderTime", npc_time_);
        return true;
    }
    visible[0] = celeste_ && w.actor_render_visible(celeste_->outer) &&
                 !w.get_bool(celeste_->outer, "bHidden") && !w.get_bool(celeste_, "HiddenGame");
    if (!visible[0]) return true;
    const auto& runner = *w.vm().me_state->matinee_cast->celeste();
    const auto& rig = runner.mesh();
    const auto* r = rig.rot_origin;
    if (!animtree_mesh_matrix(w, celeste_, rig.mesh_origin, {r[0],r[1],r[2]}, npc_placement_)) return false;
    // The body travels between roofs, its actor does not.
    light(celeste_->outer, celeste_, {npc_placement_.m[12], npc_placement_.m[13], npc_placement_.m[14]});
    // The render owner sees only this completed snapshot. The actor remains
    // at its level transform while the root track travels between roofs.
    const auto* clip = runner.sequence();
    npc_clip_ = clip ? clip->object->id : 0;
    npc_time_ = clip ? runner.time() : float(w.time());
    if (clip) npc_pose_ = runner.local_pose();
    return true;
}

bool MeCharacters::skin(AliceDrawVertex* arms, AliceDrawVertex* legs, AliceDrawVertex* npc,
                        AliceDrawVertex* held, AliceDrawVertex* partner_held, AliceDrawVertex* dropped) {
    if (!arms || !legs || !npc || pose_.empty()) return false;
    // The live tree already composed parents. Re-composing them here would
    // double every joint rotation, including the camera's EyeJoint.
    build_palette(upper, pose_, placement_, palette_, normals_);
    me_skin::Segment segments[6] = {
        {&upper, &palette_, &normals_, arms, upper.vertices.size()},
        {&parts[0], &palette_, &normals_, legs, parts[0].vertices.size()},
        {},
    };
    size_t count = 2;
    NpcSlot* slot = nullptr;
    if (visible[0]) {
        // A distant idle Celeste samples her clip at a fixed rate; near the
        // player (or after any placement change) every frame gets a new pose.
        float key = npc_time_;
        const auto root = mat4_point(npc_placement_, npc_clip_ ? npc_pose_.front().pos : Vec3{});
        const float dx = root.x - placement_.m[12];
        const float dy = root.y - placement_.m[13];
        const float dz = root.z - placement_.m[14];
        const bool distant = dx*dx + dy*dy + dz*dz > kNpcNearSq;
        if (distant) key = std::floor(npc_time_ * kNpcFarRate) / kNpcFarRate;
        if (!stage_serial_ || npc_clip_ != stage_clip_ || key != stage_time_ ||
            std::memcmp(&npc_placement_, &stage_placement_, sizeof(Mat4))) {
            // The partner has component-space bones. Matinee and idle
            // supply local transforms, composed in a reusable buffer.
            if (!npc_component_pose_) {
                if (!npc_clip_) alice_pose(npcs[0], stand_, key, true, false, &npc_pose_);
                npc_composed_.resize(npcs[0].bones.size());
                for (size_t i = 0; i < npc_composed_.size(); ++i) {
                    const int parent = npcs[0].bones[i].parent;
                    npc_composed_[i] = parent < 0 ? npc_pose_[i] : xform_mul(npc_composed_[parent], npc_pose_[i]);
                }
            }
            build_palette(npcs[0], npc_component_pose_ ? npc_pose_ : npc_composed_,
                          npc_placement_, npc_palette_, npc_normals_);
            // Full-rate poses normally expire before the next ring slot.
            // Retain the palette for repeated keys, and cache the actual
            // vertices only when several frames can share a distant pose.
            stage_direct_ = !distant;
            if (!stage_direct_) {
                npc_stage_.resize(npcs[0].vertices.size());
                segments[count++] = {&npcs[0], &npc_palette_, &npc_normals_, npc_stage_.data(), npc_stage_.size()};
            }
            stage_time_ = key;
            stage_clip_ = npc_clip_;
            stage_placement_ = npc_placement_;
            ++stage_serial_;
        }
        slot = &npc_slots_[npc_slots_[0].dst == npc ? 0 : npc_slots_[1].dst == npc ? 1 :
                           npc_slots_[0].use <= npc_slots_[1].use ? 0 : 1];
        if (stage_direct_ && (slot->dst != npc || slot->serial != stage_serial_))
            segments[count++] = {&npcs[0], &npc_palette_, &npc_normals_, npc, npcs[0].vertices.size()};
    }
    for (size_t row = 1; row < visible.size(); ++row) {
        if (!visible[row]) continue;
        auto* dst = row == 1 ? held : row == 2 ? partner_held : dropped;
        if (!dst) return false;
        auto& weapon = weapons_[row - 1];
        const auto& mesh = npcs[instance_meshes[row]];
        if (row == weapons_.size()) {  // the dropped one: this slot can have it already
            size_t at = 0;
            while (at < dropped_slots_.size() && dropped_slots_[at].dst != dst) ++at;
            if (at == dropped_slots_.size()) at = dropped_next_++ % dropped_slots_.size();
            if (dropped_slots_[at].dst == dst && dropped_slots_[at].serial == dropped_serial_) continue;
            dropped_slots_[at] = {dst, dropped_serial_};
        }
        weapon.prepare(mesh);
        segments[count++] = {&mesh, &weapon.palette, &weapon.normals, dst, mesh.vertices.size()};
    }
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) total += segments[i].count;
    skinned_vertices_ = total;
    const size_t half = total / 2;
    // The vertex ranges are disjoint and the palettes are read-only.
    // The render owner joins before submitting this slot to GXM, including on
    // worker failure or the single-lane fallback.
    // Capture one pointer per std::function to fit the inline buffer.
    const auto run = [&](bool first) {
        skin_span(segments, count, first ? 0 : half, first ? half : total);
    };
    workers_->run_auxiliary([&run] { run(true); }, [&run] { run(false); });
    if (slot) {
        if (slot->dst != npc || slot->serial != stage_serial_) {
            if (!stage_direct_) me_skin::copy_skinned(npc_stage_.data(), npc, npc_stage_.size());
            slot->dst = npc;
            slot->serial = stage_serial_;
        }
        slot->use = ++use_clock_;
    }
    return true;
}
}  // namespace amr::vita
