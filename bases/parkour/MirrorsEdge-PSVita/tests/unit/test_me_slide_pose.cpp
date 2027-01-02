// Real SP00 inputs, authored animation nodes and (when supplied) both Vita
// draw meshes. ME_CHARACTER_DIR points to the staged characters directory.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/linker.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/me_world.h"
#include "core/particle_life.h"
#include "core/particle_program.h"
#include "core/particle_source.h"
#include "core/ue_math.h"
#include "test.h"
#include "vita/me_characters.h"
#include "vita/me_sp01_vita.h"

using namespace amr;

namespace {
// A curled torso can be in the frustum without containing the eye. Find a
// plane through the eye separating it from the skinned torso, including
// vertices behind the near plane. A positive minimum projection also
// separates every triangle spanned by these vertices.
float torso_clearance(const vita::AliceMesh& mesh, const std::vector<vita::AliceDrawVertex>& vertices,
                      Vec3 eye) {
    std::vector<Vec3> points;
    for (size_t i = 0; i < vertices.size(); ++i) {
        const auto& skin = mesh.vertices[i];
        const auto j = std::max_element(skin.weight, skin.weight + 4) - skin.weight;
        const auto& bone = mesh.bones[skin.bone[j]].name;
        if (bone != "Hips" && bone.find("Spine") != 0) continue;
        const auto& v = vertices[i];
        points.push_back({v.x-eye.x, v.y-eye.y, v.z-eye.z});
    }
    if (points.empty()) return INFINITY;
    auto dot = [](Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; };
    // Approach the closest point of the convex hull along successive
    // support segments. Only a verified separating plane counts as success.
    Vec3 axis = points.front();
    for (int i = 0; i < 128; ++i) {
        const Vec3 v = *std::min_element(points.begin(), points.end(), [&](Vec3 a, Vec3 b) {
            return dot(a, axis) < dot(b, axis);
        });
        const float gap = dot(v, axis);
        if (gap > 0) return gap / std::sqrt(dot(axis, axis));
        const Vec3 d{v.x-axis.x, v.y-axis.y, v.z-axis.z};
        if (dot(d,d) <= 0) break;
        const float t = std::clamp(-dot(axis,d)/dot(d,d), 0.f, 1.f);
        axis = {axis.x+t*d.x, axis.y+t*d.y, axis.z+t*d.z};
    }
    return 0.f;
}

template<class Cast>
float check_clearance(const Cast& cast, const std::vector<vita::AliceDrawVertex>& upper,
                      const std::vector<vita::AliceDrawVertex>& lower, Vec3 eye) {
    const float gap = std::min(torso_clearance(cast.upper, upper, eye),
                               torso_clearance(cast.parts[0], lower, eye));
    CHECK(std::isfinite(gap) && gap > 0.f);
    return gap;
}

// The slide clips have an identity root (possibly the opposite quaternion
// sign). Test the evaluated pose, independently of the control's property.
int check_slope_pose(World& w, Object* pawn, AnimTreeRuntime& tree, int tick) {
    auto* swing = w.get_object(pawn, "SwingControl1p");
    if (!swing) throw std::runtime_error("missing SwingControl1p");
    const auto rot = w.get_rot(swing, "BoneRotation");
    const float strength = std::min(1.f, tick / (30.f * .25f));
    CHECK_NEAR(w.get_float(swing, "ControlStrength"), strength, .0001f);
    CHECK_NEAR(w.get_float(swing, "StrengthTarget"), 1.f, .0001f);
    Quat root{};
    CHECK(tree.bone_transform(names().make("root"), 1, nullptr, &root));
    const auto up = quat_rotate(root, {0,0,1});
    const float angle = (rot.roll & ~3) * strength * (6.283185307f / 65536.f);
    CHECK_NEAR(up.x, 0.f, .001f);
    CHECK_NEAR(up.y, std::sin(angle), .001f);
    CHECK_NEAR(up.z, std::cos(angle), .001f);
    return rot.roll;
}

struct SlideReplay {
    MeWorld& session;
    World& w;
    MeHud& hud;
    Object* pawn;
    int hz;
    int frame = 0;
    Object* slot = nullptr;
    AnimTreeRuntime* tree = nullptr;
    vita::MeCharacters cast;
    std::vector<vita::AliceDrawVertex> upper, lower, npc;
    float max_eye_error = 0.f, max_recovery_step = 0.f;
    int samples = 0, bind_hands = 0, max_torso = 0;

