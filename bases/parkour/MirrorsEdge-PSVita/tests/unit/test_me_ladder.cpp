#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>

#include "core/audio_runtime.h"
#include "core/audio_ring.h"
#include "core/live_camera.h"
#include "core/me_sp01.h"
#include "core/me_campaign.h"
#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "me_opening_locks.h"
#include "test.h"

using namespace amr;

#ifdef ME_COUNT_CONTACT_ALLOCATIONS
static thread_local bool count_contacts = false;
static std::atomic<unsigned> contact_allocations{0};
extern "C" void* __real__Znwm(size_t);
extern "C" void* __real__Znam(size_t);
extern "C" void* __wrap__Znwm(size_t n) {
    if (count_contacts) ++contact_allocations;
    return __real__Znwm(n);
}
extern "C" void* __wrap__Znam(size_t n) {
    if (count_contacts) ++contact_allocations;
    return __real__Znam(n);
}
#endif

namespace {
ScriptArray array(World& w, Object* o, const char* field, size_t stride) {
    auto* p = w.prop_of(o, field);
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!inner || prop_element_stride(inner) != stride) throw std::runtime_error(field);
    ScriptArray a;
    std::memcpy(&a, o->props + p->offset, sizeof a);
    if (!a.data || !a.num) throw std::runtime_error(field);
    return a;
}

// Query the PC functions through the same VM registration as the moves.
template<class R, class A = int32_t>
R query(World& w, Object* volume, const char* name, A arg = {}) {
    R result{};
    const bool ok = w.event_parms(volume, name, [&](Function* fn, uint8_t* args) {
        for (auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
            if (p->size() != sizeof arg) throw std::runtime_error(name);
            std::memcpy(args + p->offset, &arg, sizeof arg);
        }
    }, [&](Function* fn, const uint8_t* args) {
        auto* p = fn->return_prop;
        if (!p || p->size() != sizeof result) throw std::runtime_error(name);
        std::memcpy(&result, args + p->offset, sizeof result);
    }, true);
    if (!ok) throw std::runtime_error(name);
    return result;
}

void check_position(Vec3 actual, Vec3 expected) {
    CHECK_NEAR(actual.x, expected.x, .05);
    CHECK_NEAR(actual.y, expected.y, .05);
    CHECK_NEAR(actual.z, expected.z, .05);
}

PadSample stick(int ly = 128, uint32_t buttons = 0, int lx = 128, int rx = 128) {
    PadSample pad;
    pad.ly = ly;
    pad.buttons = buttons;
    pad.lx = lx;
    pad.rx = rx;
    return pad;
}

struct LadderRun {
    MeWorld& session;
    World& w;
    Object* pawn;
    Object* pc;
    int hz;
    Object** moves;
    Vec3 body;
    AudioContactRing* contacts = nullptr;

    Object* actor(const char* name) {
        auto* a = w.linker().find(std::string("Tutorial_p.TheWorld.PersistentLevel.") + name);
        if (!w.is_live(a)) throw std::runtime_error(name);
        return a;
    }
    int state() const { return w.get_byte(pawn, "MovementState"); }
    Vec3 pos() const { return w.get_vec(pawn, "Location"); }

    void check_contact(const char* name) {
        auto* cp = actor(name);
        const auto contacts = actor_contacts(w, pawn);
        CHECK(shapes_overlap(actor_shape(w, pawn), actor_shape(w, cp)));
        CHECK(std::find(contacts.touching.begin(), contacts.touching.end(), cp) != contacts.touching.end());
    }

    // Each run is placed relative to a real brush once. From there the
    // controller, move manager and collision world see only Vita pad samples.
    void start(Object* volume, float front, float lateral, float z, int yaw, bool floor) {
        const auto origin = w.get_vec(volume, "Start"), n = w.get_vec(volume, "WallNormal");
        auto rot = w.get_rot(volume, "Rotation");
        rot.yaw += yaw;
        w.set_vec(pawn, "Location", {origin.x + n.x*front - n.y*lateral,
                                     origin.y + n.y*front + n.x*lateral, z});
        w.set_rot(pawn, "Rotation", rot);
        w.set_rot(pawn, "DesiredRotation", rot);
        w.set_rot(pc, "Rotation", rot);
        if (floor && !place_pawn_on_floor(w, pawn)) throw std::runtime_error("missing SP00 approach floor");
    }

    // Timings use 30 Hz frames so both rates receive the same input duration.
    void play(int frames, PadSample pad = {}, int until = -1) {
        pad.dt = 1.f / hz;
        for (int i = 0; i < frames * hz / 30 && state() != until; ++i) {
            if (!session.tick_pad(pad)) throw std::runtime_error("SP00 ladder tick paused");
            if (!w.event_errors().empty()) throw std::runtime_error(w.event_errors().begin()->first);
            if (!w.vm().missing_natives().empty()) throw std::runtime_error(*w.vm().missing_natives().begin());
        }
        if (until >= 0 && state() != until)
            throw std::runtime_error("SP00 " + std::to_string(hz) + " Hz, expected move " +
                                     std::to_string(until) + ", got " + std::to_string(state()));
    }

    void mounted(Object* volume) {
        CHECK_EQ(state(), 21);
        CHECK(w.get_object(moves[21], "Ladder") == volume);
        CHECK(!w.get_object(moves[22], "Ladder"));
        CHECK(!w.get_object(pawn, "ActiveMovementVolume"));
        CHECK(w.get_bool(pawn, "bCollideWorld") && w.get_bool(pawn, "bBlockActors"));
        CHECK_NEAR(actor_shape(w, pawn).half_extent.x, body.x - 5, .01);
        CHECK(std::abs(int16_t(w.get_rot(pawn, "Rotation").yaw - w.get_rot(volume, "Rotation").yaw)) <= 1);
        const auto hold = pos();
        play(12);
        check_position(pos(), hold);
        check_position(w.get_vec(pawn, "Velocity"), {});
    }

