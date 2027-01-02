// Real cooked camera + raw physical pad proof. Forked to isolate the engine's
// process-lifetime subsystem registries, like the existing replay fixture.
#include "core/scenario.h"
#include "core/game.h"
#include "core/player.h"
#include "core/world.h"
#include "core/package.h"
#include "core/animtree.h"
#include "core/props.h"
#include "core/linker.h"
#include "core/movement.h"
#include "core/script.h"
#include "test.h"
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
using namespace amr;
namespace {
class PadHost : public ScenarioHost {
public:
    double now_ms() override { return 0; }
    bool file_exists(const std::string& p) override {
        FILE* f = std::fopen(p.c_str(), "rb"); if (!f) return false; std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& p, bool, std::string* e) override {
        return Package::load_file(p, e);
    }
    void log(const std::string&) override {}
    void error(const std::string& text) override { std::printf("    %s\n", text.c_str()); }
};
int live_proof() {
    PadHost host;
    ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true;
    opt.ticks = 240;
    CHECK(host.file_exists(opt.package_dir + "/AliceGame.upk"));
    if (!host.file_exists(opt.package_dir + "/AliceGame.upk")) return 1;
    Vec3 start{}, previous{};
    float raw_max = 0.f, raw_previous = 0.f, root_reset = 0.f, min_boom = 1e9f;
    float check_floor_max = 200.f, check_floor_reset = 100.f;
    int moving = 0, root_frames = 0, camera_hidden = 0;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        if (f.frame == 0) start = previous = f.world->get_vec(f.game->pawn, "Location");
        const float sequence[] = {.02f, .04f, .025f, .035f};
        *dt = sequence[f.frame % 4];
        PadSample pad; pad.dt = *dt;
        pad.ly = f.frame >= 30 && f.frame < 170 ? 0 : 128;
        f.player->apply_pad(pad);
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        auto& w = *f.world;
        auto* pawn = f.game->pawn;
        Vec3 pos = w.get_vec(pawn, "Location");
        CHECK(pos.x <= previous.x + .01f); // west-facing corridor: never roll back
        const float dx = pos.x - previous.x, dy = pos.y - previous.y;
        CHECK(std::sqrt(dx*dx + dy*dy) <= 585.f * .04f + .1f);
        if (dx < -.1f) ++moving;
        previous = pos;
        PlayerCameraPOV pov;
        CHECK(f.player->camera_pov(&pov));
        CHECK(pov.fov >= 60.f && pov.fov <= 120.f);
        // Script GetCameraViewPoint and rendering share these exact cache bits.
        int viewpoint_fields = 0;
        w.event_parms(f.player->player_camera(), "GetCameraViewPoint", {},
            [&](Function* fn, const uint8_t* p) {
                for (auto* field : fn->own_props) {
                    if (names().str(field->name) == "OutCamLoc") {
                        ++viewpoint_fields; CHECK(!std::memcmp(&pov.location, p + field->offset, sizeof(Vec3))); }
                    if (names().str(field->name) == "OutCamRot") {
                        ++viewpoint_fields; CHECK(!std::memcmp(&pov.rotation, p + field->offset, sizeof(Rot3))); }
                }
            });
        CHECK_EQ(viewpoint_fields, 2);
        float ex = pov.location.x-pos.x, ey=pov.location.y-pos.y;
        const float boom = std::sqrt(ex*ex+ey*ey);
        min_boom = std::min(boom, min_boom);
        bool hidden = w.get_bool(f.player->player_camera(), "bAliceHidden");
        camera_hidden += hidden;
        if (!hidden) CHECK(boom > 34.f); // camera outside Alice's collision cylinder
        Object* mesh = nullptr;
        auto* mp = w.prop_of(pawn, "Mesh");
        if (mp) std::memcpy(&mesh, pawn->props + mp->offset, sizeof mesh);
        auto* tree = animtree_runtime(w, mesh);
        CHECK(tree && tree->valid());
        if (tree && tree->valid()) {
            const bool london = tree->mesh()->name.find("AliceL") != std::string::npos;
            std::vector<BoneXform> raw, locked;
            CHECK(tree->render_bones(&raw)); CHECK(tree->render_bones(&locked, true));
            for (size_t i = 0; i < tree->mesh()->bones.size(); ++i) {
                const auto& bone = tree->mesh()->bones[i];
                if (bone.name != "Bip01") continue;
                CHECK_NEAR(locked[i].pos.y, bone.ref.pos.y, 1e-5);
                // In-place drops forward (Y) travel and keeps the cooked lateral
                // sway. The London clip's sway is small but not bit-zero, so the
                // X/Z equality is measured against that tolerance.
                CHECK_NEAR(raw[i].pos.x, locked[i].pos.x, 1e-3f);
                CHECK_NEAR(raw[i].pos.z, locked[i].pos.z, 1e-3f);
                raw_max = std::max(raw_max, std::fabs(raw[i].pos.y-bone.ref.pos.y));
                if (f.frame > 45 && f.frame < 90) root_reset = std::max(root_reset, raw_previous-raw[i].pos.y);
                raw_previous = raw[i].pos.y;
                ++root_frames;
            }
            if (f.frame == 0) {
                std::printf("    live pad tree %s\n", tree->mesh()->name.c_str());
                // The London AliceL_Run clip's root travel is smaller than the
                // wonderland AliceW_Run clip; both must still prove real travel.
                if (london) { check_floor_max = 150.f; check_floor_reset = 40.f; }
            }
        }
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    CHECK_EQ(stats.script_error_groups, size_t(0));
    CHECK_EQ(stats.ticks_done, opt.ticks);
    CHECK(start.x - previous.x > 1000.f);
    CHECK(moving > 60); CHECK_EQ(root_frames, opt.ticks);
    CHECK(raw_max > check_floor_max); CHECK(root_reset > check_floor_reset);
    std::printf("    live pad: %d frames, west %.2f uu, moving %d, root drift %.2f reset %.2f locked Y; min camera XY %.2f, hidden %d, script errors %zu\n",
        stats.ticks_done,start.x-previous.x,moving,raw_max,root_reset,min_boom,camera_hidden,stats.script_error_groups);
    return amrtest::g_failures ? 1 : 0;
}
int jamb_slide_proof() {
    // The attended pad's first door-corner stop: the box stands in the doorway
    // with its -x face exactly on BlockingVolume_11's jamb edge (tri863 at
    // y 2352.749, x <= 34845.336) and the stick asks for the shouted diagonal,
    // south through the opening with a west component. The recorded pose and
    // controller yaw are the host replay's at frame 23506.
    PadHost host;
    ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true;
    opt.ticks = 120;
    const Vec3 jamb{34869.94f, 2348.09f, 116782.99f};
    Vec3 last{};
    int at = 0;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = .027f;
        if (f.frame == 20) {
            f.world->set_vec(f.game->pawn, "Location", jamb);
            f.world->set_rot(f.game->pawn, "Rotation", Rot3{0,-18744,0});
            f.world->set_rot(f.game->player_controller, "Rotation", Rot3{0,-18744,0});
            last = jamb;
            at = 20;
        }
        PadSample pad; pad.dt = *dt;
        pad.ly = 0;  // full forward, in the controller's south-south-west facing
        f.player->apply_pad(pad);
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        if (f.frame > at) last = f.world->get_vec(f.game->pawn, "Location");
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    CHECK_EQ(stats.script_error_groups, size_t(0));
    const float dy = jamb.y - last.y;  // south through the doorway
    std::printf("    jamb slide: south %.2f uu in %d frames, end (%.2f %.2f)\n", dy,
                opt.ticks - at, last.x, last.y);
    // The slide stops on StaticMeshActor_210_SMC's convex hull behind the
    // doorway (tri113912, normal +Y) with the jamb still on the west, so the
    // pawn ends in a real corner; before CO it never left the jamb (0.00 uu).
    CHECK(dy > 10.f);
    return amrtest::g_failures ? 1 : 0;
}

int wall_turn_proof() {
    PadHost host;
    ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true;
    opt.ticks = 380;
    const Vec3 stuck{34869.38f, 2355.25f, 116782.99f};
    Vec3 last{};
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = .02f;
        if (f.frame == 200) {
            f.world->set_vec(f.game->pawn, "Location", stuck);
            f.world->set_rot(f.game->pawn, "Rotation", Rot3{0,-21579,0});
            f.world->set_rot(f.game->player_controller, "Rotation", Rot3{0,0,0});
            for (const Vec3 delta : {Vec3{-10,0,0}, Vec3{0,-10,0}, Vec3{10,0,0}}) {
                SweepHit hit;
                const bool blocked = movement_collision()->sweep_cylinder(stuck,
                    Vec3{stuck.x+delta.x,stuck.y+delta.y,stuck.z},34,78,&hit);
                std::printf("    stuck probe delta %.0f %.0f hit %d source %s tri %d actor %s comp %s t %.6f normal %.3f %.3f %.3f\n",
                    delta.x,delta.y,int(blocked),collision_source_name(hit.source),hit.triangle,
                    hit.actor ? hit.actor->path().c_str() : "None",
                    hit.component ? hit.component->path().c_str() : "None",
                    hit.time,hit.normal.x,hit.normal.y,hit.normal.z);
                // The box stands with its -x face on the jamb's vertical edge
                // (BlockingVolume_11 tri865's corner at x 34845.336): west runs
                // into the volume, while east and south run along the edge and
                // only touch it. A t=0 contact that the move does not enter is
                // a graze, not a block (CO: the door corner must not pin the
                // pawn). Before that rule south falsely blocked.
                if (delta.x < 0) CHECK(blocked);
                else CHECK(!blocked);
            }
        }
        PadSample pad; pad.dt = *dt;
        pad.ly = f.frame >= 200 && f.frame < 300 ? 0 : 128; // camera faces east; turn out of the recorded corner
        f.player->apply_pad(pad);
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        last = f.world->get_vec(f.game->pawn, "Location");
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    CHECK_EQ(stats.script_error_groups, size_t(0));
    const float dx=last.x-stuck.x,dy=last.y-stuck.y;
    std::printf("    stopped east escape: %.2f uu (%.2f %.2f)\n", std::sqrt(dx*dx+dy*dy),dx,dy);
    CHECK(std::sqrt(dx*dx+dy*dy) > 50.f);
    return amrtest::g_failures ? 1 : 0;
}

// The same stationary right turn from a headless input range instead of the
// pad: the cooked UpdateAccel holds translation for the fast turn and the
// host commits the input yaw in one update for both input sources.
int headless_instant_turn_proof() {
    PadHost host; ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.ticks = 64;
    std::string why;
    CHECK(parse_input_schedule("strafe:60-63", &opt.inputs, &why));
    Vec3 start{};
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        if (f.frame == 59) start = f.world->get_vec(f.game->pawn, "Location");
        if (f.frame < 60) return true;
        const int actual = f.world->get_rot(f.game->pawn, "Rotation").yaw;
        int delta = (actual + 16384) & 65535; if (delta > 32767) delta -= 65536;
        if (f.frame == 60) CHECK(std::abs(delta) <= 2);
        const Vec3 pos = f.world->get_vec(f.game->pawn, "Location");
        if (f.frame == 63) CHECK(std::hypot(pos.x - start.x, pos.y - start.y) > .1f);
        return true;
    };
    ScenarioStats stats; CHECK_EQ(run_scenario(host,opt,&stats),0);
    return amrtest::g_failures ? 1 : 0;
}