    int move() const { return w.get_byte(pawn, "MovementState"); }
    void hold(int count, uint32_t buttons = 0, int ly = 128, int ry = 128) {
        PadSample pad;
        pad.dt = 1.f / hz;
        pad.buttons = buttons;
        pad.ly = ly;
        pad.ry = ry;
        for (int i = 0; i < count; ++i) {
            hud.tick((frame + 1) * 1000 / hz - frame * 1000 / hz);
            ++frame;
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 pad tick failed");
        }
    }

    void start() {
        for (int i = 0; i < 20 * hz && hud.state().prompt.find("[L]") == std::string::npos; ++i)
            hold(1);
        hold(hz / 2);
        hold(hz / 5, MeL1);
        hold(2 * hz + 4);
        slot = w.get_object(pawn, "CustomFullBodyNode1p");
        tree = slot ? animtree_runtime_for_object(w, slot) : nullptr;
        if (!tree || !tree->valid()) throw std::runtime_error("missing SP00 player tree");
        if (const char* dir = std::getenv("ME_CHARACTER_DIR")) {
            std::string why;
            if (!cast.load(w, dir, why)) throw std::runtime_error(why);
            upper.resize(cast.upper.vertices.size());
            lower.resize(cast.parts[0].vertices.size());
            npc.resize(cast.npcs[0].vertices.size());
        }
        // Pawn heights from the PC recording (sp00_buttons: crouch_settle,
        // crouch_down, crouch_up). Standing up leaves the pawn 2.15 lower
        // until it walks, and the eye follows it.
        auto height = [&] { return w.get_vec(pawn, "Location").z; };
        const float standing = eye(), floor = height();
        hold(hz / 2, MeL2);
        CHECK_EQ(move(), 15);
        CHECK_NEAR(height(), floor - 29.f, .01f);
        CHECK(eye() < standing - 40.f);
        advancing("CrouchStill", MeL2, 128);
        hold(1);
        auto* camera = w.get_object(pawn, "CustomCameraNode");
        CHECK(tree->played_animation(camera) == names().make("CrouchIntoStand"));
        // 012BAAA7: the clip of the camera slot turns the view. The PC recording of the same clip rolls it by 1.39 degrees
        // to one side, then by 1.17 to the other.
        float left = 0, right = 0;
        for (int i = 0; i < hz / 2; ++i) {
            hold(1);
            const float roll = camera_roll();
            left = std::max(left, roll), right = std::min(right, roll);
        }
        std::printf("    standing up: camera roll %.2f %.2f\n", double(left), double(right));
        CHECK_NEAR(left, 1.39f, .1f);
        // The recording has 30 ticks a second: the clip is still whole at 0.5 s. With 60 the fade of the last 0.2 s starts
        // one short tick earlier: the recorded roll at 0.483 s (between 0.97 and 1.17) times the weight 11/12.
        CHECK_NEAR(right, hz == 30 ? -1.17f : -.98f, .1f);
        CHECK_NEAR(height(), floor - 2.15f, .01f);
        CHECK_NEAR(eye(), standing - 2.15f, 1.5f);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
        CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Resume);
        hold(hz / 2);
    }

    // A cooked node can already have a nonzero editor time while inactive.
    // Require its clock to advance under a real pad tick.
    void advancing(const char* clip, uint32_t buttons, int ly) {
        for (auto* node : tree->nodes()) {
            if (w.get_name(node, "AnimSeqName") != names().make(clip)) continue;
            const float before = w.get_float(node, "CurrentTime");
            hold(1, buttons, ly);
            CHECK(w.get_float(node, "CurrentTime") != before);
            return;
        }
        throw std::runtime_error(std::string("missing node for ") + clip);
    }