    void check_climb_pose(int child, const char* first, const char* third = nullptr) {
        for (bool local : {true, false}) {
            const char* field = local ? "CustomFullBodyNode1p" : "CustomFullBodyNode3p";
            auto* tree = animtree_runtime_for_object(w, w.get_object(pawn, field));
            if (!tree) throw std::runtime_error("missing climb tree");
            CHECK(std::any_of(tree->nodes().begin(), tree->nodes().end(), [&](Object* node) {
                return apt::is_a(node, "TdAnimNodeClimb") && tree->node_weight(node) > .99f &&
                       apt::property(node, "ActiveChildIndex").as<int32_t>(PropKind::Int, -1) == child;
            }));
            auto expected = names().make(local || !third ? first : third);
            // A fast climb down draws one of its clips (UTdAnimNodeRandom, 012122a0): the one it drew must be seen.
            for (auto* node : tree->nodes()) {
                if (!apt::is_a(node, "TdAnimNodeRandom") || !(tree->node_weight(node) > .99f)) continue;
                const int drawn = apt::property(node, "ActiveChildIndex").as<int32_t>(PropKind::Int, -1);
                const auto children = apt::property(node, "Children");
                CHECK(drawn >= 0 && drawn < children.array().num);
                if (drawn < 0 || drawn >= children.array().num) return;
                const auto clip = w.get_name(children.element(drawn).field("Anim").object(), "AnimSeqName");
                CHECK(clip == expected || clip == names().make((std::string(first) + "0" + std::to_string(drawn + 1)).c_str()));
                expected = clip;
            }
            CHECK(std::any_of(tree->nodes().begin(), tree->nodes().end(), [&](auto* leaf) {
                return w.get_name(leaf, "AnimSeqName") == expected && w.get_object(leaf, "AnimSeq") &&
                       tree->node_weight(leaf) > .99f;
            }));
        }
    }

    void check_pipe_pose() {
        CHECK_EQ(w.get_byte(pawn, "LadderType"), 1);
        if (w.get_bool(pawn, "bClimbLeftHand")) check_climb_pose(3, "PipeClimbUpLeftHandStill");
        else check_climb_pose(4, "PipeClimbUpRightHandStill");
    }

    void check_rung(Object* move, Vec3 rung) const {
        // The script targets the exact rung and stops once the remaining
        // 3D distance is at most two units (TdMove, 0x011fce2c).
        check_position(w.get_vec(move, "PreciseLocation"), rung);
        CHECK(!w.get_bool(move, "bUsePreciseLocation"));
        const auto p = pos();
        const float dx = p.x - rung.x, dy = p.y - rung.y, dz = p.z - rung.z;
        CHECK(dx*dx + dy*dy + dz*dz <= 4.f);
        check_position(w.get_vec(pawn, "Velocity"), {});
    }

    void released() {
        CHECK(!w.get_object(moves[21], "Ladder") && !w.get_object(moves[22], "Ladder"));
        CHECK(!w.get_bool(pawn, "bClimbDownFast"));
        CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_byte(pc, "bIgnoreLookInput"));
        CHECK(!w.get_bool(pawn, "bIsUsingRootMotion") && !w.get_bool(pawn, "bIsUsingRootRotation"));
        CHECK(w.get_bool(pawn, "bCollideWorld") && w.get_bool(pawn, "bBlockActors"));
        check_position(actor_shape(w, pawn).half_extent, body);
        CHECK_EQ(state(), 1);
        CHECK(pawn_movement_info(pawn).on_floor);
    }
};

template<class F>
void at_both_rates(F scenario, bool with_audio = false) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("both ME_SP00_DATA and ME_SP00_ALC are required");
    for (int hz : {30, 60}) {
        AudioContactRing contacts;
        MeRuntime runtime;
        if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
            throw std::runtime_error("SP00 ladder boot failed");
        MeWorld session(runtime);
        std::string why;
        const auto saved = audio_options();
        auto* bank = with_audio ? std::getenv("ME_SP00_AUDIO") : nullptr;
        if (bank) {
            AudioRuntimeOptions options;
            options.asset_dir = bank;
            options.contacts = &contacts;
            options.trace = options.level_trace = options.threaded = true;
            audio_set_options(options);
        }
        const bool prepared = session.prepare(alc, why);
        audio_set_options(saved);
        if (!prepared) throw std::runtime_error(why);
        if (bank && (!audio_instance(*runtime.vm) || !audio_instance(*runtime.vm)->ready())) throw std::runtime_error("SP00 bank missing");
        const auto game = session.start();
        me_keep_tutorial_input(session.world);
        auto& w = session.world;
        if (!game.error.empty() || !game.pawn || !game.player_input || !game.player_controller)
            throw std::runtime_error("SP00 ladder start failed " + game.error);
        const auto moves = array(w, game.pawn, "Moves", sizeof(Object*));
        if (moves.num <= 31) throw std::runtime_error("missing SP00 traversal moves");
        LadderRun t{session, w, game.pawn, game.player_controller, hz, static_cast<Object**>(moves.data),
                    actor_shape(w, game.pawn).half_extent, bank ? &contacts : nullptr};
        t.play(30);
        scenario(t);
        if (bank) CHECK_EQ(audio_instance(*runtime.vm)->mixer().stats().voice_steals, 0);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
}

Vec3 last_grip(World& w, Object* ladder) {
    const auto a = array(w, ladder, "PawnLadderLocations", sizeof(Vec3));
    const bool pipe = w.get_byte(ladder, "LadderType") == 1;
    const int last = a.num - (pipe ? 4 : 1);
    CHECK_EQ(query<int>(w, ladder, "GetLastStep"), last);
    const Vec3 raw = static_cast<Vec3*>(a.data)[last];
    const Vec3 n = w.get_vec(ladder, "WallNormal"), d = w.get_vec(ladder, "MoveDirection");
    const float xy = w.get_float(ladder, pipe ? "XYOffsetPipe" : "XYOffsetLadder");
    const float z = w.get_float(ladder, pipe ? "ZOffsetPipe" : "ZOffsetLadder");
    const auto grip = query<Vec3>(w, ladder, "GetLadderLocation", last);
    check_position(grip, {raw.x + d.x*z - n.x*xy, raw.y + d.y*z - n.y*xy, raw.z + d.z*z - n.z*xy});
    CHECK_EQ(query<int>(w, ladder, "GetClosestStep", grip.z), last);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStepUp", grip.z), std::min(last + 1, a.num - 1));
    CHECK_EQ(query<int>(w, ladder, "GetClosestStepDown", grip.z), last - 1);
    const auto prev = query<Vec3>(w, ladder, "GetLadderLocation", last - 1);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStep", (grip.z + prev.z)*.5f), last - 1);
    const auto top = query<Vec3>(w, ladder, "GetLadderLocation", a.num + 1);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStep", top.z), a.num - 1);
    CHECK_EQ(query<int>(w, ladder, "GetClosestStepDown", top.z + 1), last);
    return grip;
}