int instant_turn_proof(int lx, int ly, int yaw) {
    PadHost host; ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true; opt.ticks = 64;
    Vec3 start{};
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        *dt = 1.f / 30.f;
        if (f.frame == 60) start = f.world->get_vec(f.game->pawn, "Location");
        PadSample p; p.dt = *dt;
        if (f.frame >= 60) { p.lx = lx; p.ly = ly; }
        f.player->apply_pad(p); return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        if (f.frame == 1) {
            CHECK_NEAR(f.world->get_float(f.game->pawn, "MaxRunningSpeed"), 400.f, 1e-5f);
            CHECK_NEAR(f.world->get_float(f.game->pawn, "MaxWalkingSpeed"), 150.f, 1e-5f);
            CHECK_EQ(f.world->get_byte(f.game->pawn, "CamBehaviorStyle"),1);
            CHECK_NEAR(f.world->get_float(f.game->pawn, "AliceCameraFOV"),70.f,1e-5f);
        }
        if (f.frame < 60) return true;
        const int actual = f.world->get_rot(f.game->pawn, "Rotation").yaw;
        int delta = (actual - yaw) & 65535; if (delta > 32767) delta -= 65536;
        if (f.frame == 60) CHECK(std::abs(delta) <= 2); // original: full requested yaw in one update
        PlayerCameraPOV pov; CHECK(f.player->camera_pov(&pov));
        CHECK_EQ(pov.rotation.yaw, -32768); // stationary turn keeps input/view basis
        Vec3 pos = f.world->get_vec(f.game->pawn, "Location");
        const float distance = std::hypot(pos.x-start.x, pos.y-start.y);
        if (f.frame == 60) CHECK_NEAR(distance, 0.f, 1e-5f);
        if (f.frame == 62) CHECK(distance > .1f); // cooked gate releases next update
        return true;
    };
    ScenarioStats stats; CHECK_EQ(run_scenario(host,opt,&stats),0);
    CHECK_EQ(stats.script_error_groups,size_t(0));
    return amrtest::g_failures ? 1 : 0;
}