    // The roll that the camera bone adds to the eye, in degrees. Both in the space of
    // the mesh: the two bones have different parents.
    float camera_roll() const {
        Quat e{}, c{};
        CHECK(tree->bone_transform(names().make("EyeJoint"), 1, nullptr, &e));
        CHECK(tree->bone_transform(names().make("CameraJoint"), 1, nullptr, &c));
        const Quat q = quat_normalize(quat_mul({-e.x, -e.y, -e.z, e.w}, c));
        return std::asin(std::clamp(2.f * (q.y * q.z - q.w * q.x), -1.f, 1.f)) * 57.29578f;
    }

    float eye(bool expect_limbs = false) {
        PlayerCameraPOV view;
        std::string why;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        ++samples;
        Vec3 joint{};
        if (!tree->bone_transform(names().make("EyeJoint"), 0, &joint, nullptr))
            throw std::runtime_error("missing EyeJoint");
        const float dx = joint.x - view.location.x, dy = joint.y - view.location.y;
        const float dz = joint.z - view.location.z;
        const float error = std::sqrt(dx*dx + dy*dy + dz*dz);
        if (!std::isfinite(error)) throw std::runtime_error("invalid SP00 camera");
        max_eye_error = std::max(max_eye_error, error);
        for (const char* hand : {"LeftHand", "RightHand"}) {
            const auto& bones = tree->mesh()->bones;
            const auto b = std::find_if(bones.begin(), bones.end(), [&](const auto& v) { return v.name == hand; });
            if (b == bones.end()) throw std::runtime_error("missing player hand");
            Quat q{};
            if (!tree->bone_transform(names().make(hand), 2, nullptr, &q))
                throw std::runtime_error("missing hand transform");
            const auto& r = b->ref.rot;
            if (!(std::abs(q.x*r.x + q.y*r.y + q.z*r.z + q.w*r.w) < .99999f)) ++bind_hands;
        }
        if (!upper.empty()) {
            if (!cast.capture(w) || !cast.first_person_visible() || !cast.skin(upper.data(), lower.data(), npc.data()))
                throw std::runtime_error("missing first-person draw meshes");
            const int arms = in_view(cast.upper, upper, view);
            const int legs = in_view(cast.parts[0], lower, view);
            if (move() == 16) check_clearance(cast, upper, lower, view.location);
            if (expect_limbs) CHECK(arms > 0 && legs > 0);
        }
        return view.location.z;
    }

    int in_view(const vita::AliceMesh& mesh, const std::vector<vita::AliceDrawVertex>& vertices,
                const PlayerCameraPOV& view) {
        float forward[3], right[3], up[3];
        rot_axes(view.rotation.pitch, view.rotation.yaw, view.rotation.roll, forward, right, up);
        const float tangent = std::tan(view.fov * .008726646f);
        int count = 0, torso = 0;
        for (size_t i = 0; i < vertices.size(); ++i) {
            const auto& v = vertices[i];
            auto dot = [&](const float* axis) {
                return (v.x - view.location.x)*axis[0] + (v.y - view.location.y)*axis[1] +
                       (v.z - view.location.z)*axis[2];
            };
            const float depth = dot(forward);
            if (depth < session.near_clip() || std::abs(dot(right)) >= depth*tangent ||
                std::abs(dot(up)) >= depth*tangent*544.f/960.f) continue;
            ++count;
            const auto& vertex = mesh.vertices[i];
            const int j = int(std::max_element(vertex.weight, vertex.weight + 4) - vertex.weight);
            const auto& bone = mesh.bones[vertex.bone[j]].name;
            // No PC value: no recording has a slide just after a landing. This edge is not a proof of her pose.
            // After a landing her body dips, and a few vertices of the hips come up along the lower edge.
            const bool edge = dot(up) < -.9f * depth*tangent*544.f/960.f;
            if ((bone == "Hips" || bone.find("Spine") == 0) && !edge) ++torso;
        }
        max_torso = std::max(max_torso, torso);
        return count;
    }