void transfer_to_pipe(LadderRun& t, Object* target, bool look) {
    auto& w = t.w;
    if (look) {
        t.play(12, stick(128, 0, 128, 0));
        t.play(8);
        const auto yaw = w.get_rot(t.pc, "Rotation").yaw - w.get_rot(t.pawn, "Rotation").yaw;
        CHECK(int16_t(yaw) < -8192);
    }
    t.play(3, stick(128, MeL1, look ? 128 : 0));
    CHECK_EQ(t.state(), 31);
    CHECK_EQ(w.get_byte(t.moves[31], "TransferHint"), look ? 0 : 1);
    CHECK(w.get_object(t.moves[31], "TransferLadder") == target);
    CHECK(w.get_bool(t.moves[31], "bFitForGrab"));
    t.play(32, {}, 22);
    CHECK_EQ(w.get_byte(t.pawn, "OldMovementState"), 31);
    CHECK(w.get_object(t.moves[22], "Ladder") == target);
    t.play(24, {}, 21);
    t.play(30);
    t.mounted(target);
    t.check_rung(t.moves[22], last_grip(w, target));
    t.check_contact("TdTutorialCheckpoint_127");
}

void exit_to_roof(LadderRun& t) {
    t.play(3, stick(128, MeL1, 0));
    CHECK_EQ(t.state(), 31);
    CHECK_EQ(t.w.get_byte(t.moves[31], "TransferMove"), 14);
    CHECK(!t.w.get_object(t.moves[31], "TransferLadder"));
    t.play(40, {}, 3);
    t.play(20);
    t.play(30, stick(0), 10);
    t.play(80, {}, 1);
    // The following tutorial instruction can acquire its own input lock
    // half a second after landing. Check the climb release before it starts.
    t.play(10);
    t.released();
    t.play(3);
    t.check_contact("TdTutorialCheckpoint_17");
}
}  // namespace

namespace {
void check_sp00_sound(LadderRun& run, const char* wave) {
    if (!std::getenv("ME_SP00_AUDIO")) return;
    auto* audio = audio_instance(run.w.vm());
    bool started = false, audible = false;
    for (const auto& line : audio->trace_lines()) {
        if (line.find(wave) == std::string::npos) continue;
        if (line.find(" start cue=") != std::string::npos) started = true;
        const auto peak = line.find("peak_l=");
        if (peak != std::string::npos && std::strtod(line.c_str() + peak + 7, nullptr) > 0) audible = true;
    }
    std::printf("SP00 %d %s start=%d audible=%d\n", run.hz, wave, started, audible);
    CHECK(started);
    CHECK(audible);
}
} // namespace

TEST(me_ladder_sp00_pipe_chain) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        auto* next = t.actor("TdLadderVolume_4");
        CHECK(!w.get_bool(pipe, "bCanExitAtTop") && !w.get_bool(next, "bCanExitAtTop"));
        const auto last = last_grip(w, pipe);
        t.start(pipe, 260, t.hz == 30 ? -22 : 30, w.get_vec(pipe, "Start").z + 2*t.body.z, 0, true);
        t.play(4);
        t.play(40, stick(0), 22);
        CHECK(w.get_object(t.moves[22], "Ladder") == pipe && w.get_object(t.moves[21], "Ladder") == pipe);
        CHECK(!w.get_bool(t.pawn, "bCollideWorld"));
        t.play(20, {}, 21);
        t.play(20);
        t.mounted(pipe);
        CHECK(!w.get_bool(t.pawn, "bClimbLeftHand"));
        t.check_pipe_pose();
        const float initial = t.pos().z;
        // The short pipe is out of reach from the bottom of the long one.
        t.play(3, stick(128, MeL1, 0));
        t.play(15);
        CHECK_EQ(t.state(), 21);
        CHECK(!w.get_object(t.moves[31], "TransferLadder"));
        t.play(6, stick(0));
        CHECK(t.pos().z > initial && t.pos().z < last.z);
        t.play(140, stick(0));
        check_sp00_sound(t, "Metal_Pipe_Thick");
        if (t.contacts) {
            AudioContact row{};
            std::set<uint8_t> keys;
            while (t.contacts->pop(row)) {
                if (row.sequence == names().make("PipeClimbUpLeftHand").index && row.bone)
                    keys.insert(row.key);
            }
            CHECK(keys.size() >= 4);
        }
        t.mounted(pipe);
        CHECK(w.get_bool(t.pawn, "bClimbLeftHand"));
        t.check_pipe_pose();
        t.check_rung(t.moves[21], last);
        t.check_contact("TdTutorialCheckpoint_89");
        transfer_to_pipe(t, next, false);
        exit_to_roof(t);
        std::printf("SP00 pipes %d Hz, climb %.1f, 5 -> 4 -> roof, walking\n", t.hz, last.z - initial);
    }, true);
}

TEST(me_ladder_sp00_timed_pipe_chain) {
    // Replay uninterrupted pad inputs. Neither transfer waits for a move
    // change, a checkpoint or a particular position before pressing L1.
    for (int lead : {0, 3}) {
        at_both_rates([lead](LadderRun& t) {
            auto* pipe = t.actor("TdLadderVolume_5");
            t.start(pipe, lead ? 245 : 260, lead ? 40 : 0, t.w.get_vec(pipe, "Start").z + 2*t.body.z,
                    lead ? -900 : 0, true);
            const auto left_jump = [&] {
                t.play(lead, stick(128, 0, 0));
                t.play(3, stick(128, MeL1, 0));
                CHECK_EQ(t.state(), 31);
            };
            t.play(4);
            t.play(172 + lead, stick(0));
            t.play(12);
            CHECK_EQ(t.state(), 21);
            t.check_contact("TdTutorialCheckpoint_89");
            left_jump();
            t.play(48 + lead);
            CHECK_EQ(t.state(), 21);
            t.check_contact("TdTutorialCheckpoint_127");
            left_jump();
            t.play(50 + lead);
            CHECK_EQ(t.state(), 3);
            t.play(20, stick(0));
            t.play(65);
            t.released();
            t.check_contact("TdTutorialCheckpoint_17");
        });
    }
}

TEST(me_ladder_sp00_air_catch_look_transfer_and_release) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        const auto last = last_grip(w, pipe);
        const float distance = actor_shape(w, pipe).half_extent.y + t.body.x + 8;
        // Start level with the last grip and outside the brush. The fall
        // must leave room to climb even with strong lateral air control.
        t.start(pipe, distance, t.hz == 30 ? 11 : -15, last.z, t.hz == 30 ? 600 : -400, false);
        t.play(10, stick(0), 2);
        t.play(30, stick(0), 22);
        CHECK_EQ(w.get_byte(t.pawn, "OldMovementState"), 2);
        CHECK(w.get_bool(t.moves[22], "bPlayingImpact"));
        CHECK(w.get_name(t.moves[22], "CurrentCustomAnimName") == names().make("PipeClimbHangStart"));
        t.play(22, {}, 21);
        t.play(40);
        t.mounted(pipe);
        CHECK(t.pos().z < last.z);
        t.play(50, stick(0));
        t.play(14);
        t.check_rung(t.moves[21], last);
        transfer_to_pipe(t, t.actor("TdLadderVolume_4"), true);
        const float z = t.pos().z;
        t.play(2, stick(128, MeL2));
        CHECK_EQ(t.state(), 2);
        t.play(55);
        CHECK(t.pos().z < z - t.body.z);
        t.released();
    });
}