int walk_cadence_proof() {
    PadHost host; ScenarioOptions opt;
    const char* data=std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir=data?data:"../amr-data/packages";opt.live_pad=true;opt.ticks=150;
    int walks=0;
    animtree_set_trace_options(false,1);
    animtree_set_frame_observer([&](const AnimFrameTrace& trace) {
        for (const auto& leaf:trace.leaves) if (leaf.weight>.9f && leaf.sequence=="AliceL_Walk") {
            CHECK_NEAR(leaf.rate,1.2f,1e-5f);++walks;
        }
    });
    opt.frames.begin=[&](const ScenarioFrame& frame,float* dt) {
        *dt=1.f/30.f;PadSample pad;pad.dt=*dt;pad.ly=frame.frame>=30?71:128;
        frame.player->apply_pad(pad);return true;
    };
    ScenarioStats stats;CHECK_EQ(run_scenario(host,opt,&stats),0);
    CHECK_EQ(stats.script_error_groups,size_t(0));CHECK(walks>20);
    animtree_set_frame_observer({});return amrtest::g_failures?1:0;
}

int half_turn_proof(bool front, bool running, int lx) {
    PadHost host; ScenarioOptions opt;
    const char* data = std::getenv("AMR_PACKAGE_DIR");
    opt.package_dir = data ? data : "../amr-data/packages";
    opt.live_pad = true; opt.ticks = 100;
    int turned = -1, accelerated = -1;
    opt.frames.begin = [&](const ScenarioFrame& f, float* dt) {
        auto& w=*f.world; auto* pawn=f.game->pawn;
        *dt=1.f/30.f;
        PadSample p; p.dt=*dt;
        if (running && f.frame>=30 && f.frame<60) p.ly=0;
        if (f.frame>=60) {p.ly=front?0:255;p.lx=lx;}
        f.player->apply_pad(p);
        if (f.frame==59) {
            // Equal physical facing with multiple complete turns accumulated.
            Rot3 r=w.get_rot(pawn,"Rotation");r.yaw += 3*65536;
            w.set_rot(pawn,"Rotation",r);
            if (!running) w.set_vec(pawn,"Velocity",{.00005f,-.00005f,0.f});
            if (front) {
                auto* camera=f.player->player_camera();
                auto* cc=w.prop_of(camera,"CameraCache");
                auto* pov=static_cast<Struct*>(cc->ref)->find_prop(names().make("POV"));
                auto* rot=static_cast<Struct*>(pov->ref)->find_prop(names().make("Rotation"));
                Rot3 view{0,0,0};
                std::memcpy(camera->props+cc->offset+pov->offset+rot->offset,&view,sizeof view);
                w.set_rot(f.game->player_controller,"Rotation",view);
            }
        }
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f,double) {
        auto& w=*f.world;auto* pawn=f.game->pawn;
        if (const char* dir=std::getenv("AMR_HALF_TURN_TRACE_DIR")) {
            char file[1024];
            std::snprintf(file,sizeof file,"%s/front%d-running%d-lx%d.csv",dir,front,running,lx);
            if(FILE* log=std::fopen(file,f.frame==0?"w":"a")) {
                PlayerCameraPOV camera;f.player->camera_pov(&camera);
                Vec3 v=w.get_vec(pawn,"Velocity"),a=w.get_vec(pawn,"Acceleration");
                if(f.frame==0)std::fprintf(log,"frame,yaw,speed,camera_yaw,ax,ay\n");
                std::fprintf(log,"%d,%d,%.9g,%d,%.9g,%.9g\n",f.frame,
                    w.get_rot(pawn,"Rotation").yaw,std::hypot(v.x,v.y),camera.rotation.yaw,a.x,a.y);
                std::fclose(log);
            }
        }
        if(f.frame<60)return true;
        int yaw=w.get_rot(pawn,"Rotation").yaw & 65535;
        // Opposite initial west-facing pawn; variants lie within 11 degrees of east.
        if (yaw<2200 || yaw>65536-2200) {if(turned<0)turned=f.frame;}
        auto a=w.get_vec(pawn,"Acceleration");
        if(a.x>100.f && accelerated<0)accelerated=f.frame;
        return true;
    };
    ScenarioStats st;CHECK_EQ(run_scenario(host,opt,&st),0);
    CHECK_EQ(st.script_error_groups,size_t(0));
    CHECK(turned>=60 && turned<=70);CHECK(accelerated>turned && accelerated<=72);
    std::printf("    half turn front=%d running=%d lx=%d turn=%d accel=%d\n",
                front,running,lx,turned,accelerated);
    return amrtest::g_failures?1:0;
}

}
TEST(live_pad_cooked_camera_and_in_place_locomotion_required_data) {
    std::fflush(stdout);
    pid_t child = fork(); CHECK(child >= 0); if (child < 0) return;
    if (!child) { int rc = live_proof(); std::fflush(stdout); _exit(rc); }
    int result = 0;
    CHECK_EQ(waitpid(child, &result, 0), child); CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result), 0);
}