    void slide(int duration, bool continue_run, bool recrouch = false, int abort_frame = 0) {
        hold(hz, 0, 0);
        advancing("RunFwd", 0, 0);
        const float standing = eye();
        // 011F8640 compares speed against Default__TdMove_Slide.SlideAbortSpeed
        // (250) every pre tick. TdGame export 14682 immediately sets Crouch.
        // Sample the last frame before the move changes, then
        // keep the button down for the full two-second input.
        const int sample = abort_frame ? abort_frame - 1 : duration;
        for (int i = 0; i < sample; ++i) {
            hold(1, MeL2, 0);
            if (abort_frame && i + 1 == sample - 1)
                CHECK(w.get_vec(pawn, "Velocity").x >= 250.f);
            if (i + 1 < sample) eye();
        }
        CHECK_EQ(move(), 16);
        auto* entry = tree->custom_sequence(slot);
        if (!entry || w.get_name(entry, "AnimSeqName") != names().make("CrouchSlide"))
            throw std::runtime_error("missing slide entry");
        const bool long_hold = sample > hz * tree->playback_length(entry);
        if (abort_frame) CHECK(!long_hold);
        else if (duration == 2*hz) CHECK(long_hold);
        if (long_hold) {
            CHECK(!w.get_bool(slot, "bIsPlayingCustomAnim"));
            CHECK(!w.get_bool(entry, "bPlaying"));
            advancing("CrouchSlideEnd", MeL2, 0);
        }
        float last = eye(duration >= hz / 2);
        if (duration >= hz / 2) CHECK(last < standing - 70.f);

        // A release during entry is latched until the move timer fires. A
        // second press before it fires keeps the pawn crouched on exit.
        const int ly = continue_run ? 0 : 128;
        auto recover = [&](uint32_t buttons) {
            hold(1, buttons, ly);
            const float now = eye();
            max_recovery_step = std::max(max_recovery_step, std::abs(now - last));
            last = now;
        };
        if (abort_frame) {
            CHECK_EQ(move(), 16);
            CHECK(w.get_vec(pawn, "Velocity").x < 250.f);
            recover(MeL2);
            CHECK_EQ(move(), 15);
        }
        for (int i = 0; i < hz && move() == 16; ++i) {
            recover(i && recrouch ? MeL2 : 0);
        }
        auto* exit = tree->custom_sequence(slot);
        if (!exit || w.get_name(exit, "AnimSeqName") != names().make("CrouchSlideToCrouch"))
            throw std::runtime_error("missing slide recovery");
        if (!long_hold) {
            CHECK(entry != exit);
            CHECK(w.get_name(entry, "AnimSeqName") == names().make("CrouchSlide"));
            CHECK(w.get_bool(entry, "bPlaying"));
            CHECK(!w.get_bool(entry, "bCauseActorAnimEnd"));
        }
        CHECK(w.get_bool(slot, "bIsPlayingCustomAnim"));
        CHECK_NEAR(w.get_float(exit, "CurrentTime"), 1.f / hz, .001f);
        // The timer can set Crouch after this frame's PlayerMove. The
        // next PlayerMove consumes the released button without restarting
        // the recovery sequence.
        if (abort_frame) {
            for (int i = abort_frame; i < duration; ++i) {
                recover(MeL2);
                CHECK_EQ(move(), 15);
            }
            recover(0);
        } else if (!recrouch && move() == 15) {
            recover(0);
            CHECK_NEAR(w.get_float(exit, "CurrentTime"), 2.f / hz, .001f);
        }
        CHECK_EQ(move(), recrouch ? 15 : 1);
        for (int i = 0; i < hz; ++i) recover(recrouch ? MeL2 : 0);
        CHECK(!w.get_bool(slot, "bIsPlayingCustomAnim"));
        CHECK(!w.get_bool(exit, "bPlaying"));
        CHECK_NEAR(w.get_float(exit, "CurrentTime"), tree->playback_length(exit), .001f);
        if (recrouch) {
            CHECK_EQ(move(), 15);
            CHECK(last < standing - 35.f);
            advancing("CrouchStill", MeL2, 128);
            hold(hz / 2, MeL2, 0);
            advancing("CrouchFwd", MeL2, 0);
            hold(hz, MeL2, 255);
            CHECK_EQ(move(), 15);
            advancing("CrouchBwd", MeL2, 255);
        } else {
            CHECK_NEAR(last, standing, 10.f);
        }
        hold(hz);
        CHECK_EQ(move(), 1);
        advancing("Stand", 0, 128);
    }
};