TEST(me_ladder_sp00_direct_pipe_to_ledge) {
    at_both_rates([](LadderRun& t) {
        auto* pipe = t.actor("TdLadderVolume_4");
        const auto last = last_grip(t.w, pipe);
        const float distance = actor_shape(t.w, pipe).half_extent.y + t.body.x + 4;
        t.start(pipe, distance, t.hz == 30 ? 18 : -20, last.z + 140, 0, false);
        t.play(36, stick(0), 21);
        t.play(40);
        t.mounted(pipe);
        check_position(t.pos(), last);
        // No previous GrabTransfer to supply a stale MoveLedgeLocation.
        exit_to_roof(t);
    });
}

TEST(me_ladder_sp00_turn_and_jump_off) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        const auto top = last_grip(w, pipe);
        const float distance = actor_shape(w, pipe).half_extent.y + t.body.x + 8;
        t.start(pipe, distance, t.hz == 30 ? -8 : 19, top.z, -200, false);
        t.play(45, stick(0), 21);
        t.play(36);
        t.mounted(pipe);
        const auto hold = t.pos();
        CHECK(hold.z < top.z);
        t.play(2, stick(128, MeR1));
        t.play(14);
        const auto yaw = w.get_rot(t.pc, "Rotation").yaw - w.get_rot(t.pawn, "Rotation").yaw;
        CHECK(std::abs(int16_t(yaw)) > 16384);
        t.check_climb_pose(6, "LadderClimbLookLeft", "HangTurnLeftIdle");
        // GetAimMode prevents a new step when looking back over a shoulder.
        t.play(8, stick(0));
        check_position(t.pos(), hold);
        t.play(2, stick(128, MeL1));
        CHECK_EQ(t.state(), 13);
        t.play(10);
        const auto n = w.get_vec(pipe, "WallNormal"), p = t.pos();
        CHECK((p.x - hold.x)*n.x + (p.y - hold.y)*n.y > t.body.x && p.z > hold.z);
        CHECK(!w.get_object(t.moves[21], "Ladder"));
        check_position(actor_shape(w, t.pawn).half_extent, t.body);
        CHECK(w.get_bool(t.pawn, "bCollideWorld") && w.get_byte(t.pawn, "Physics") == PHYS_Falling);
    });
}

TEST(me_ladder_sp00_hard_catch_and_slide_to_ground) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        const float distance = actor_shape(w, pipe).half_extent.y + t.body.x + 8;
        t.start(pipe, distance, -18, last_grip(w, pipe).z + 192, -800, false);
        // Build downward speed before steering into the pipe. A longer
        // horizontal approach alone depends on the pawn's air control.
        t.play(10);
        CHECK_EQ(t.state(), 2);
        // The centre must enter before touching the deck. IntoClimb
        // already aligns velocity in the tick that begins the mount.
        float incoming = 0.f;
        for (int i = 0; i < 44 && t.state() != 22; ++i) {
            incoming = w.get_vec(t.pawn, "Velocity").z;
            t.play(1, stick(0));
        }
        CHECK_EQ(t.state(), 22);
        CHECK(incoming < -800.f);
        CHECK(w.get_name(t.moves[22], "CurrentCustomAnimName") == names().make("PipeClimbHangStartHard"));
        t.play(25, {}, 21);
        t.play(40);
        t.mounted(pipe);
        const auto hold = t.pos();
        // Look over the other shoulder, then face the pipe again before sliding.
        t.play(20, stick(128, 0, 128, 255));
        t.play(10);
        t.check_climb_pose(7, "LadderClimbLookRight", "HangTurnRightIdle");
        t.play(20, stick(128, 0, 128, 0));
        t.play(10);
        t.check_pipe_pose();
        t.play(8, stick(255));
        CHECK(w.get_bool(t.pawn, "bClimbDownFast"));
        t.check_climb_pose(5, "PipeClimbDownFast");
        t.play(64, stick(255), 1);
        t.play(15);
        t.released();
        CHECK(t.pos().z < hold.z - t.body.z);
    });
}

TEST(me_ladder_sp00_ladder_top_and_descent) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* ladder = t.actor("TdLadderVolume_0");
        const auto top = last_grip(w, ladder);
        CHECK(w.get_bool(ladder, "bCanExitAtTop"));
        t.start(ladder, -190, t.hz == 30 ? -16 : 15, w.get_vec(ladder, "End").z + 140, 32768, true);
        t.play(5);
        const float deck = t.pos().z;  // After normal floor correction on the sloping approach.
        t.play(38, stick(0), 22);
        t.play(12);
        CHECK(w.get_name(t.moves[22], "CurrentCustomAnimName") == names().make("LadderEnterTop"));
        CHECK(w.get_bool(t.pawn, "bIsUsingRootMotion") && w.get_bool(t.pawn, "bIsUsingRootRotation"));
        t.play(65, {}, 21);
        t.play(16);
        t.mounted(ladder);
        t.check_climb_pose(0, "LadderClimbUpLeftHandStill");
        const float initial = t.pos().z;
        CHECK(initial < top.z);
        CHECK_EQ(ladder->export_index + 1, 13493);
        auto* audio = audio_instance(w.vm());
        if (audio) audio->clear_trace();
        // Partial deflection plays the ascent clip backwards, one rung at a time.
        t.play(6, stick(239));
        CHECK(!w.get_bool(t.pawn, "bClimbDownFast"));
        auto* node = w.get_object(t.moves[21], "CurrentCustomAnimNode");
        CHECK(node && w.get_bool(node, "bPlaying") && w.get_float(node, "Rate") < 0);
        const float anim_time = w.get_float(node, "CurrentTime");
        t.play(1, stick(239));
        CHECK(w.get_float(node, "CurrentTime") < anim_time);
        t.play(20);
        t.check_climb_pose(1, "LadderClimbUpRightHandStill");
        const float slow = t.pos().z;
        const int from = query<int>(w, ladder, "GetClosestStep", initial);
        const int to = query<int>(w, ladder, "GetClosestStep", slow);
        CHECK_EQ(from - to, 1);
        t.check_rung(t.moves[21], query<Vec3>(w, ladder, "GetLadderLocation", to));
        check_sp00_sound(t, "Metal_Ladder_RAW.LadderFootstep");
        check_sp00_sound(t, "Metal_Ladder_RAW.LadderHandstep");
        if (audio) audio->clear_trace();
        t.play(14, stick(255));
        CHECK(w.get_bool(t.pawn, "bClimbDownFast") && w.get_byte(t.pc, "bIgnoreLookInput"));
        t.check_climb_pose(2, "LadderClimbDownFast");
        CHECK(w.get_vec(t.pawn, "Velocity").z < -100);
        t.play(30);
        CHECK(!w.get_bool(t.pawn, "bClimbDownFast") && !w.get_byte(t.pc, "bIgnoreLookInput"));
        t.mounted(ladder);
        check_sp00_sound(t, "Ladder_Slide_");
        if (audio) audio->clear_trace();
        const float fast = t.pos().z;
        CHECK(fast < slow - w.get_float(ladder, "StepHeight"));
        const int grip = query<int>(w, ladder, "GetClosestStep", fast);
        t.check_rung(t.moves[21], query<Vec3>(w, ladder, "GetLadderLocation", grip));
        for (int i = 0; i < 120 && !w.get_bool(t.pawn, "bIsUsingRootMotion"); ++i) t.play(1, stick(0));
        CHECK(w.get_bool(t.pawn, "bIsUsingRootMotion") && !w.get_bool(t.pawn, "bCollideWorld"));
        t.play(60, stick(0), 1);
        t.play(20);
        t.released();
        // StaticMeshActor_882 at (-4144.08,-1369.11,4080). The initial
        // stationary placement reuses its base (012BFAC7). On return the
        // moving cylinder (TdGame #6555) takes the fresh 00DBB07D contact
        // and the 012BFD2E correction.
        check_sp00_sound(t, "Metal_Ladder_RAW.LadderFootstep");
        check_sp00_sound(t, "Metal_Ladder_RAW.LadderHandstep");
        CHECK_NEAR(deck, 4080.f + 90.f, .1f);
        CHECK_NEAR(t.pos().z, deck + 1.f + 2.15f, .1f);
        std::printf("SP00 ladder %d Hz, top entry %.1f, slow %.1f, fast %.1f, deck %.1f\n",
                    t.hz, initial, slow, fast, t.pos().z);
    }, true);
}