TEST(live_pad_slides_along_the_recorded_door_jamb_required_data) {
    std::fflush(stdout);
    pid_t child = fork(); CHECK(child >= 0); if (child < 0) return;
    if (!child) { int rc = jamb_slide_proof(); std::fflush(stdout); _exit(rc); }
    int result = 0;
    CHECK_EQ(waitpid(child, &result, 0), child); CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result), 0);
}

TEST(live_pad_stationary_fast_turn_escapes_recorded_corner_required_data) {
    std::fflush(stdout);
    pid_t child = fork(); CHECK(child >= 0); if (child < 0) return;
    if (!child) { int rc = wall_turn_proof(); std::fflush(stdout); _exit(rc); }
    int result = 0;
    CHECK_EQ(waitpid(child, &result, 0), child); CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result), 0);
}

TEST(live_pad_original_instant_turn_90_135_180_required_data) {
    const int cases[][3] = {{255,128,-16384},{255,255,-8192},{128,255,0}};
    for (const auto& c : cases) {
        std::fflush(stdout); pid_t child = fork(); CHECK(child >= 0);
        if (child < 0) return;
        if (!child) { int rc = instant_turn_proof(c[0],c[1],c[2]); std::fflush(stdout); _exit(rc); }
        int result = 0; CHECK_EQ(waitpid(child,&result,0),child); CHECK(WIFEXITED(result));
        if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result),0);
    }
}

TEST(headless_input_stationary_fast_turn_commits_the_input_yaw_required_data) {
    std::fflush(stdout); pid_t child = fork(); CHECK(child >= 0); if (child < 0) return;
    if (!child) { int rc = headless_instant_turn_proof(); std::fflush(stdout); _exit(rc); }
    int result = 0; CHECK_EQ(waitpid(child,&result,0),child); CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result),0);
}

TEST(live_pad_original_walk_clip_and_cadence_required_data) {
    std::fflush(stdout);pid_t child=fork();CHECK(child>=0);if(child<0)return;
    if(!child){int rc=walk_cadence_proof();std::fflush(stdout);_exit(rc);}
    int result=0;CHECK_EQ(waitpid(child,&result,0),child);CHECK(WIFEXITED(result));
    if(WIFEXITED(result))CHECK_EQ(WEXITSTATUS(result),0);
}

TEST(live_pad_half_turn_residual_wrapped_yaw_and_front_camera_required_data) {
    for (bool front : {false,true}) for (bool running : {false,true})
        for(int lx : {128,74,182}) {
            std::fflush(stdout);pid_t child=fork();CHECK(child>=0);if(child<0)return;
            if(!child){int rc=half_turn_proof(front,running,lx);std::fflush(stdout);_exit(rc);}
            int result=0;CHECK_EQ(waitpid(child,&result,0),child);CHECK(WIFEXITED(result));
            if(WIFEXITED(result))CHECK_EQ(WEXITSTATUS(result),0);
        }
}