enum class Route { Flat, FullEntry, Coil, Downhill, LookDown };

void replay(int hz, Route route = Route::Flat) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("SP00 requires ME_SIM_PERF_PACK and ME_SIM_PERF_ALC");
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& w = session.world;
    w.configure_touch_broadphase(TouchBroadphaseMode::On);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn) throw std::runtime_error("SP00 start " + game.error);
    SlideReplay r{session, w, hud, game.pawn, hz};
    r.start();
    if (route == Route::Downhill || route == Route::LookDown) {
        // Reverse the approach velocity at the top of the real SP00 ramp.
        // The slide crosses both grades with normal friction and gravity.
        r.hold(184, 0, 0);
        const auto velocity = w.get_vec(game.pawn, "Velocity");
        w.set_rot(game.player_controller, "Rotation", {0, 32768, 0});
        w.set_rot(game.pawn, "Rotation", {0, 32768, 0});
        w.set_vec(game.pawn, "Velocity", {-velocity.x, 0, 0});
        float start = 0.f;
        float min_gap = INFINITY;
        int peak = 0;
        for (int i = 0; i < 17; ++i) {
            r.hold(1, MeL2, 0, route == Route::LookDown ? 255 : 128);
            CHECK_EQ(r.move(), 16);
            CHECK(w.get_vec(game.pawn, "Floor").z < .999f);
            if (!i) start = w.get_vec(game.pawn, "Location").z;
            peak = std::max(peak, check_slope_pose(w, game.pawn, *r.tree, i + 1));
            if (route == Route::Downhill) {
                r.eye();
            } else {
                // Looking down deliberately brings the torso into view.
                // The eye must remain outside both skinned torso hulls.
                PlayerCameraPOV view;
                if (!session.player_view(view, why)) throw std::runtime_error(why);
                if (!r.upper.empty()) {
                    if (!r.cast.capture(w) || !r.cast.first_person_visible() ||
                        !r.cast.skin(r.upper.data(), r.lower.data(), r.npc.data()))
                        throw std::runtime_error("missing SP00 downhill draw meshes");
                    min_gap = std::min(min_gap, check_clearance(r.cast, r.upper, r.lower, view.location));
                }
            }
        }
        if (route == Route::LookDown) {
            CHECK(int16_t(w.get_rot(game.player_controller, "Rotation").pitch) < -8000);
            std::printf("    SP00 downhill look-down clearance>=%.3f\n", min_gap);
        }
        CHECK(peak >= 1400);
        CHECK(w.get_vec(game.pawn, "Location").z < start - 25.f);
    } else if (route == Route::Coil) {
        // Q12 frames 816-858. Hold crouch through the coil landing and
        // enter the slide while the previous full-body slot is fading.
        int run = 0;
        while (w.get_vec(game.pawn, "Location").x < -940.f && ++run < 9*hz) r.hold(1, 0, 0);
        r.hold(17, MeL1, 0);
        r.hold(3, MeL1 | MeL2, 0);
        CHECK_EQ(r.move(), 61);
        for (int i = 0; i < hz && r.move() != 1; ++i) r.hold(1, MeL2, 0);
        CHECK_EQ(r.move(), 1);
        for (int i = 0; i < 14; ++i) {
            r.hold(1, MeL2, 0);
            CHECK_EQ(r.move(), 16);
            r.eye();
        }
    } else if (route == Route::FullEntry) {
        // Exercise the full entry and loop on the same flat roof. With normal braking,
        // 011F8640 aborts on flat ground before the 1.5 s entry finishes.
        w.set_float(game.pawn, "BrakingFrictionStrength", .25f);
        r.slide(2*hz, false);
    } else if (hz == 30) {
        r.slide(29, true);    // Owner log frames 3947 to 3976.
        r.slide(2*hz, false, false, 35);
    } else {
        r.slide(hz / 10, false);
        r.slide(hz / 4, false, true);
    }
    std::printf("    SP00 %d Hz samples=%d peak eye error=%.3f rise/fall step=%.2f bind hands=%d "
                "mesh=%d peak torso vertices=%d\n", hz, r.samples, r.max_eye_error, r.max_recovery_step,
                r.bind_hands, int(!r.upper.empty()), r.max_torso);
    CHECK(r.max_eye_error < .1f);
    CHECK(r.max_recovery_step < 20.f);
    CHECK_EQ(r.bind_hands, 0);
    CHECK_EQ(r.max_torso, 0);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}
}  // namespace