TEST(me_ladder_sp00_neutral_contact_release_and_reentry) {
    at_both_rates([](LadderRun& t) {
        auto& w = t.w;
        auto* pipe = t.actor("TdLadderVolume_5");
        // The brush extends 64 units from the pipe. A cylinder grazing
        // the brush with its centre outside does not enter the volume.
        const float z = w.get_vec(pipe, "Start").z + 150;
        t.start(pipe, 88, 13, z, 0, true);
        t.play(2);
        CHECK_EQ(t.state(), 1);
        CHECK(!w.get_object(t.pawn, "ActiveMovementVolume"));
        CHECK(w.get_object(t.pawn, "PhysicsVolume") != pipe);
        t.start(pipe, 55, 13, z, 0, true);
        t.play(18);
        CHECK_EQ(t.state(), 1);
        CHECK(w.get_object(t.pawn, "PhysicsVolume") == pipe);
        CHECK(w.get_object(t.pawn, "ActiveMovementVolume") == pipe);
        CHECK(!w.get_object(t.moves[22], "Ladder") && !w.get_object(t.moves[21], "Ladder"));
        t.play(5, stick(255));
        t.play(16);
        CHECK_EQ(t.state(), 1);
        CHECK(!w.get_object(t.pawn, "ActiveMovementVolume"));
        t.play(40, stick(0), 21);
        t.play(24);
        t.play(2, stick(128, MeL2));
        t.play(14);
        t.play(36, stick(0));
        // A release inside the brush must not reattach the pawn on every tick.
        t.released();
        t.play(26, stick(255));
        t.play(55, stick(0), 21);
        t.play(24);
        t.mounted(pipe);
    });
}

TEST(me_ladder_sp00_reject_wrong_facing) {
    at_both_rates([](LadderRun& t) {
        auto* pipe = t.actor("TdLadderVolume_5");
        t.start(pipe, 55, 12, t.w.get_vec(pipe, "Start").z + 350, 32768, false);
        t.play(12);  // Sample the rejection while still above the floor.
        CHECK_EQ(t.state(), 2);
        CHECK(t.w.get_object(t.pawn, "PhysicsVolume") == pipe);
        CHECK(t.w.get_object(t.pawn, "ActiveMovementVolume") == pipe);
        t.play(10, stick(0));
        t.play(24);
        t.released();
    });
}

TEST(me_ladder_sp00_reject_missed_brush) {
    at_both_rates([](LadderRun& t) {
        auto* pipe = t.actor("TdLadderVolume_5");
        const float side = actor_shape(t.w, pipe).half_extent.x + t.body.x + 16;
        t.start(pipe, 172, side, t.w.get_vec(pipe, "Start").z + 190, 0, true);
        t.play(46, stick(0));
        t.play(16);
        t.released();
        CHECK(!t.w.get_object(t.pawn, "ActiveMovementVolume"));
    });
}

// Warm output buffers, then count allocations on the worker during the
// complete voice start, including insertion, IMA decode and ring publication.
TEST(me_ladder_contact_worker_allocation_free) {
    AudioContactRing ring;
    AudioMixer mixer;
    mixer.set_contacts(&ring);
    std::vector<int16_t> pcm(4096, 4096);
    std::vector<uint8_t> bytes;
    CHECK(ima_encode(pcm.data(), pcm.size(), 1, &bytes));
    AudioAsset wave{"Test", "Voice", "ima", {}, "sfx", 48000, 1, 4096, uint32_t(bytes.size())};
    mixer.add_asset(wave, std::move(bytes));
    int calls = 0;
    CHECK(mixer.configure_output(true, [&](const int16_t*, size_t) {
        ++calls;
#ifdef ME_COUNT_CONTACT_ALLOCATIONS
        count_contacts = calls < 4;
#endif
    }));
    AudioPlan plan;
    plan.pc_audio = true;
    auto& leaf = plan.leaves.emplace_back();
    leaf.asset_key = wave.key();
    mixer.tick(1.f / 30);
    const auto id = mixer.play(plan, "LongContactNameBeyondSmallStringStorage", "SFX", nullptr);
    for (int i = 0; i < 3; ++i) mixer.tick(1.f / 30);
    mixer.flush_output();
    CHECK(!mixer.playing(id));
    CHECK_EQ(calls, 4);
    AudioContact row{};
    CHECK(ring.pop(row));
    CHECK_EQ(row.instance, id);
    CHECK(row.rms[0] && row.rms[0] == row.rms[1]);
    CHECK(!ring.pop(row));
#ifdef ME_COUNT_CONTACT_ALLOCATIONS
    CHECK_EQ(contact_allocations.load(), 0u);
#endif
}