TEST(configured_pawn_animation_native_uses_cooked_slot_and_ends_required_data) {
    std::fflush(stdout);
    const pid_t child = fork();
    CHECK(child >= 0);
    if (child < 0) return;
    if (!child) {
        PadHost host;
        ScenarioOptions opt;
        const char* data = std::getenv("AMR_PACKAGE_DIR");
        opt.package_dir = data ? data : "../amr-data/packages";
        opt.live_pad = true;
        opt.ticks = 39;
        Object* slot = nullptr;
        Object* outgoing = nullptr;
        AnimTreeRuntime* tree = nullptr;
        std::unique_ptr<Vm> native_vm;
        int32_t first = -1;
        int32_t last = -1;
        int32_t active = -1;
        auto integer = [](World& world, Object* object, const char* name) {
            int32_t value = 0;
            if (Property* p = world.prop_of(object, name))
                std::memcpy(&value, object->props + p->offset, sizeof value);
            return value;
        };
        opt.frames.end = [&](const ScenarioFrame& frame, double) {
            World& world = *frame.world;
            Object* pawn = frame.game->pawn;
            auto play = [&](uint8_t index, uint8_t mode, std::initializer_list<Name> clips, float rate,
                            bool loop, bool end_notify) {
                Function* fn = native_vm->find_function(pawn, names().make("PlayConfigAnim"));
                NativeFn native = fn ? native_vm->native_of(fn) : nullptr;
                if (!native) return false;
                std::vector<uint8_t> storage(size_t(fn->props_size), 0);
                uint8_t* parms = storage.data();
                auto pack = [&] {
                    auto member = [&](const char* name) { return fn->find_prop(names().make(name)); };
                    Property* config = member("AnimConfig");
                    Struct* type = prop_struct_type(config);
                    uint8_t* bytes = parms + config->offset;
                    auto field = [&](const char* name) { return type->find_prop(names().make(name)); };
                    auto value = [&](const char* name, auto v) {
                        std::memcpy(bytes + field(name)->offset, &v, sizeof v);
                    };
                    auto flag = [&](const char* name, bool enabled) {
                        Property* p = field(name);
                        bool_set(p, bytes + p->offset, enabled);
                    };
                    auto* names_array = reinterpret_cast<ScriptArray*>(bytes + field("AnimationNames")->offset);
                    array_resize(*names_array, int32_t(clips.size()), sizeof(Name));
                    if (clips.size()) std::memcpy(names_array->data, clips.begin(), clips.size() * sizeof(Name));
                    value("BlendNodeIndex", index);
                    value("AnimPlayType", mode);
                    value("PlayRate", rate);
                    value("BlendInTime", 0.1f);
                    value("BlendOutTime", 0.2f);
                    const uint8_t translation[] = {1, 2, 0};
                    const uint8_t rotation[] = {2, 0, 1};
                    CHECK_EQ(field("RootBoneTransitionOption")->size(), 3);
                    CHECK_EQ(field("RootBoneRotationOption")->size(), 3);
                    std::memcpy(bytes + field("RootBoneTransitionOption")->offset, translation, sizeof translation);
                    std::memcpy(bytes + field("RootBoneRotationOption")->offset, rotation, sizeof rotation);
                    flag("bLoop", loop);
                    flag("bCauseActorAnimEnd", end_notify);
                    const int32_t ignored_index = 255;
                    const int32_t config_type = 77;
                    std::memcpy(parms + member("BlendNodeIndex")->offset, &ignored_index, sizeof ignored_index);
                    std::memcpy(parms + member("configtype")->offset, &config_type, sizeof config_type);
                };
                pack();
                Frame call;
                call.node = fn;
                call.object = pawn;
                call.locals = parms;
                call.parm_buffer = true;
                bool ok = true;
                try {
                    native(*native_vm, call, pawn, nullptr);
                } catch (const VmError& error) {
                    std::printf("    %s\n", error.message.c_str());
                    ok = false;
                }
                struct_destroy(fn, parms);
                return ok;
            };
            auto invoke = [&](Object* object, const char* name,
                              const std::function<void(Function*, uint8_t*)>& fill = {},
                              uint8_t* result = nullptr) {
                Function* fn = native_vm->find_function(object, names().make(name));
                NativeFn native = fn ? native_vm->native_of(fn) : nullptr;
                CHECK(native);
                if (!native) return;
                std::vector<uint8_t> parms(size_t(fn->props_size), 0);
                if (fill) fill(fn, parms.data());
                Frame call;
                call.node = fn;
                call.object = object;
                call.locals = parms.data();
                call.parm_buffer = true;
                native(*native_vm, call, object, result);
                struct_destroy(fn, parms.data());
            };
            auto stop = [&](std::initializer_list<Name> names_to_stop, float blend_out = 0.f,
                            bool notify = false, bool end = false, bool force_stop = true) {
                invoke(pawn, "StopConfigAnim", [&](Function* fn, uint8_t* parms) {
                    const Property* config = fn->find_prop(names().make("AnimConfig"));
                    const Struct* type = prop_struct_type(config);
                    const Property* names_field = type->find_prop(names().make("AnimationNames"));
                    auto* clips = reinterpret_cast<ScriptArray*>(parms + config->offset + names_field->offset);
                    array_resize(*clips, int32_t(names_to_stop.size()), sizeof(Name));
                    std::memcpy(clips->data, names_to_stop.begin(), names_to_stop.size() * sizeof(Name));
                    parms[config->offset + type->find_prop(names().make("BlendNodeIndex"))->offset] = 1;
                    const Property* blend = fn->find_prop(names().make("BlendOutTime"));
                    std::memcpy(parms + blend->offset, &blend_out, sizeof blend_out);
                    const Property* force = fn->find_prop(names().make("bForceStop"));
                    bool_set(force, parms + force->offset, force_stop);
                    const Property* force_notify = fn->find_prop(names().make("bForceAnimNotify"));
                    bool_set(force_notify, parms + force_notify->offset, notify);
                    const Property* force_end = fn->find_prop(names().make("bForceAnimEnd"));
                    bool_set(force_end, parms + force_end->offset, end);
                });
            };
            auto selected_sequence = [&](Object* node) {
                Object* sequence = nullptr;
                invoke(node, "GetCustomAnimNodeSequence", {}, reinterpret_cast<uint8_t*>(&sequence));
                return sequence;
            };
            const Name idle = names().make("AliceL_Idle");
            const Name walk = names().make("AliceL_Walk");
            if (frame.frame == 2) {
                native_vm = std::make_unique<Vm>(*frame.linker);
                native_vm->world = &world;
                register_anim_natives(*native_vm, world);
                Object* mesh = nullptr;
                if (Property* p = world.prop_of(pawn, "Mesh"))
                    std::memcpy(&mesh, pawn->props + p->offset, sizeof mesh);
                tree = animtree_runtime(world, mesh);
                CHECK(tree && tree->valid());
                Property* slots = world.prop_of(pawn, "AnimBlendNodes");
                CHECK(slots);
                if (!tree || !slots) return false;
                ScriptArray array;
                std::memcpy(&array, pawn->props + slots->offset, sizeof array);
                CHECK(array.num > 0);
                if (array.num <= 0) return false;
                std::memcpy(&slot, array.data, sizeof slot);
                CHECK(slot && tree->find_sequence(idle) && tree->find_sequence(walk));
                if (!slot) return false;
                CHECK(play(255, 0, {idle}, 1.0f, false, true));
                CHECK(tree->custom_sequence(slot) == nullptr);
                first = integer(world, slot, "DynamicStartIndex");
                last = integer(world, slot, "DynamicEndIndex");
                CHECK(last > first);
                const Property* index = world.prop_of(slot, "CurrentDynamicAnimIndex");
                CHECK(index);
                if (!index) return false;
                const int32_t no_child = 0;
                std::memcpy(slot->props + index->offset, &no_child, sizeof no_child);
                CHECK(selected_sequence(slot) == nullptr);
                CHECK_EQ(integer(world, slot, "CurrentDynamicAnimIndex"), 0);
                active = first;
                core_natives_seed(23);
                const uint32_t first_draw = core_natives_random_draw();
                core_natives_seed(23);
                CHECK(play(0, 0, {idle}, 100.0f, false, true));
                CHECK_EQ(core_natives_random_draw(), first_draw);
                outgoing = tree->custom_sequence(slot);
                CHECK(outgoing && tree->played_animation(slot) == idle);
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), active);
                CHECK(world.get_bool(outgoing, "bCauseActorAnimEnd"));
                CHECK_NEAR(world.get_float(outgoing, "CurrentTime"), 0.0, 1e-6);
                const uint8_t translation[] = {1, 2, 0};
                const uint8_t rotation[] = {2, 0, 1};
                for (const auto& option : {std::pair{"RootBoneOption", translation},
                                           std::pair{"RootRotationOption", rotation}}) {
                    Property* p = world.prop_of(outgoing, option.first);
                    CHECK(p && p->size() == 3 && !std::memcmp(outgoing->props + p->offset, option.second, 3));
                }
            } else if (frame.frame == 3 && slot) {
                CHECK(play(0, 1, {walk, idle}, 0.0001f, true, true));
                Object* current = tree->custom_sequence(slot);
                CHECK(current && current != outgoing && tree->played_animation(slot) == walk);
                active = active < last ? active + 1 : first;
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), active);
                CHECK(!world.get_bool(outgoing, "bCauseActorAnimEnd"));
                CHECK(world.get_bool(current, "bCauseActorAnimEnd"));
                CHECK(world.get_bool(current, "bLooping"));
                CHECK_NEAR(world.get_float(current, "Rate"), 1.0, 1e-6);
            } else if (frame.frame == 10 && slot) {
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), active);
                CHECK(world.get_bool(slot, "bIsPlayingCustomAnim"));
                const Name choices[] = {walk, idle};
                core_natives_seed(23);
                const uint32_t choice = core_natives_random_draw() % 2;
                const uint32_t following_draw = core_natives_random_draw();
                core_natives_seed(23);
                CHECK(play(0, 0, {choices[0], choices[1]}, 100.0f, false, true));
                CHECK(tree->played_animation(slot) == choices[choice]);
                CHECK_EQ(core_natives_random_draw(), following_draw);
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), active < last ? active + 1 : first);
                CHECK_NEAR(world.get_float(slot, "CurrentPendingBlendOutTime"), 0.2, 1e-6);
                // Removing unrelated level objects must keep the active slot
                // clock and its natural completion callback.
                Object unloaded;
                animtree_remove_level(world, {&unloaded});
            } else if (frame.frame == 30 && slot) {
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), 0);
                CHECK(!world.get_bool(slot, "bIsPlayingCustomAnim"));
            } else if (frame.frame == 31 && slot) {
                CHECK(play(0, 0, {walk}, 1.f, true, true));
                Object* current = tree->configured_sequence(slot);
                CHECK(current);
                if (!current) return false;
                world.set_name(current, "SynchGroupName", names().make("TestSync"));
                Name numbered = walk;
                ++numbered.number;
                stop({numbered});
                CHECK(world.get_bool(current, "bPlaying"));
                CHECK(world.get_bool(current, "bCauseActorAnimEnd"));
                stop({walk});
                CHECK(!world.get_bool(current, "bPlaying"));
                CHECK(!world.get_bool(current, "bCauseActorAnimEnd"));
                CHECK(world.get_name(current, "SynchGroupName").none());
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), 0);
                CHECK(tree->configured_sequence(slot) == current);
                CHECK(play(0, 0, {walk}, 1.f, true, true));
                invoke(pawn, "StopAllConfigAnim");
                CHECK(!world.get_bool(tree->configured_sequence(slot), "bCauseActorAnimEnd"));
                Object* weapon = native_vm->new_object(frame.linker->find_class("AliceGame.VorpalBlade"),
                                                       nullptr, names().make("TestWeaponSlot"));
                world.set_object(weapon, "SlotNode", nullptr);
                invoke(weapon, "StopWeaponSlotAnim");
                world.set_object(weapon, "SlotNode", slot);
                Property* weapon_mesh = world.prop_of(weapon, "Mesh");
                Property* pawn_mesh = world.prop_of(pawn, "Mesh");
                CHECK(weapon_mesh && pawn_mesh);
                if (!weapon_mesh || !pawn_mesh) return false;
                std::memcpy(weapon->props + weapon_mesh->offset, pawn->props + pawn_mesh->offset, sizeof(Object*));
                const auto* dynamic_index = world.prop_of(slot, "CurrentDynamicAnimIndex");
                std::memcpy(slot->props + dynamic_index->offset, &last, sizeof last);
                invoke(weapon, "PlayWeaponSlotAnim", [&](Function* fn, uint8_t* parms) {
                    const Property* clip = fn->own_props.front();
                    std::memcpy(parms + clip->offset, &idle, sizeof idle);
                    const float blend_in = .125f, blend_out = .25f;
                    std::memcpy(parms + fn->find_prop(names().make("BlendInTime"))->offset, &blend_in, sizeof blend_in);
                    std::memcpy(parms + fn->find_prop(names().make("BlendOutTime"))->offset, &blend_out, sizeof blend_out);
                });
                current = tree->configured_sequence(slot);
                CHECK(current && world.get_name(current, "AnimSeqName") == idle);
                if (!current) return false;
                CHECK_EQ(integer(world, slot, "CurrentDynamicAnimIndex"), first);
                CHECK(world.get_bool(current, "bPlaying"));
                CHECK(!world.get_bool(current, "bLooping"));
                CHECK(!world.get_bool(current, "bCauseActorAnimEnd"));
                CHECK_EQ(world.get_float(current, "CurrentTime"), 0.f);
                CHECK_EQ(world.get_float(current, "Rate"), 1.f);
                CHECK_EQ(world.get_float(slot, "CurrentPendingBlendOutTime"), .25f);
                invoke(weapon, "StopWeaponSlotAnim", [&](Function* fn, uint8_t* parms) {
                    const float blend_out = .125f;
                    std::memcpy(parms + fn->own_props.front()->offset, &blend_out, sizeof blend_out);
                });
                CHECK(world.get_bool(current, "bPlaying"));
                CHECK(!world.get_bool(slot, "bIsPlayingCustomAnim"));
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), 0);
            } else if (frame.frame == 32 && slot) {
                CHECK(play(0, 0, {walk}, 1.f, true, true));
                Object* current = tree->configured_sequence(slot);
                CHECK(current);
                if (!current) return false;
                const int child = integer(world, slot, "CurrentDynamicAnimIndex");
                stop({walk}, -1.f, true);
                CHECK(!world.get_bool(current, "bPlaying"));
                CHECK(!world.get_bool(current, "bCauseActorAnimEnd"));
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), child);
                CHECK(play(0, 0, {walk}, 1.f, true, true));
                world.set_float(slot, "CurrentPendingBlendOutTime", -1.f);
            } else if (frame.frame == 35 && slot) {
                Object* current = tree->configured_sequence(slot);
                const float elapsed = .25f;
                CHECK(tree->play_anim(current, true, 1.f, true, elapsed, true));
                CHECK(integer(world, slot, "ActiveChildIndex") > 0);
                Function* on_end = native_vm->find_function(pawn, names().make("OnAnimEnd"));
                CHECK(on_end);
                if (!on_end) return false;
                std::vector<uint8_t> observer;
                auto variable = [&](uint8_t opcode, Property* property) {
                    const auto& objects = frame.linker->objects();
                    const auto found = std::find(objects.begin(), objects.end(), property);
                    CHECK(property && found != objects.end());
                    const uint32_t index = uint32_t(found - objects.begin());
                    observer.push_back(opcode);
                    const size_t offset = observer.size();
                    observer.resize(offset + Linker::kScriptPtrSize);
                    std::memcpy(observer.data() + offset, &index, sizeof index);
                };
                for (const auto& pair : {std::pair{"AirControl", "PlayedTime"},
                                         std::pair{"OldAirControl", "ExcessTime"}}) {
                    observer.push_back(EX_Let);
                    variable(EX_InstanceVariable, world.prop_of(pawn, pair.first));
                    variable(EX_LocalVariable, on_end->find_prop(names().make(pair.second)));
                }
                observer.insert(observer.end(), {EX_Return, EX_Nothing, EX_EndOfScript});
                const float air = world.get_float(pawn, "AirControl");
                const float old_air = world.get_float(pawn, "OldAirControl");
                world.set_float(pawn, "AirControl", -1.f);
                world.set_float(pawn, "OldAirControl", -1.f);
                on_end->script.swap(observer);
                stop({walk}, 0.125f, false, true);
                on_end->script.swap(observer);
                CHECK_EQ(world.get_float(pawn, "AirControl"), .25f);
                CHECK_EQ(world.get_float(pawn, "OldAirControl"), 0.f);
                world.set_float(pawn, "AirControl", air);
                world.set_float(pawn, "OldAirControl", old_air);
                CHECK(!world.get_bool(current, "bPlaying"));
                CHECK_EQ(world.get_float(current, "CurrentTime"), elapsed);
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), 0);
                CHECK(world.get_bool(slot, "bIsPlayingCustomAnim"));
                CHECK(play(0, 0, {walk}, 1.f, true, true));
                world.set_float(slot, "CurrentPendingBlendOutTime", -0.0001f);
                CHECK(integer(world, slot, "ActiveChildIndex") > 0);
                stop({walk}, -1.f, false, true);
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), 0);
                CHECK(!world.get_bool(slot, "bIsPlayingCustomAnim"));
            } else if (frame.frame == 36 && slot) {
                CHECK(play(0, 0, {walk}, 1.f, true, true));
                Object* first_sequence = selected_sequence(slot);
                CHECK(play(0, 0, {walk}, 1.f, true, true));
                Object* second_sequence = selected_sequence(slot);
                CHECK(first_sequence && second_sequence && first_sequence != second_sequence);
                CHECK(world.get_name(first_sequence, "AnimSeqName") == walk);
                CHECK(world.get_name(second_sequence, "AnimSeqName") == walk);
            } else if (frame.frame == 37 && slot) {
                Class* slot_class = frame.linker->find_class("AliceGame.AliceGameAnimNode_BlendBySlot_Pawn");
                Object* second_slot = nullptr;
                for (Object* node : tree->nodes()) {
                    if (node != slot && node->is_a(slot_class)) { second_slot = node; break; }
                }
                CHECK(second_slot);
                if (!second_slot) return false;
                const auto* layout = world.prop_of(pawn, "AnimBlendNodes");
                auto& array = *reinterpret_cast<ScriptArray*>(pawn->props + layout->offset);
                const ScriptArray saved = array;
                Object* slots[] = {slot, second_slot, nullptr};
                array = {slots, 2, 3};
                CHECK(play(0, 0, {idle}, 1.f, true, true));
                CHECK(play(1, 0, {walk}, 1.f, true, true));
                Object* left = selected_sequence(slot);
                Object* right = selected_sequence(second_slot);
                const Name group = names().make("Movement");
                world.set_name(left, "SynchGroupName", group);
                world.set_name(right, "SynchGroupName", group);
                Name numbered = walk;
                ++numbered.number;
                stop({idle, numbered}, .125f, false, false, false);
                CHECK(!world.get_bool(left, "bCauseActorAnimEnd"));
                CHECK(world.get_name(left, "SynchGroupName").none());
                CHECK_EQ(integer(world, slot, "ActiveChildIndex"), 0);
                CHECK(world.get_bool(right, "bCauseActorAnimEnd"));
                CHECK(world.get_name(right, "SynchGroupName") == group);

                CHECK(play(0, 0, {idle}, 1.f, true, true));
                world.set_name(selected_sequence(slot), "SynchGroupName", group);
                world.set_name(right, "SynchGroupName", {});
                std::swap(slots[1], slots[2]);
                array.num = 3;
                invoke(pawn, "StopAllConfigAnim");
                CHECK(!world.get_bool(selected_sequence(slot), "bCauseActorAnimEnd"));
                CHECK(world.get_name(selected_sequence(slot), "SynchGroupName").none());
                CHECK(!world.get_bool(right, "bCauseActorAnimEnd"));
                CHECK_EQ(integer(world, second_slot, "ActiveChildIndex"), 0);
                array = saved;
            }
            return true;
        };
        ScenarioStats stats;
        CHECK_EQ(run_scenario(host, opt, &stats), 0);
        CHECK_EQ(stats.ticks_done, opt.ticks);
        CHECK_EQ(stats.script_error_groups, size_t(0));
        std::fflush(stdout);
        _exit(amrtest::g_failures ? 1 : 0);
    }
    int result = 0;
    CHECK_EQ(waitpid(child, &result, 0), child);
    CHECK(WIFEXITED(result));
    if (WIFEXITED(result)) CHECK_EQ(WEXITSTATUS(result), 0);
}