TEST(me_slide_pose_sp00_30hz) { replay(30); }
TEST(me_slide_pose_sp00_full_entry) { replay(30, Route::FullEntry); }
TEST(me_slide_pose_sp00_60hz) { replay(60); }
TEST(me_slide_pose_sp00_coil_into_slide) { replay(30, Route::Coil); }
TEST(me_slide_pose_sp00_downhill) { replay(30, Route::Downhill); }
TEST(me_slide_pose_sp00_downhill_look_down) { replay(30, Route::LookDown); }

// USkeletalMeshComponent::AttachComponent (PC 0x00d24e40) writes the list of the mesh, and what hangs there follows the bone
// with its own offset, angle and scale. Ours put the dust of a slide at the middle of the body.
static void dust_follows_the_foot(World& w, Vm& vm, Object* pawn, Object* psc, Object* effect) {
    auto* mesh = w.get_object(pawn, "Mesh");
    const auto list = apt::property(mesh, "Attachments");
    Name bone{};
    Vec3 scale{};
    for (int i = 0; i < list.array().num; ++i) {
        const auto entry = list.element(i);
        if (entry.field("Component").object() != psc) continue;
        bone = entry.field("BoneName").as<Name>(PropKind::Name);
        scale = entry.field("RelativeScale").as<Vec3>(PropKind::Struct);
    }
    std::printf("    slide dust on bone %s\n", names().str(bone).c_str());
    CHECK(!bone.none());
    CHECK(scale.x == 1 && scale.y == 1 && scale.z == 1);
    Vec3 foot{};
    Rot3 turn{};
    if (!animtree_world_socket(w, mesh, pawn, bone, &foot, &turn)) throw std::runtime_error("the slide has no such bone");

    particles::Program program;
    program.path = "Test.Dust";
    program.completion = apt::Completion::LifetimeScalar;
    program.lod_method = 1;
    program.slots.resize(1);
    program.slots[0].present = true;
    program.slots[0].lods.resize(1);
    program.slots[0].lods[0].enabled = program.slots[0].lods[0].has_spawn = true;
    program.slots[0].lods[0].duration = 1;
    program.visual = std::make_shared<const particles::Program>(program);
    ParticleLifeConfig config;
    config.visual = true;
    for (const bool moved : {false, true}) {
        ParticleLife life(w, vm, config);
        life.set_program(effect, program);
        particles::VisualPose offset;
        if (moved) offset = {{10, 20, 30}, {{0, 1, 0}, {-1, 0, 0}, {0, 0, 1}}, {2, 2, 2}};
        life.attached(psc, pawn, mesh, bone, offset);
        life.set_active(psc, true);
        life.tick(1.f / 30);
        std::vector<particles::VisualCommand> commands;
        life.take_visual_commands(commands);
        const particles::VisualCommand* step = nullptr;
        for (const auto& c : commands) if (c.action == particles::VisualAction::Step) step = &c;
        CHECK(step != nullptr);
        if (!step) continue;
        float axis[3][3];
        collision_rot_axes(turn.pitch, turn.yaw, turn.roll, axis[0], axis[1], axis[2]);
        const float at[3] = {offset.origin.x, offset.origin.y, offset.origin.z};
        float want[3] = {foot.x, foot.y, foot.z};
        for (int i = 0; i < 3; ++i) for (int k = 0; k < 3; ++k) want[k] += axis[i][k]*at[i];
        CHECK_NEAR(step->pose.origin.x, want[0], .05f);
        CHECK_NEAR(step->pose.origin.y, want[1], .05f);
        CHECK_NEAR(step->pose.origin.z, want[2], .05f);
        const int first = moved ? 1 : 0;  // a quarter turn: its x is the y of the bone
        CHECK_NEAR(step->pose.axes[0].x*axis[first][0]+step->pose.axes[0].y*axis[first][1]+step->pose.axes[0].z*axis[first][2], 1.f, .001f);
        CHECK_NEAR(step->pose.scale.x, moved ? 2.f : 1.f, .001f);
        life.detached(psc);
    }
}