namespace {
double field_value(const std::string& line, const char* field) {
    const auto pos = line.find(field);
    if (pos == std::string::npos) throw std::runtime_error(field);
    return std::strtod(line.c_str() + pos + std::strlen(field), nullptr);
}

// Exercise the real 1P rig independently of the contact frame. The PC
// source is the corresponding physics query's world matrix, sampled once.
void check_notify_transform(Vm& vm, World& w, Object* pawn, AudioRuntime& audio, AudioContactRing& contacts) {
    auto* mesh = w.get_object(pawn, "Mesh1p");
    auto* tree = animtree_runtime(w, mesh);
    AnimTreeRuntime::BoneMatrices matrices;
    int index = -1;
    Mat4 foot;
    if (!tree || !tree->find_bone_index(names().make("RightFoot"), &index) ||
        !tree->bone_matrices(matrices) || !matrices.get(index, foot))
        throw std::runtime_error("missing Mesh1p RightFoot");
    CHECK_NEAR(tree->mesh()->mesh_origin.y, 94.f, .001f);
    auto* notify = vm.new_object(w.linker().find_class("Engine.AnimNotify_Sound"), nullptr,
                                 names().make("TestPointSound"));
    auto* cue = audio.find_cue("TdGame.A_Material_Footstep.Metal_Ladder._02_Female_FootStepWalk");
    if (!notify || !cue) throw std::runtime_error("missing test sound");
    w.set_object(notify, "SoundCue", cue);
    auto play = [&](Name bone, bool follow, const Vec3& point) {
        w.set_name(notify, "BoneName", bone);
        w.set_bool(notify, "bFollowActor", follow);
        audio.set_listener(point, 0, 0);
        CHECK(audio_anim_notify(w, pawn, mesh, notify, nullptr, 123));
        audio.tick(1.f / 30);
        audio.flush_output();
        AudioContact row{};
        bool found = false;
        while (contacts.pop(row)) {
            if (row.key != 123) continue;
            CHECK_EQ(row.bone, bone.index);
            CHECK_EQ(row.distance16, 0);
            found = true;
        }
        CHECK(found);
    };
    const auto& m = matrices.local_to_world.m;
    play({}, false, {m[12], m[13], m[14]});
    play({}, true, w.get_vec(pawn, "Location"));
    play(names().make("RightFoot"), true, {foot.m[12], foot.m[13], foot.m[14]});
    play(names().make("MissingContactBone"), true, {});
}

void check_groups(MeRuntime& runtime) {
    auto* config = runtime.linker.find_class("Engine.AudioDevice")->cdo;
    AudioGroups groups;
    groups.load(config);
    const auto index = [&](const char* name) {
        const auto i = groups.index(names().make(name));
        CHECK(i != 0);
        return i;
    };
    CHECK_NEAR(groups.volume[index("DialogueRadio")], .9f, .00001);
    CHECK_NEAR(groups.volume[index("DialogueAI")], 1.4f, .00001);
    CHECK_NEAR(groups.volume[index("InGameSFX")], 1.f, .00001);
    CHECK_NEAR(groups.volume[index("StereoAmbient")], .9f, .00001);
    CHECK_NEAR(groups.volume[index("OutdoorAmbientProps")], 1.3f, .00001);
    CHECK_EQ(groups.max_distance[index("IndoorAmbientProps")], 2000.f);
    CHECK_EQ(groups.max_distance[index("OutdoorAmbientProps")], 3000.f);
    // Exercise the real mode rows without changing the device or its CDO.
    auto* device = runtime.vm->new_object(config->cls, nullptr, names().make("TestMode"));
    auto gains = groups.volume;
    auto set = [&](const char* name, auto value) {
        const auto p = apt::property(device, name);
        if (!p.data || p.property->size() != sizeof value) throw std::runtime_error(name);
        std::memcpy(device->props + p.property->offset, &value, sizeof value);
    };
    set("CurrentMode", uint8_t(2));
    set("SoundModeStartTime", 1.);
    set("SoundModeEndTime", 3.);
    groups.update(device, 2., gains);
    CHECK_NEAR(gains[index("InGameSFX")], .85f, .00001);
    CHECK_NEAR(gains[index("DialogueAI")], 1.05f, .00001);
    set("CurrentMode", uint8_t(0));
    set("SoundModeStartTime", 2.);
    groups.update(device, 2.5, gains);
    CHECK_NEAR(gains[index("InGameSFX")], .925f, .00001);
    groups.update(device, 3., gains);
    CHECK(gains == groups.volume);
    CHECK(groups.set_volume(names().make("VO"), .5f));
    groups.update(device, 4., gains);
    CHECK_NEAR(gains[index("DialogueRadio")], .45f, .00001);
    CHECK_NEAR(gains[index("DialogueAI")], .7f, .00001);
    // A checkpoint that is resumed starts the clock at zero. A fade that runs goes on, for the time it had left.
    CHECK(groups.set_volume(names().make("VO"), 1.f));
    set("CurrentMode", uint8_t(2));
    set("SoundModeStartTime", 10.);
    set("SoundModeEndTime", 12.);
    groups.update(device, 10., gains);
    CHECK_NEAR(gains[index("InGameSFX")], 1.f, .00001);
    groups.update(device, 0., gains);
    groups.update(device, 1., gains);
    CHECK_NEAR(gains[index("InGameSFX")], .85f, .00001);
    groups.update(device, 2., gains);
    CHECK_NEAR(gains[index("InGameSFX")], .7f, .00001);
}
} // namespace

TEST(me_ladder_flight_12037_contact_mix) {
    const auto* data = std::getenv("ME_SP01_DATA");
    const auto* stage = std::getenv("ME_LADDER_FLIGHT");
    if (!stage) {
        std::puts("    SKIP: ME_LADDER_FLIGHT unset (sp01b with E0 and audio/FRA)");
        return;
    }
    if (!data) throw std::runtime_error("ME_SP01_DATA required");
    const auto zone = std::string(stage) + "/E0";
    const auto levels = sp01::read_levels(zone + "/zone.levels");
    // Match the fresh-process control stream for the pair of replays.
    // Earlier SP00 cases consume CRT draws and change which ambience starts.
    core_natives_seed(4);
    for (int hz : {30, 60}) {
        AudioContactRing contacts;
        AudioRing<4096> output;
        MeRuntime runtime;
        sp01::boot(runtime, data, zone + "/plain", levels, "FRA");
        sp01::Session story(runtime);
        AudioRuntimeOptions options;
        options.asset_dir = std::string(stage) + "/audio/FRA";
        options.threaded = options.level_trace = options.trace = true;
        options.contacts = &contacts;
        const auto saved = audio_options();
        audio_set_options(options);
        sp01::Levels zones(campaign::chapter_for_id("sp01b")->zones.size(), zone);
        story.prepare(levels, zone, zones);
        audio_set_options(saved);
        auto* audio = audio_instance(*runtime.vm);
        if (!audio || !audio->ready()) throw std::runtime_error("Flight bank missing");
        CHECK_EQ(audio->stats().bank_opens, 1);
        const auto game = story.start();
        auto& world = story.scene.world;
        auto* ladder = runtime.linker.find("Escape_Intro.TheWorld.PersistentLevel.TdLadderVolume_0");
        if (!ladder || !game.pawn || !game.error.empty()) throw std::runtime_error("Flight start " + game.error);
        CHECK_EQ(ladder->export_index + 1, 12037);
        // The first tick of the opening also hangs her on the scene, and a session without scenes lets her fall from there.
        me_keep_input_in_opening(world, "Escape_Intro_Spt.TheWorld.PersistentLevel.Main_Sequence",
                                 {"SeqAct_TdDisablePlayerInput_1", "SeqAct_AttachToActor_3"});
        if (hz == 60) {
            for (const char* cue : {"TdGame.A_Material_Footstep.Metal_Ladder._02_Female_FootStepWalk",
                                    "TdGame.A_Material_Handstep.Metal_Ladder._21_Female_HandStepSoft"})
                CHECK(audio->preload_cue(audio->find_cue(cue)));
        }
        audio->set_output_sink([&](const int16_t* block, size_t frames) { output.push(block, frames); });
        auto pad = stick();
        pad.dt = 1.f / hz;
        int feet = 0, hands = 0, starts = 0, wind = 0;
        const int times30[] = {81,86,92,97,103,108,114,119,125,130,136,141};
        const int times60[] = {161,170,181,190,202,211,223,232,244,253,266,275};
        double ladder_power = 0, other = 0, dialogue = 0, cistern = 0;
        double ladder_own = 0, cistern_own = 0, speech_own = 0;  // without what the game sets
        std::set<std::string> gains;  // of the voices of the cistern, the ladder and the speech
        const int first = hz == 30 ? 81 : 161, last = hz == 30 ? 143 : 285;
        for (int frame = 0; frame <= last; ++frame) {
            if (frame == hz * 5 / 2) {
                LadderRun run{story.scene, world, game.pawn, game.player_controller, hz, nullptr, {}};
                run.start(ladder, 55, 0, 11330, 0, false);
                // This puts her there in one tick. The spring that leans her view in a
                // turn would still roll her ears at the first contact.
                auto* tree = animtree_runtime_for_object(world, world.get_object(game.pawn, "CustomFullBodyNode1p"));
                auto* spring = tree ? tree->find_skel_control(names().make("CameraRoll")) : nullptr;
                if (!spring) throw std::runtime_error("no spring of the view");
                const int32_t yaw = int16_t(world.get_rot(game.player_controller, "Rotation").yaw);
                std::memcpy(spring->props + world.prop_of(spring, "LazyRotation")->offset, &yaw, sizeof yaw);
                pad.ly = 0;
            }
            audio->clear_trace();
            CHECK(story.tick(pad));
            int16_t pcm[3200];
            CHECK_EQ(output.pop(pcm, 48000 / hz), size_t(48000 / hz));
            AudioContact row{};
            while (contacts.pop(row)) {
                if (!row.sequence) continue;
                const auto seq = names().str({row.sequence, 0});
                if (seq != "LadderClimbUpLeftHand" && seq != "LadderClimbUpRightHand") continue;
                const auto bone = names().str({row.bone, 0});
                const bool foot = bone == "RightFoot" || bone == "LeftFoot";
                if (!foot && bone != "LeftHand" && bone != "RightHand") continue;
                std::printf("Flight %d f%d %s %s key=%u id=%u d=%.3f att=%.5f pan=%.5f rms=%u/%u\n",
                    hz, frame, seq.c_str(), bone.c_str(), row.key, row.instance, row.distance16 / 16.,
                    row.attenuation / 32768., row.pan / 32767., row.rms[0], row.rms[1]);
                CHECK_EQ(row.steals + row.underruns, 0);
                CHECK(row.gain && row.instance && row.rms[0] && row.rms[1]);
                if (feet + hands < 12) CHECK_EQ(frame, (hz == 30 ? times30 : times60)[feet + hands]);
                CHECK_EQ(row.key, foot ? 1 : 3);
                const bool left = seq == "LadderClimbUpLeftHand";
                CHECK(bone == (foot ? (left ? "RightFoot" : "LeftFoot") : (left ? "LeftHand" : "RightHand")));
                if (foot) {
                    CHECK_EQ(feet, hands);
                    if (!feet) {
                        CHECK_NEAR(row.distance16 / 16., hz == 30 ? 150.469 : 148.213, .04);
                        CHECK_NEAR(row.attenuation / 32768., hz == 30 ? .651296 : .661209, .00003);
                        CHECK_NEAR(row.pan / 32767., hz == 30 ? .028148 : .028511, .00004);
                        CHECK_NEAR(double(row.rms[0]) / std::max(1, int(row.rms[1])), .956, .01);
                    }
                    CHECK(std::abs(row.pan / 32767.) < .03);
                    CHECK(left ? row.pan > 0 : row.pan < 0);
                    ++feet;
                } else {
                    CHECK_EQ(feet, hands + 1);
                    CHECK_EQ(row.attenuation, 32768);
                    CHECK(left ? row.pan < 0 : row.pan > 0);
                    // Her hands reach the rung since the hands have their controls
                    // (docs/engine/rule-hand-controls.md). At 60 Hz the blend of the climb
                    // is one tick behind that of 30 Hz: no event of the node chooses its
                    // child at once (bench case switch_tick).
                    if (!hands) {
                        CHECK_NEAR(row.distance16 / 16., hz == 30 ? 37.375 : 39.0625, .04);
                        CHECK_NEAR(row.pan / 32767., hz == 30 ? -.662587 : -.686911, .00004);
                    }
                    ++hands;
                }
            }
            for (const auto& line : audio->trace_lines()) {
                // Count all ladder starts independently of the 1P marker
                // filter to catch doubled 3P contacts on the local pawn.
                if (line.find(" start cue=") != line.npos && line.find("Metal_Ladder_RAW") != line.npos)
                    ++starts;
                if (line.rfind("level voice tick=", 0)) continue;
                const auto tick = field_value(line, "tick=");
                if (tick < first || tick > last) continue;
                const double l = field_value(line, "rms_l="), r = field_value(line, "rms_r=");
                const double power = (l*l + r*r) / 2;
                const double nodes = field_value(line, " base=") / field_value(line, " graph="), group = field_value(line, " group=");
                for (const char* part : {"A_Prop_Cistern.", "Metal_Ladder_RAW", "A_VO_"})
                    if (line.find(part) != line.npos) {
                        char text[96];
                        std::snprintf(text, sizeof text, "%s %.4f %.4f", part, nodes, group);
                        gains.insert(text);
                        (*part == 'M' ? ladder_own : part[2] == 'P' ? cistern_own : speech_own) += power / (nodes * nodes * group * group);
                    }
                // RunWind follows Faith even after repositioning. Its two
                // speed filters contribute no power at the first contact.
                if (tick == first && (line.find("HighSpeedClothing") != line.npos ||
                                      line.find("CharacterRunWind") != line.npos)) {
                    ++wind;
                    CHECK_NEAR(field_value(line, "distance="), 67.6893, .01);
                    CHECK_EQ(power, 0.);
                }
                if (line.find("Metal_Ladder_RAW") != std::string::npos) ladder_power += power;
                else other += power;
                if (line.find("A_VO_") != std::string::npos) dialogue += power;
                if (line.find("A_Prop_Cistern") != std::string::npos) cistern += power;
            }
        }
        audio->set_output_sink({});
        CHECK_EQ(feet, 6);
        CHECK_EQ(hands, 6);
        CHECK_EQ(starts, 12);
        CHECK_EQ(wind, 2);
        CHECK_EQ(contacts.dropped(), 0u);
        CHECK_EQ(output.stats().underrun_grains, 0u);
        CHECK_EQ(audio->mixer().stats().voice_steals, 0);
        CHECK(world.event_errors().empty());
        auto db = [&](double power) { return 10 * std::log10(power / (last - first + 1) / (32768. * 32768.)); };
        std::printf("Flight %d dBFS ladder %.3f other %.3f VO %.3f cistern %.3f delta %.3f\n",
                    hz, db(ladder_power), db(other), db(dialogue), db(cistern), db(ladder_power) - db(other));
        std::printf("Flight %d own ladder %.3f cistern %.3f\n", hz, db(ladder_own), db(cistern_own));
        // What the game sets is checked apart from the waves: the volume of the nodes, then of the group, the same for
        // every voice of a sound. A louder contact for all of them fails here.
        // The cistern names AmbientPropSounds (.9) twice, once in the numbers saved in its node (012292A0). The place
        // she stands in puts OutdoorAmbientProps from 1.3 to 1 (012C4169). When a line of the story starts, sound mode
        // 2 of DefaultEngine.ini lowers it to .5 and InGameSFX to .7. VOMain has .9.
        const std::set<std::string> expected{
            "A_Prop_Cistern. 0.8100 1.0000", "A_Prop_Cistern. 0.8100 0.5000", "Metal_Ladder_RAW 1.0000 1.0000",
            "Metal_Ladder_RAW 1.0000 0.7000", "A_VO_ 1.0000 0.9000"};
        for (const auto& g : gains) if (!expected.count(g)) std::printf("Flight %d gains %s\n", hz, g.c_str());
        CHECK(gains == expected);
        // The power without them, over the audit window: the levels of the build before those rules, the cistern
        // without its 1.3. The sounds draw their wave, volume and pitch from one random stream, so what the opening plays
        // before moves these numbers. The new draws of loops, choices, oscillators and radii (0x00b7fe50, 0x00b7ef20) moved them:
        // without those draws and the far-tones filter they are the old ones, -44.992 and -44.476, -29.473 and -28.551.
        CHECK_NEAR(db(ladder_own), hz == 30 ? -43.533 : -44.731, .08);
        CHECK_NEAR(db(cistern_own), hz == 30 ? -29.599 : -29.409, .08);
        CHECK_NEAR(db(dialogue), hz == 30 ? -29.017 : -29.036, .08);
        check_notify_transform(*runtime.vm, world, game.pawn, *audio, contacts);
        check_groups(runtime);
    }
}