static void sp01_slide(bool material_change) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("incomplete SP01 fixture");
    const std::string root(stage);
    auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime runtime;
    sp01::boot(runtime, data, root + "/plain", levels, "FRA");
    sp01::Session session(runtime);
    session.prepare(levels, root);
    session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    std::string why;
    if (!game.error.empty() || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("After_Balance_Walk", why)) throw std::runtime_error(game.error + why);
    auto& w = session.scene.world;
    if (material_change) {
        auto* pawn = w.get_object(game.player_controller, "Pawn");
        auto* surface = w.linker().find("Edge_Pt1.TheWorld.PersistentLevel.StaticMeshActor_135.StaticMeshComponent_199");
        auto* concrete = w.linker().find("TDPhysicalMaterials.Concrete.PM_Concrete");
        if (!surface || !concrete) throw std::runtime_error("missing SP01 slide surface");
        w.set_float(pawn, "BrakingFrictionStrength", .25f);
        int ticks = 0;
        for (int i = 0; i < 150; ++i) {
            PadSample pad{};
            pad.dt = 1.f / 30;
            pad.ly = 0;
            if (i == 48 || i == 49) pad.rx = 1;
            if (i >= 88 && i <= 90) pad.rx = 255;
            if (i >= 89) pad.buttons = MeL2;
            if (!session.tick(pad)) throw std::runtime_error("SP01 slide tick failed");
            // No PC value: this case checks that the emitter starts again on a new surface, not the tick of the PC.
            // The trace starts at a bone that passes under the roof at the start of the slide. It is out again by now.
            if (w.get_byte(pawn, "MovementState") != 16 || ++ticks != 14) continue;
            auto* emitter = w.get_object(pawn, "SlideEffectEmitter");
            auto* psc = w.get_object(emitter, "ParticleSystemComponent");
            if (!psc || !psc->archetype) throw std::runtime_error("missing slide emitter");
            const auto warmup = w.get_float(psc->archetype, "WarmupTime");
            const bool auto_activate = w.get_bool(psc->archetype, "bAutoActivate");
            w.set_float(psc, "WarmupTime", warmup + 5.f);
            w.set_bool(psc, "bAutoActivate", !auto_activate);
            CHECK(w.event(psc, "ResetToDefaults"));
            CHECK_NEAR(w.get_float(psc, "WarmupTime"), warmup, .001f);
            CHECK(w.get_bool(psc, "bAutoActivate") == auto_activate);
            CHECK(!w.get_object(psc, "Template"));
            // Supply a new physical material to the real CheckSlideSurface
            // trace. UpdateSlideEffect @457 must reset, retarget and reattach.
            w.set_object(surface, "PhysMaterialOverride", concrete);
            CHECK(w.event(pawn, "UpdateSlideEffect"));
            auto* effect = w.get_object(psc, "Template");
            CHECK(effect && effect->path() == "FX_InteractionEffects.Effects.PS_FX_Slide_Concrete_01");
            CHECK(w.get_bool(psc, "bIsActive"));
            dust_follows_the_foot(w, *runtime.vm, pawn, psc, effect);
        }
        std::printf("    SP01 material change slide ticks=%d missing=%zu\n", ticks, w.vm().missing_natives().size());
        CHECK(ticks >= 45);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
        return;
    }
    vita::Sp01VitaCharacters cast;
    std::vector<vita::AliceDrawVertex> upper, lower;
    if (const char* dir = std::getenv("ME_CHARACTER_DIR")) {
        if (!cast.load(w, dir, why)) throw std::runtime_error(why);
        upper.resize(cast.upper.vertices.size());
        lower.resize(cast.parts[0].vertices.size());
    }
    for (bool roll : {true, false}) {
        if (!roll && !session.reload_last_checkpoint()) throw std::runtime_error("checkpoint reload failed");
        auto* pawn = w.get_object(game.player_controller, "Pawn");
        int ticks = 0, slopes = 0, peak = 0;
        bool inverted = false, finished = false;
        float min_gap = INFINITY;
        for (int i = 0; i < 160; ++i) {
            PadSample pad{};
            pad.dt = 1.f/30;
            pad.ly = 0;
            if (i == 48 || i == 49) pad.rx = 1;
            if (!roll && i >= 88 && i <= 90) pad.rx = 255;
            if (roll ? i >= 81 && i <= 86 : i >= 103 && i < 114) pad.buttons = MeL2;
            if (!session.tick(pad)) throw std::runtime_error("SP01 tick failed");
            if (w.get_byte(pawn, "MovementState") != (roll ? 91 : 16)) {
                if (!ticks) continue;
                finished = true;
                break;
            }
            ++ticks;
            slopes += w.get_vec(pawn, "Floor").z < .999f;
            PlayerCameraPOV view;
            if (!session.player_view(view, why)) throw std::runtime_error(why);
            CHECK_NEAR(session.near_clip(), 10.f, .001f);
            auto* tree = animtree_runtime_for_object(w, w.get_object(pawn, "CustomFullBodyNode1p"));
            Vec3 eye{};
            if (!tree || !tree->bone_transform(names().make("EyeJoint"), 0, &eye, nullptr))
                throw std::runtime_error("missing SP01 EyeJoint");
            if (!roll) peak = std::max(peak, check_slope_pose(w, pawn, *tree, ticks));
            CHECK_NEAR(view.location.x, eye.x, .01f);
            CHECK_NEAR(view.location.y, eye.y, .01f);
            CHECK_NEAR(view.location.z, eye.z, .01f);
            // These unarmed clips have no delta camera track. GOG 012B0670
            // decomposes the component-space eye. TdPlayerPawn.CalcCamera
            // @107..212 remaps its angles to (-roll, pitch, -yaw).
            BoneXform joint{};
            if (!tree->bone_transform(names().make("EyeJoint"), 1, nullptr, &joint.rot))
                throw std::runtime_error("missing SP01 component-space eye");
            const auto matrix = mat4_from_xform(joint);
            const auto* m = matrix.m;
            auto units = [](float angle) { return int(std::round(angle * 10430.378f)); };
            const auto look = w.get_rot(game.player_controller, "Rotation");
            CHECK(std::abs(int16_t(view.rotation.pitch - look.pitch +
                                   units(std::asin(std::clamp(m[9], -1.f, 1.f))))) <= 2);
            CHECK(std::abs(int16_t(view.rotation.yaw - look.yaw - units(std::atan2(-m[8], m[10])))) <= 2);
            CHECK(std::abs(int16_t(view.rotation.roll - look.roll + units(std::atan2(m[1], m[5])))) <= 2);
            inverted |= std::abs(int16_t(view.rotation.roll)) > 30000;
            if (!upper.empty()) {
                if (!cast.capture(w) || !cast.first_person_visible() ||
                    !cast.skin_multi(upper.data(), lower.data(), nullptr, 0))
                    throw std::runtime_error("SP01 first-person mesh unavailable");
                min_gap = std::min(min_gap, check_clearance(cast, upper, lower, view.location));
            }
        }
        std::printf("    SP01 %s ticks=%d slopes=%d mesh=%d clearance>=%.3f\n",
                    roll ? "SkillRoll" : "Slide", ticks, slopes, int(!upper.empty()), min_gap);
        CHECK(finished && inverted == roll);
        if (roll) CHECK_EQ(ticks, 37);
        else CHECK(slopes >= 6);
        if (!roll) CHECK(peak >= 1500);
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_slide_pose_sp01_roll_and_ramp) { sp01_slide(false); }
TEST(me_slide_pose_sp01_particle_reset_on_material_change) { sp01_slide(true); }