// PC: a new tutorial locks move, look and buttons (2, 2, 1) on its first tick. The end of the camera pan
// gives look and buttons back at tick 452, 30 ticks a second. The first lesson keeps the last move lock.
// Until then the director track of the pan holds the view (0x00e42290, 0x00e424a0): she sees through its camera, not her own arms.
TEST(me_tutorial_opening_returns_the_input_when_the_pc_does) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    if (!data || !alc) throw std::runtime_error("both ME_SP00_DATA and ME_SP00_ALC are required");
    MeRuntime runtime;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = session.start();
    if (!game.error.empty() || !game.player_controller) throw std::runtime_error("SP00 start failed " + game.error);
    auto& w = session.world;
    PadSample idle{};
    idle.dt = 1.f / 30;
    auto lock = [&](const char* name) { return w.get_byte(game.player_controller, name); };
    int right = 0, first = 0, last = 0, wrong = 0, arms = 0;
    float way = 0;
    Vec3 before{};
    for (int tick = 1; tick <= 470; ++tick) {
        if (!session.tick_pad(idle)) throw std::runtime_error("SP00 opening stopped");
        const bool pan = tick < 452;
        auto* pawn = w.get_object(game.player_controller, "Pawn");
        auto* target = w.get_object(game.player_controller, "ViewTarget");
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        if (apt::is_a(target, "CameraActor")) {
            const auto at = w.get_vec(target, "Location");
            const auto turn = w.get_rot(target, "Rotation");
            wrong += at.x != view.location.x || at.y != view.location.y || at.z != view.location.z ||
                     turn.pitch != view.rotation.pitch || turn.yaw != view.rotation.yaw;
            if (first) way += std::sqrt((at.x - before.x) * (at.x - before.x) + (at.y - before.y) * (at.y - before.y) + (at.z - before.z) * (at.z - before.z));
            else first = tick;
            last = tick;
            before = at;
        } else wrong += target != pawn;
        // Her arms and her legs are seen by her alone.
        for (const char* mesh : {"Mesh1p", "Mesh1pLowerBody"}) arms += me_owner_looks(w, w.get_object(pawn, mesh)) != (target == pawn);
        if (lock("bIgnoreMoveInput") == (pan ? 2 : 1) && lock("bIgnoreLookInput") == (pan ? 2 : 0) &&
            lock("bIgnoreButtonInput") == (pan ? 1 : 0)) {
            ++right;
            continue;
        }
        std::printf("    tick %d: move %d look %d buttons %d\n", tick, lock("bIgnoreMoveInput"),
                    lock("bIgnoreLookInput"), lock("bIgnoreButtonInput"));
        break;
    }
    CHECK_EQ(right, 470);
    std::printf("    the pan holds the view from tick %d to %d, %.0f units long\n", first, last, double(way));
    CHECK(first >= 1 && first <= 3);
    CHECK(last >= 449 && last < 452);
    CHECK(way > 100);
    CHECK_EQ(wrong, 0);
    CHECK_EQ(arms, 0);
    CHECK(w.event_errors().empty());
}
