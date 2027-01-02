#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/animtree.h"
#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_sp01.h"
#include "core/me_trace.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/particle_source.h"
#include "core/props.h"
#include "core/skelmesh.h"
#include "core/vm.h"
#include "test.h"

using namespace amr;

namespace {

struct TraceCall {
    Vec3 start{}, end{}, extent{};
    SweepContact contact = SweepContact::Any;
    uint32_t mask = 0;
};

struct ScriptedResult {
    bool hit = false;
    SweepHit data{};
};

class ScriptedCollisionWorld final : public CollisionWorld {
public:
    std::vector<TraceCall> calls;
    std::vector<Vec3> moves;
    std::deque<ScriptedResult> sweeps;
    std::deque<ScriptedResult> results;
    std::vector<std::pair<Vec3, Vec3>> point_calls;
    bool point_hit_result = false;
    Object* point_actor = nullptr;
    CollisionStats empty_stats{};

    void push_miss() { results.push_back({false, {}}); }
    void push_hit(const SweepHit& hit) { results.push_back({true, hit}); }

    bool sweep_cylinder(const Vec3& from, const Vec3& to, float, float, SweepHit* hit, const Vec3*,
                        const LineTraceQuery*) override {
        moves.push_back({to.x-from.x,to.y-from.y,to.z-from.z});
        if (sweeps.empty()) return false;
        const auto result = sweeps.front();
        sweeps.pop_front();
        if (result.hit && hit) *hit = result.data;
        return result.hit;
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit,
                    const Object*, float, bool, SweepContact contact,
                    const LineTraceQuery* query) override {
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        calls.push_back({start, end, extent, contact, policy ? policy->flags : 0});
        if (results.empty()) return false;
        const ScriptedResult r = results.front();
        results.pop_front();
        if (r.hit && hit) *hit = r.data;
        return r.hit;
    }
    const CollisionStats& stats() const override { return empty_stats; }
    bool point_check(const Vec3& location, const Vec3& extent, SweepHit*, bool, const CollisionActorFilter* filter) const override {
        const_cast<ScriptedCollisionWorld*>(this)->point_calls.push_back({location, extent});
        if (point_actor) return !filter || (*filter)(point_actor);
        return point_hit_result;
    }
};

struct ScopedCollision {
    CollisionWorld* prev = collision_world();
    explicit ScopedCollision(CollisionWorld* next) { set_collision_world(next); }
    ~ScopedCollision() { set_collision_world(prev); }
};

// A scripted world answers its casts one after the other, in the order in which
// the PC asks them. A ledge search asks for the wall first by default.
struct PcLedgeOrder {
    bool old = ledge_order_slow;
    PcLedgeOrder() { ledge_order_slow = true; }
    ~PcLedgeOrder() { ledge_order_slow = old; }
};

template <typename Fill, typename Read>
void call_native(Vm& vm, Object* self, const char* fn_name, Fill&& fill, Read&& read) {
    Function* fn = vm.linker().find_function(self->cls, names().make(fn_name));
    CHECK(fn != nullptr);
    if (!fn) return;
    std::vector<uint8_t> parms(size_t(std::max(1, fn->props_size)), 0);
    fill(fn, parms.data());
    vm.call(self, fn, parms.data(), /*native_buffer=*/true);
    read(fn, parms.data());
}

Property* req_prop(Struct* s, const char* name) {
    Property* p = s ? s->find_prop(names().make(name)) : nullptr;
    CHECK(p != nullptr);
    return p;
}

template <typename T>
void put_field(Struct* s, uint8_t* buf, const char* name, const T& v) {
    if (Property* p = req_prop(s, name)) std::memcpy(buf + p->offset, &v, sizeof v);
}

template <typename T>
T get_field(Struct* s, const uint8_t* buf, const char* name) {
    T v{};
    if (Property* p = req_prop(s, name)) std::memcpy(&v, buf + p->offset, sizeof v);
    return v;
}

bool get_bool_field(Struct* s, const uint8_t* buf, const char* name) {
    Property* p = req_prop(s, name);
    return p ? bool_get(p, buf + p->offset) : false;
}

bool boot_sp00(MeRuntime& runtime, std::unique_ptr<MeWorld>& session_out, GameStartup& game_out) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return false;
    CHECK(data && alc);
    if (!data || !alc) return false;
    if (!runtime.boot(data, "INT", [](const auto&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 phase1 boot failed");
    session_out = std::make_unique<MeWorld>(runtime);
    std::string why;
    if (!session_out->prepare(alc, why)) throw std::runtime_error(why);
    game_out = session_out->start();
    CHECK(game_out.error.empty() && game_out.pawn);
    return game_out.error.empty() && game_out.pawn != nullptr;
}

}  // namespace

// FindSpot passes the actor's complexity flag, but no actor, to the
// octree. A scout blocks on an AI gate during movement only.
TEST(me_find_spot_uses_a_sourceless_volume_check) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* gate = w.linker().find_class("TdGame.TdAIPawnBlockingVolume");
    auto* scout = w.linker().find_class("TdGame.TdScout");
    CHECK(gate && gate->cdo && scout && scout->cdo);
    if (!gate || !gate->cdo || !scout || !scout->cdo) return;
    CHECK(blocking_volume_trace_filter(scout->cdo)(gate->cdo));
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    mock.point_actor = gate->cdo;
    Vec3 spot{};
    CHECK(actor_find_spot(w, scout->cdo, {}, spot));
    CHECK_EQ(mock.point_calls.size(), size_t(1));
}

// Trace of a script ends in the line check of the PC (0x00ef7090 calls 0x00c14910). Each kind of thing gives a place that is
// already stepped back from the contact: half a unit for the level BSP, one for a brush and a simple shape, four for a mesh.
TEST(me_script_trace_steps_back_from_every_kind_of_contact) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    const Vec3 start{0, 0, 100}, end{0, 0, -900};
    constexpr struct { CollisionSource source; float back; } kinds[] = {
        {CollisionSource::Bsp, .5f}, {CollisionSource::Brush, 1}, {CollisionSource::Convex, 1}, {CollisionSource::StaticMesh, 4}};
    for (const auto& kind : kinds) {
        SweepHit met{};
        met.hit = true;
        met.time = .5f;
        met.location = {0, 0, -400};
        met.normal = {0, 0, 1};
        met.actor = game.pawn;
        met.source = kind.source;
        mock.push_hit(met);
        Vec3 place{};
        call_native(*runtime.vm, game.pawn, "Trace", [&](Function* fn, uint8_t* parms) {
            put_field(fn, parms, "TraceEnd", end);
            put_field(fn, parms, "TraceStart", start);
        }, [&](Function* fn, const uint8_t* parms) { place = get_field<Vec3>(fn, parms, "HitLocation"); });
        CHECK_NEAR(place.z, -400.f + kind.back, 1e-3f);
    }
}

// Phase 1 Batch 1A: GetLastMovementTraceInfoStatic (0x011f2d80),
// TestCanUnCrouch (0x011fa8d0), UTdMove_Crouch::PrePerformPhysics (0x011fe160),
// FloorDeclineTooSteep (0x011f30a0), and CheckDoubleJump (0x011f5820).
TEST(me_parkour_phase1a_natives_and_crouch_parity) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;

    auto& w = session->world;
    Object* pawn = game.pawn;
    Object* move_walk = apt::property(pawn, "Moves").element(1).object();
    Object* move_crouch = apt::property(pawn, "Moves").element(15).object();
    Object* move_slide = apt::property(pawn, "Moves").element(16).object();
    Object* move_climb = apt::property(pawn, "Moves").element(6).object();
    CHECK(move_walk && move_crouch && move_slide && move_climb);
    if (!move_walk || !move_crouch || !move_slide || !move_climb) return;

    // Create dummy actor + component with distinct actor vs component exclusion flags.
    Class* actor_cls = w.linker().find_class("Engine.Actor");
    Class* comp_cls = w.linker().find_class("Engine.PrimitiveComponent");
    CHECK(actor_cls && comp_cls);
    if (!actor_cls || !comp_cls) return;
    Object* hit_actor = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1HitActor"));
    Object* hit_comp = runtime.vm->new_object(comp_cls, hit_actor, names().make("Phase1HitComp"));
    w.set_bool(hit_actor, "bExludeHandMoves", true);
    w.set_bool(hit_actor, "bExludeFootMoves", false);
    w.set_bool(hit_comp, "bDenyHandMoves", false);
    w.set_bool(hit_comp, "bDenyFootMoves", true);  // Must NOT be read by GetLastMovementTraceInfoStatic.
    w.set_object(hit_comp, "Owner", hit_actor);

    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);

    auto read_last_info = [&](Object*& out_actor, int32_t& out_hands, int32_t& out_feet) {
        out_actor = reinterpret_cast<Object*>(uintptr_t(0xdeadbeefu));
        out_hands = -1;
        out_feet = -1;
        call_native(
            *runtime.vm, move_walk, "GetLastMovementTraceInfoStatic",
            [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) {
                out_actor = get_field<Object*>(fn, parms, "HitActor");
                out_hands = get_field<int32_t>(fn, parms, "ExcludeHandMoves");
                out_feet = get_field<int32_t>(fn, parms, "ExcludeFootMoves");
            });
    };

    // 1. MovementTraceForBlocking hit -> GetLastMovementTraceInfoStatic reads actor flags only.
    {
        SweepHit h{};
        h.time = 0.25f;
        h.location = {10.f, 0.f, 0.f};
        h.normal = {-1.f, 0.f, 0.f};
        h.actor = hit_actor;
        h.component = hit_comp;
        mock.push_hit(h);
        bool blocked = false;
        call_native(
            *runtime.vm, move_walk, "MovementTraceForBlocking",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "End", Vec3{100.f, 0.f, 0.f});
                put_field(fn, parms, "Start", Vec3{0.f, 0.f, 0.f});
                put_field(fn, parms, "Extent", Vec3{10.f, 10.f, 10.f});
            },
            [&](Function* fn, const uint8_t* parms) {
                blocked = get_bool_field(fn, parms, "ReturnValue");
            });
        CHECK(blocked);

        Object* last_actor = nullptr;
        int32_t hands = -1, feet = -1;
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == hit_actor);
        CHECK_EQ(hands, 1);
        CHECK_EQ(feet, 0);  // Component bDenyFootMoves ignored by 0x011f2d80.
    }

    // 2. Miss clears persistent last actor to null (0x011f3ffc).
    {
        mock.push_miss();
        bool blocked = true;
        call_native(
            *runtime.vm, move_walk, "MovementTraceForBlocking",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "End", Vec3{100.f, 0.f, 0.f});
                put_field(fn, parms, "Start", Vec3{0.f, 0.f, 0.f});
                put_field(fn, parms, "Extent", Vec3{10.f, 10.f, 10.f});
            },
            [&](Function* fn, const uint8_t* parms) {
                blocked = get_bool_field(fn, parms, "ReturnValue");
            });
        CHECK(!blocked);

        Object* last_actor = hit_actor;
        int32_t hands = -1, feet = -1;
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == nullptr);
        CHECK_EQ(hands, 0);
        CHECK_EQ(feet, 0);
    }

    // 3. TestCanUnCrouch uses TdPawn CDO cylinder (H=90, R=30 -> End.z = S.z + 58),
    // NOT live crouched cylinder, and updates last_movement_trace_actor.
    {
        Object* live_cyl = apt::property(pawn, "CylinderComponent").object();
        CHECK(live_cyl != nullptr);
        const float saved_h = w.get_float(live_cyl, "CollisionHeight");
        const float saved_r = w.get_float(live_cyl, "CollisionRadius");
        const Vec3 saved_loc = w.get_vec(pawn, "Location");
        w.set_float(live_cyl, "CollisionHeight", 61.f);
        w.set_float(live_cyl, "CollisionRadius", 20.f);
        w.set_vec(pawn, "Location", {12.f, 34.f, 61.f});

        mock.calls.clear();
        SweepHit ceiling{};
        ceiling.time = 0.5f;
        ceiling.location = {12.f, 34.f, 90.f};
        ceiling.normal = {0.f, 0.f, -1.f};
        ceiling.actor = hit_actor;
        mock.push_hit(ceiling);
        bool can = true;
        call_native(
            *runtime.vm, move_crouch, "TestCanUnCrouch", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { can = get_bool_field(fn, parms, "ReturnValue"); });
        CHECK(!can);
        CHECK_EQ(mock.calls.size(), size_t(1));
        if (!mock.calls.empty()) {
            CHECK_NEAR(mock.calls[0].start.z, 61.f, 1e-4f);
            CHECK_NEAR(mock.calls[0].end.z, 61.f + (90.f * 2.f - 122.f), 1e-4f);
            CHECK_NEAR(mock.calls[0].extent.z, 90.f, 1e-4f);
        }
        Object* last_actor = nullptr;
        int32_t hands = 0, feet = 0;
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == hit_actor);

        // UTdMove_Crouch::PrePerformPhysics updates PawnOwner.bCanUnCrouch only.
        const uint8_t saved_state = w.get_byte(pawn, "MovementState");
        w.set_byte(pawn, "MovementState", 15);  // MOVE_Crouch
        w.set_bool(pawn, "bCanUnCrouch", true);
        mock.push_hit(ceiling);
        me_tick_player_move(w, pawn, 1.f / 30.f);
        CHECK(!w.get_bool(pawn, "bCanUnCrouch"));

        mock.push_miss();
        me_tick_player_move(w, pawn, 1.f / 30.f);
        CHECK(w.get_bool(pawn, "bCanUnCrouch"));
        read_last_info(last_actor, hands, feet);
        CHECK(last_actor == nullptr);  // Miss cleared persistent actor.

        w.set_byte(pawn, "MovementState", saved_state);
        w.set_float(live_cyl, "CollisionHeight", saved_h);
        w.set_float(live_cyl, "CollisionRadius", saved_r);
        w.set_vec(pawn, "Location", saved_loc);
    }

    // 4. TdMove_Slide.FloorDeclineTooSteep (0x011f30a0) binary64 -0.72 cutoff + Inf XY.
    {
        auto eval_steep = [&](Vec3 floor) {
            w.set_vec(pawn, "Floor", floor);
            bool steep = false;
            call_native(
                *runtime.vm, move_slide, "FloorDeclineTooSteep", [](Function*, uint8_t*) {},
                [&](Function* fn, const uint8_t* parms) {
                    steep = get_bool_field(fn, parms, "ReturnValue");
                });
            return steep;
        };
        CHECK(!eval_steep({0.f, 0.f, 0.72f}));  // float(0.72) == 0.7200000286 > double(0.72)
        CHECK(eval_steep({0.f, 0.f, std::nextafter(0.72f, 0.f)}));
        CHECK(eval_steep({0.f, 0.f, 0.5f}));
        CHECK(!eval_steep({0.f, 0.f, 1.f}));
        CHECK(!eval_steep({std::numeric_limits<float>::infinity(), 0.f, 0.5f}));  // Inf*0 = NaN -> false
    }

    // 5. TdMove_WallClimb.CheckDoubleJump (0x011f5820) guards, formula, and 480 boundary.
    {
        Object* cyl = apt::property(pawn, "CylinderComponent").object();
        const float h = w.get_float(cyl, "CollisionHeight");
        w.set_vec(pawn, "Location", {0.f, 0.f, 100.f});
        w.set_float(move_climb, "MinUpwardsVelocityToDoubleJump", 100.f);
        w.set_float(move_climb, "WallClimbingGravity", 200.f);
        w.set_float(move_climb, "GroundZLoc", 0.f);
        w.set_vec(move_climb, "PossibleEdgeDestination", {0.f, 0.f, 480.f});
        w.set_bool(move_climb, "bPerformedDoubleJump", false);
        w.set_bool(move_climb, "bFoundPossibleHandPlant", true);

        // Guard: 480.f > (dest.z - GroundZLoc) is strict, so 480.f exact must NOT fire.
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 50.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(move_climb, "bPerformedDoubleJump"));
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 50.f, 1e-5f);

        // Guard: MinUpwardsVelocityToDoubleJump > vel.z is strict, so equal must NOT fire.
        w.set_vec(move_climb, "PossibleEdgeDestination", {0.f, 0.f, 300.f});
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 100.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(move_climb, "bPerformedDoubleJump"));

        // Guard: bFoundPossibleHandPlant false must NOT fire.
        w.set_bool(move_climb, "bFoundPossibleHandPlant", false);
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 50.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(move_climb, "bPerformedDoubleJump"));

        // Valid double jump: exact velocity, unit Acceleration, bPerformedDoubleJump set.
        w.set_bool(move_climb, "bFoundPossibleHandPlant", true);
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 50.f});
        w.set_vec(pawn, "Acceleration", {999.f, 999.f, 999.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        const float expected_a = ((300.f - (h + 100.f)) + 4.f) * 200.f * 4.f;
        const float expected_vz = std::sqrt(expected_a);
        const Vec3 v = w.get_vec(pawn, "Velocity");
        const Vec3 acc = w.get_vec(pawn, "Acceleration");
        const float inv = 1.f / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        CHECK(w.get_bool(move_climb, "bPerformedDoubleJump"));
        CHECK_NEAR(v.x, 100.f, 1e-5f);
        CHECK_NEAR(v.z, expected_vz, 1e-3f);
        CHECK_NEAR(acc.x, v.x * inv, 1e-4f);
        CHECK_NEAR(acc.y, 0.f, 1e-5f);
        CHECK_NEAR(acc.z, v.z * inv, 1e-4f);

        // One-shot guard: calling again does nothing.
        w.set_vec(pawn, "Velocity", {10.f, 0.f, 10.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 10.f, 1e-5f);

        // Negative a clamps to 0.01f -> sqrt(0.01f) == 0.1f.
        w.set_bool(move_climb, "bPerformedDoubleJump", false);
        w.set_vec(move_climb, "PossibleEdgeDestination", {0.f, 0.f, 50.f});
        w.set_vec(pawn, "Velocity", {0.f, 0.f, 0.f});
        call_native(*runtime.vm, move_climb, "CheckDoubleJump", [](Function*, uint8_t*) {},
                    [](Function*, const uint8_t*) {});
        CHECK(w.get_bool(move_climb, "bPerformedDoubleJump"));
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, std::sqrt(0.01f), 1e-5f);
        CHECK_NEAR(w.get_vec(pawn, "Acceleration").z, 1.f, 1e-4f);
    }

    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

// Phase 1 Batch 1A: FindLedge (0x011f4160) and FindLedgeEx (0x011f47a0)
// all 6 return-table paths, poison output untouched on 0, oblique wall,
// zero dot, and miss-retained component owner semantics (0x011f4f98).
TEST(me_parkour_phase1a_find_ledge_and_ex_parity) {
    PcLedgeOrder order;  // a cast writes nothing, and 27,682 searches gave the same answer in both orders
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;

    auto& w = session->world;
    Object* pawn = game.pawn;
    Object* move = apt::property(pawn, "Moves").element(1).object();
    auto* ledge_type = static_cast<Struct*>(w.linker().find("TdGame.TdPawn.LedgeHitInfo", "ScriptStruct"));
    Class* actor_cls = w.linker().find_class("Engine.Actor");
    Class* comp_cls = w.linker().find_class("Engine.PrimitiveComponent");
    CHECK(move && ledge_type && actor_cls && comp_cls);
    if (!move || !ledge_type || !actor_cls || !comp_cls) return;

    Object* wall_actor = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1WallActor"));
    Object* comp_owner = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1CompOwner"));
    Object* wall_comp = runtime.vm->new_object(comp_cls, comp_owner, names().make("Phase1WallComp"));
    Object* top_actor = runtime.vm->new_object(actor_cls, pawn->outer, names().make("Phase1TopActor"));
    w.set_bool(wall_actor, "bExludeHandMoves", true);
    w.set_bool(comp_owner, "bExludeFootMoves", true);
    w.set_object(wall_comp, "Owner", comp_owner);
    w.set_bool(wall_comp, "bDenyHandMoves", false);
    w.set_bool(wall_comp, "bDenyFootMoves", false);
    w.set_float(pawn, "LedgeFindDepth", 4.f);

    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);

    struct LedgeOut {
        Vec3 loc{}, lnorm{}, mnorm{};
        Object* actor = nullptr;
        bool feet = false, hands = false;
    };

    auto invoke = [&](bool ex, Vec3 start, Vec3 end, Vec3 extent, LedgeOut& out, bool poison) -> int32_t {
        int32_t ret = -99;
        const char* fn_name = ex ? "FindLedgeEx" : "FindLedge";
        call_native(
            *runtime.vm, move, fn_name,
            [&](Function* fn, uint8_t* parms) {
                Property* p_out = req_prop(fn, "out_LedgeHit");
                if (poison && p_out) {
                    put_field(ledge_type, parms + p_out->offset, "LedgeLocation", Vec3{777.f, 888.f, 999.f});
                    put_field(ledge_type, parms + p_out->offset, "LedgeNormal", Vec3{1.f, 2.f, 3.f});
                    put_field(ledge_type, parms + p_out->offset, "MoveNormal", Vec3{4.f, 5.f, 6.f});
                    put_field(ledge_type, parms + p_out->offset, "MoveActor", top_actor);
                }
                put_field(fn, parms, "Start", start);
                put_field(fn, parms, "End", end);
                put_field(fn, parms, "Extent", extent);
            },
            [&](Function* fn, const uint8_t* parms) {
                Property* p_out = req_prop(fn, "out_LedgeHit");
                if (p_out) {
                    const uint8_t* s = parms + p_out->offset;
                    out.loc = get_field<Vec3>(ledge_type, s, "LedgeLocation");
                    out.lnorm = get_field<Vec3>(ledge_type, s, "LedgeNormal");
                    out.mnorm = get_field<Vec3>(ledge_type, s, "MoveNormal");
                    out.actor = get_field<Object*>(ledge_type, s, "MoveActor");
                    out.feet = get_bool_field(ledge_type, s, "FeetExcluded");
                    out.hands = get_bool_field(ledge_type, s, "HandsExcluded");
                }
                ret = ex ? get_field<int32_t>(fn, parms, "ReturnValue")
                         : int32_t(get_bool_field(fn, parms, "ReturnValue"));
            });
        return ret;
    };

    const Vec3 S{0.f, 0.f, 100.f}, E{100.f, 0.f, 100.f}, X{10.f, 10.f, 20.f};

    // Row 1: FindLedgeEx thin upward cast hits with time > 0 -> returns 0, output untouched.
    {
        mock.calls.clear();
        SweepHit thin{};
        thin.time = 0.4f;
        thin.normal = {0.f, 0.f, -1.f};
        mock.push_hit(thin);
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 0);
        CHECK_EQ(mock.calls.size(), size_t(1));
        CHECK_NEAR(mock.calls[0].start.z, 81.f, 1e-4f);
        CHECK_NEAR(mock.calls[0].end.z, 119.f, 1e-4f);
        CHECK_NEAR(mock.calls[0].extent.z, 1.f, 1e-4f);
        CHECK_NEAR(out.loc.x, 777.f, 1e-4f);  // Poison untouched.
        CHECK(out.actor == top_actor);
    }

    // Row 2: First downward ray misses -> FindLedge returns 0; FindLedgeEx returns 1
    // retaining wall Z and component owner (0x011f4f98), with hit.actor cleared by miss.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 103.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        wall.component = wall_comp;

        mock.calls.clear();
        mock.push_hit(wall);  // forward hit (FindLedge skips thin probe)
        mock.push_miss();     // downward miss
        LedgeOut out_plain{};
        CHECK_EQ(invoke(false, S, E, X, out_plain, true), 0);
        CHECK_EQ(mock.calls.size(), size_t(2));
        CHECK_NEAR(out_plain.loc.x, 777.f, 1e-4f);

        mock.calls.clear();
        mock.push_miss();     // thin upward clear
        mock.push_hit(wall);  // forward hit
        mock.push_miss();     // downward miss -> clears hit.actor, retains hit.component & location.z
        LedgeOut out_ex{};
        CHECK_EQ(invoke(true, S, E, X, out_ex, true), 1);
        CHECK_EQ(mock.calls.size(), size_t(3));
        CHECK_NEAR(out_ex.loc.x, 60.f, 1e-3f);
        CHECK_NEAR(out_ex.loc.z, 103.f, 1e-3f);
        CHECK_NEAR(out_ex.lnorm.x, -1.f, 1e-4f);
        CHECK_NEAR(out_ex.mnorm.x, -1.f, 1e-4f);
        CHECK(out_ex.actor == comp_owner);  // Component.Owner survived downward miss.
        CHECK(out_ex.feet);                 // comp_owner.bExludeFootMoves == true.
        CHECK(!out_ex.hands);               // wall_actor was cleared on downward miss!
    }

    // Row 3: First downward ray hits with time > 0 (oblique 45 deg wall) -> FindLedge=1, FindLedgeEx=2.
    {
        const float inv_s2 = 1.f / std::sqrt(2.f);
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {40.f, 0.f, 100.f};
        wall.normal = {-inv_s2, -inv_s2, 0.f};
        wall.actor = wall_actor;
        SweepHit top{};
        top.time = 0.25f;
        top.location = {60.f, 0.f, 112.f};
        top.normal = {0.f, 0.f, 1.f};
        top.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(top);
        LedgeOut out_ex{};
        CHECK_EQ(invoke(true, S, E, X, out_ex, true), 2);
        // reach = (1 + sqrt(0.5)*sqrt(0.5)*K) * 10 / sqrt(0.5) = (1 + 0.5*K)*10*sqrt(2)
        const float expected_reach =
            float((1.0 + std::sqrt(1.0 - double(inv_s2 * inv_s2)) * double(inv_s2) *
                             double(0.8284270167350769f)) *
                  10.0) /
            inv_s2;
        CHECK_NEAR(out_ex.loc.x, 40.f + expected_reach, 1e-2f);
        CHECK_NEAR(out_ex.loc.z, 112.f, 1e-4f);
        CHECK_NEAR(out_ex.lnorm.z, 1.f, 1e-4f);
        CHECK_NEAR(out_ex.mnorm.x, -inv_s2, 1e-4f);
        CHECK(out_ex.actor == top_actor);
    }

    // Zero-dot case (wall normal perpendicular to approach): no division by zero / NaN.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {0.f, 1.f, 0.f};  // dot(wall, dir=(1,0,0)) == 0
        wall.actor = wall_actor;
        SweepHit top{};
        top.time = 0.2f;
        top.location = {60.f, -4.f, 110.f};
        top.normal = {0.f, 0.f, 1.f};
        top.actor = top_actor;
        mock.calls.clear();
        mock.push_hit(wall);
        mock.push_hit(top);
        LedgeOut out{};
        CHECK_EQ(invoke(false, S, E, X, out, true), 1);
        CHECK(std::isfinite(out.loc.x) && std::isfinite(out.loc.y) && std::isfinite(out.loc.z));
        CHECK_NEAR(out.loc.x, 60.f, 1e-3f);  // reach == Extent.x == 10, undivided.
    }

    // Row 4: Downward ray starts in contact (time == 0), midpoint retry misses -> 0 untouched.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        SweepHit embedded{};
        embedded.time = 0.f;
        embedded.location = {64.f, 0.f, 120.f};
        embedded.normal = {0.f, 0.f, 1.f};
        embedded.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(embedded);
        mock.push_miss();
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 0);
        CHECK_EQ(mock.calls.size(), size_t(4));
        CHECK_NEAR(mock.calls[3].start.z, 100.f, 1e-3f);  // Midpoint between 120 and 80.
        CHECK_NEAR(out.loc.x, 777.f, 1e-4f);
    }

    // Row 5: Downward ray time == 0, midpoint retry hits at time == 0 -> returns 1, wall normals, retry Z.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        SweepHit embedded{};
        embedded.time = 0.f;
        embedded.location = {64.f, 0.f, 120.f};
        embedded.normal = {0.f, 0.f, 1.f};
        SweepHit retry_zero{};
        retry_zero.time = 0.f;
        retry_zero.location = {64.f, 0.f, 99.f};
        retry_zero.normal = {0.f, 0.f, 1.f};
        retry_zero.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(embedded);
        mock.push_hit(retry_zero);
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 1);
        CHECK_NEAR(out.loc.z, 99.f, 1e-4f);
        CHECK_NEAR(out.lnorm.x, -1.f, 1e-4f);
        CHECK_NEAR(out.mnorm.x, -1.f, 1e-4f);
        CHECK(out.actor == top_actor);
    }

    // Row 6: Downward ray time == 0, midpoint retry hits at time > 0 -> returns 2, retry normal & Z.
    {
        SweepHit wall{};
        wall.time = 0.5f;
        wall.location = {50.f, 0.f, 100.f};
        wall.normal = {-1.f, 0.f, 0.f};
        wall.actor = wall_actor;
        SweepHit embedded{};
        embedded.time = 0.f;
        embedded.location = {64.f, 0.f, 120.f};
        embedded.normal = {0.f, 0.f, 1.f};
        SweepHit retry_ok{};
        retry_ok.time = 0.3f;
        retry_ok.location = {64.f, 0.f, 94.f};
        retry_ok.normal = {0.f, 0.f, 1.f};
        retry_ok.actor = top_actor;

        mock.calls.clear();
        mock.push_miss();
        mock.push_hit(wall);
        mock.push_hit(embedded);
        mock.push_hit(retry_ok);
        LedgeOut out{};
        CHECK_EQ(invoke(true, S, E, X, out, true), 2);
        CHECK_NEAR(out.loc.z, 94.f, 1e-4f);
        CHECK_NEAR(out.lnorm.z, 1.f, 1e-4f);
        CHECK_NEAR(out.mnorm.x, -1.f, 1e-4f);
        CHECK(out.actor == top_actor);
    }

    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

// Answers a cast of FindLedgeEx by what it asks: free room at the start, the
// wall ahead, or the top behind the wall.
class LedgeWorld final : public CollisionWorld {
public:
    ScriptedResult room, wall, top[2];
    int rooms = 0, walls = 0, tops = 0;
    CollisionStats empty_stats{};

    bool line_trace(const Vec3& start, const Vec3& end, const Vec3&, SweepHit* hit, const Object*, float, bool,
                    SweepContact, const LineTraceQuery*) override {
        const ScriptedResult* r;
        if (start.x != end.x) r = &wall, ++walls;
        else if (start.x == 0.f) r = &room, ++rooms;
        else r = &top[std::min(tops++, 1)];
        if (r->hit && hit) *hit = r->data;
        return r->hit;
    }
    bool sweep_cylinder(const Vec3&, const Vec3&, float, float, SweepHit*, const Vec3*, const LineTraceQuery*) override {
        return false;
    }
    bool point_check(const Vec3&, const Vec3&, SweepHit*, bool, const CollisionActorFilter*) const override {
        return false;
    }
    const CollisionStats& stats() const override { return empty_stats; }
};

TEST(me_parkour_ledge_search_answers_the_same_in_both_orders) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    Object* move = apt::property(game.pawn, "Moves").element(1).object();
    auto* wall_actor = runtime.vm->new_object(w.linker().find_class("Engine.Actor"), game.pawn->outer,
                                              names().make("LedgeWall"));
    LedgeWorld mock;
    ScopedCollision guard(&mock);
    PcLedgeOrder order;
    const auto result = [&](float time, Vec3 normal, float z) {
        ScriptedResult r{};
        r.hit = time >= 0.f;
        r.data.time = time;
        r.data.normal = normal;
        r.data.location = {50.f, 0.f, z};
        r.data.actor = wall_actor;
        return r;
    };
    const auto ask = [&](bool pc) {
        ledge_order_slow = pc;
        mock.rooms = mock.walls = mock.tops = 0;
        std::vector<uint8_t> answer;
        call_native(
            *runtime.vm, move, "FindLedgeEx",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "Start", Vec3{0.f, 0.f, 100.f});
                put_field(fn, parms, "End", Vec3{100.f, 0.f, 100.f});
                put_field(fn, parms, "Extent", Vec3{10.f, 10.f, 20.f});
            },
            [&](Function* fn, const uint8_t* parms) { answer.assign(parms, parms + fn->props_size); });
        return answer;
    };
    int found = 0;
    const float times[] = {-1.f, 0.f, .5f};
    for (float room : times) for (float wall : times) for (float top : times) for (float again : times) {
        mock.room = result(room, {0.f, 0.f, -1.f}, 90.f);
        mock.wall = result(wall, {-1.f, 0.f, 0.f}, 103.f);
        mock.top[0] = result(top, {0.f, 0.f, 1.f}, 112.f);
        mock.top[1] = result(again, {0.f, 0.f, 1.f}, 94.f);
        const auto pc = ask(true);
        CHECK_EQ(mock.rooms, 1);
        CHECK_EQ(mock.walls, room > 0.f ? 0 : 1);
        const auto ours = ask(false);
        CHECK(!ours.empty() && ours == pc);
        CHECK_EQ(mock.walls, 1);
        CHECK_EQ(mock.rooms, wall > 0.f ? 1 : 0);  // no wall, no second cast
        found += mock.tops > 0;
    }
    CHECK_EQ(found, 18);  // a wall, and room that is free or touched at time 0
}

// Phase 1 Batch 1B: Falling pre/post, Landing post (FXM_SoftlandingWaves_01),
// Barge & AirBarge pre, 180TurnInAir pre, RumpSlide pre/post, EnterCover pre,
// and TdPhysicsMove uncontrolled-falling exit.
TEST(me_parkour_phase1b_player_hooks_parity) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;

    auto& w = session->world;
    Object* pawn = game.pawn;
    Object* pc = game.player_controller;
    auto move_of = [&](int idx) { return apt::property(pawn, "Moves").element(idx).object(); };
    Object* m_falling = move_of(2);
    Object* m_barge = move_of(19);
    Object* m_landing = move_of(20);
    Object* m_turn180 = move_of(25);
    Object* m_rumpslide = move_of(38);
    Object* m_airbarge = move_of(85);
    CHECK(m_falling && m_barge && m_landing && m_turn180 && m_rumpslide && m_airbarge);
    if (!m_falling || !m_barge || !m_landing || !m_turn180 || !m_rumpslide || !m_airbarge) return;

    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    const float dt = 0.1f;

    // 1. Falling pre (0x012077b0) + post (0x011f7750): AirTime/bStickyAim & CloseToGround latch.
    {
        w.set_byte(pawn, "MovementState", 2);
        w.set_byte(pawn, "Physics", PHYS_Walking);  // Avoid auto-move interference
        w.set_bool(m_falling, "bCheckForSoftLanding", false);
        w.set_bool(m_falling, "bCheckExitToUncontrolledFalling", false);
        w.set_float(m_falling, "AirTime", 0.4f);
        w.set_float(m_falling, "StickyAimAfterAirTime", 0.5f);
        w.set_bool(m_falling, "bStickyAim", true);
        w.set_bool(m_falling, "bCloseToGround", false);

        // AirTime becomes 0.5f == StickyAimAfterAirTime (strict > -> clears bStickyAim!).
        me_tick_player_move(w, pawn, dt);
        CHECK_NEAR(w.get_float(m_falling, "AirTime"), 0.5f, 1e-5f);
        CHECK(!w.get_bool(m_falling, "bStickyAim"));

        // AirTime becomes 0.6f > 0.5f -> sets bStickyAim!
        me_tick_player_move(w, pawn, dt);
        CHECK_NEAR(w.get_float(m_falling, "AirTime"), 0.6f, 1e-5f);
        CHECK(w.get_bool(m_falling, "bStickyAim"));

        // Post: speed2d == 10.f (not strictly > 10) -> no trace.
        mock.calls.clear();
        w.set_vec(pawn, "Velocity", {10.f, 0.f, -200.f});
        w.set_float(m_falling, "MoveActiveTime", 1.f);
        me_tick_pawn_special(w, pawn, dt);
        CHECK_EQ(mock.calls.size(), size_t(0));
        CHECK_NEAR(w.get_float(m_falling, "MoveActiveTime"), 1.1f, 1e-5f);
        CHECK(!w.get_bool(m_falling, "bCloseToGround"));

        // Post: speed2d > 10 -> traces S -> S + V*0.4f from Location - (0,0,H), latches bCloseToGround.
        Object* cyl = apt::property(pawn, "CylinderComponent").object();
        const float h = w.get_float(cyl, "CollisionHeight");
        w.set_vec(pawn, "Location", {100.f, 200.f, 500.f});
        w.set_vec(pawn, "Velocity", {100.f, 0.f, -250.f});
        SweepHit ground{};
        ground.time = 0.5f;
        ground.normal = {0.f, 0.f, 1.f};
        mock.push_hit(ground);
        me_tick_pawn_special(w, pawn, dt);
        CHECK_EQ(mock.calls.size(), size_t(1));
        if (!mock.calls.empty()) {
            CHECK_NEAR(mock.calls[0].start.z, 500.f - h, 1e-3f);
            CHECK_NEAR(mock.calls[0].end.x, 140.f, 1e-3f);
            CHECK_NEAR(mock.calls[0].end.z, (500.f - h) - 100.f, 1e-3f);
        }
        CHECK(w.get_bool(m_falling, "bCloseToGround"));

        // Latched: subsequent slow frame does NOT trace or clear bCloseToGround.
        mock.calls.clear();
        w.set_vec(pawn, "Velocity", {0.f, 0.f, -200.f});
        me_tick_pawn_special(w, pawn, dt);
        CHECK_EQ(mock.calls.size(), size_t(0));
        CHECK(w.get_bool(m_falling, "bCloseToGround"));
    }

    // 2. Landing post (0x011f7970): sets FXM_SoftlandingWaves_01 = max(0, 1 - MoveActiveTime) BEFORE age increment.
    {
        Class* mic_cls = w.linker().find_class("Engine.MaterialInstanceConstant");
        CHECK(mic_cls != nullptr);
        Object* mic = runtime.vm->new_object(mic_cls, pawn->outer, names().make("Phase1SoftMat"));
        w.set_byte(pawn, "MovementState", 20);
        w.set_object(m_landing, "SoftLandingMaterialInstance", mic);

        auto read_wave = [&]() -> float {
            const auto arr = apt::property(mic, "ScalarParameterValues").array();
            CHECK(arr.num >= 1);
            if (!arr.data || arr.num < 1) return -999.f;
            Property* p_arr = w.prop_of(mic, "ScalarParameterValues");
            Struct* st = prop_struct_type(prop_inner(p_arr));
            const int stride = prop_element_stride(prop_inner(p_arr));
            const Name target = names().make("FXM_SoftlandingWaves_01");
            for (int i = 0; i < arr.num; ++i) {
                const uint8_t* row = static_cast<const uint8_t*>(arr.data) + size_t(i) * stride;
                if (get_field<Name>(st, row, "ParameterName") == target)
                    return get_field<float>(st, row, "ParameterValue");
            }
            return -999.f;
        };

        w.set_float(m_landing, "MoveActiveTime", 0.25f);
        me_tick_pawn_special(w, pawn, 0.1f);
        CHECK_NEAR(read_wave(), 0.75f, 1e-5f);  // Uses pre-increment MoveActiveTime (0.25)
        CHECK_NEAR(w.get_float(m_landing, "MoveActiveTime"), 0.35f, 1e-5f);

        w.set_float(m_landing, "MoveActiveTime", 1.5f);
        me_tick_pawn_special(w, pawn, 0.1f);
        CHECK_NEAR(read_wave(), 0.f, 1e-5f);  // Clamped at 0

        w.set_float(m_landing, "MoveActiveTime", -0.25f);
        me_tick_pawn_special(w, pawn, 0.1f);
        CHECK_NEAR(read_wave(), 1.25f, 1e-5f);  // No upper clamp
        w.set_object(m_landing, "SoftLandingMaterialInstance", nullptr);
    }

    // 3a. Barge pre (0x012090d0): MAH_Down(4) && !bHasDealtDamage && bBargeWithHands -> AbortBarge (SetMove(1)).
    {
        w.set_byte(pawn, "MovementState", 19);
        w.set_byte(pawn, "Physics", PHYS_Walking);
        w.set_byte(pawn, "MoveActionHint", 4);
        w.set_bool(m_barge, "bHasDealtDamage", true);
        w.set_bool(m_barge, "bBargeWithHands", true);
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 19);  // Blocked by bHasDealtDamage

        w.set_bool(m_barge, "bHasDealtDamage", false);
        w.set_bool(m_barge, "bBargeWithHands", false);
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 19);  // Blocked by !bBargeWithHands

        w.set_bool(m_barge, "bBargeWithHands", true);
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 1);   // AbortBarge -> MOVE_Walking
    }

    // 3b. AirBarge pre (0x01209110): +30 overlap probe, blocked Z clamp + PreCollisionVelocity * 0.5 overwrite.
    {
        w.set_byte(pawn, "MovementState", 85);
        w.set_byte(pawn, "Physics", PHYS_Walking);
        w.set_byte(pawn, "MoveActionHint", 0);
        w.set_bool(m_airbarge, "bCheckExitToUncontrolledFalling", false);
        w.set_bool(m_airbarge, "bHasDealtDamage", false);
        w.set_bool(m_airbarge, "bBargeWithHands", false);
        w.set_float(m_airbarge, "TotalHeightBoost", 100.f);
        w.set_float(m_airbarge, "HeightBoostDuration", 0.5f);
        w.set_float(m_airbarge, "HeightBoostLeft", 40.f);
        w.set_vec(m_airbarge, "PreCollisionVelocity", {});
        w.set_vec(pawn, "Location", {0.f, 0.f, 200.f});
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 250.f});

        // Clear overlap: moves up by dz = (100/0.5)*0.1 = 20, probes at z + 30 = 230.
        mock.point_calls.clear();
        mock.point_hit_result = false;
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(mock.point_calls.size(), size_t(1));
        if (!mock.point_calls.empty()) CHECK_NEAR(mock.point_calls[0].first.z, 230.f, 1e-3f);
        CHECK_NEAR(w.get_vec(pawn, "Location").z, 220.f, 1e-3f);
        CHECK_NEAR(w.get_float(m_airbarge, "HeightBoostLeft"), 20.f, 1e-3f);
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 250.f, 1e-3f);

        // Blocked overlap WITHOUT PreCollisionVelocity: no upward move, positive Vel.Z clamped to 0.
        mock.point_hit_result = true;
        me_tick_player_move(w, pawn, dt);
        CHECK_NEAR(w.get_vec(pawn, "Location").z, 220.f, 1e-3f);
        CHECK_NEAR(w.get_float(m_airbarge, "HeightBoostLeft"), 0.f, 1e-3f);
        CHECK_NEAR(w.get_vec(pawn, "Velocity").z, 0.f, 1e-3f);

        // Blocked overlap WITH PreCollisionVelocity: second branch overwrites Velocity = pre * 0.5 and clears it.
        w.set_float(m_airbarge, "HeightBoostLeft", 10.f);
        w.set_vec(pawn, "Velocity", {100.f, 0.f, 300.f});
        w.set_vec(m_airbarge, "PreCollisionVelocity", {400.f, -200.f, 80.f});
        me_tick_player_move(w, pawn, dt);
        const Vec3 v_after = w.get_vec(pawn, "Velocity");
        CHECK_NEAR(v_after.x, 200.f, 1e-3f);
        CHECK_NEAR(v_after.y, -100.f, 1e-3f);
        CHECK_NEAR(v_after.z, 40.f, 1e-3f);
        CHECK_NEAR(w.get_vec(m_airbarge, "PreCollisionVelocity").x, 0.f, 1e-5f);
        CHECK_NEAR(w.get_float(m_airbarge, "HeightBoostLeft"), -10.f, 1e-3f);  // Uncapped subtraction
        mock.point_hit_result = false;
    }

    // 4. 180TurnInAir pre (0x0120c120): strict > 0.3f age and strict < 0.1f VelocityMagnitude -> SetMove(20).
    {
        w.set_byte(pawn, "MovementState", 25);
        w.set_float(pawn, "EnterFallingHeight", w.get_vec(pawn, "Location").z);  // Avoid hard-landing -> LayOnGround(26)
        w.set_bool(m_turn180, "bCheckForSoftLanding", false);
        w.set_bool(m_turn180, "bCheckExitToUncontrolledFalling", false);
        w.set_float(m_turn180, "MoveActiveTime", 0.3f);  // Exactly 0.3f must NOT trigger!
        w.set_float(pawn, "VelocityMagnitude", 0.05f);
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 25);

        w.set_float(m_turn180, "MoveActiveTime", 0.31f);
        w.set_float(pawn, "VelocityMagnitude", 0.1f);  // Exactly 0.1f must NOT trigger!
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 25);

        w.set_float(pawn, "VelocityMagnitude", 0.05f);  // Both strict -> SetMove(20)!
        me_tick_player_move(w, pawn, dt);
        // TdMove_Landing.StartMove sees landing from 180TurnInAir and chains immediately into LayOnGround (26).
        CHECK_EQ(w.get_byte(pawn, "OldMovementState"), 20);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 26);
    }

    // 5. RumpSlide pre (0x01208d70) + post (0x011fa1c0): steering, speed clamp, EnterFallingHeight, TimeFalling > 0.1.
    {
        w.set_byte(pawn, "MovementState", 38);
        w.set_bool(pawn, "bUncontrolledSlide", true);
        w.set_vec(pawn, "UncontrolledSlideNormal", {0.f, 1.f, 0.f});  // Side = (1, 0, 0)
        w.set_vec(pawn, "Velocity", {0.f, 600.f, 0.f});
        w.set_vec(pawn, "Location", {10.f, 20.f, 777.f});
        w.set_float(pawn, "EnterFallingHeight", 100.f);
        w.set_float(m_rumpslide, "SideControl", 2000.f);
        w.set_float(m_rumpslide, "MaxSlideSpeed", 500.f);
        w.set_bool(m_rumpslide, "bTouchedFallHeightVolume", false);
        w.set_byte(pawn, "MoveActionHint", 1);  // MAH_Left -> +Side = (+1, 0, 0)
        me_tick_player_move(w, pawn, dt);
        const Vec3 v_left = w.get_vec(pawn, "Velocity");
        // V' = (200, 600, 0), clamped to MaxSlideSpeed = 500
        const float mag_left = std::sqrt(v_left.x * v_left.x + v_left.y * v_left.y + v_left.z * v_left.z);
        CHECK_NEAR(mag_left, 500.f, 1e-2f);
        CHECK(v_left.x > 0.f && v_left.y > 0.f);
        CHECK_NEAR(w.get_float(pawn, "EnterFallingHeight"), 777.f, 1e-4f);

        // ActualAccelX steering when hint == 0, and bTouchedFallHeightVolume skips EnterFallingHeight update.
        w.set_byte(pawn, "MoveActionHint", 0);
        w.set_float(pc, "ActualAccelX", 1.f);  // x = -1 -> -Side = (-1, 0, 0)
        w.set_vec(pawn, "Velocity", {0.f, 400.f, 0.f});
        w.set_vec(pawn, "Location", {10.f, 20.f, 999.f});
        w.set_bool(m_rumpslide, "bTouchedFallHeightVolume", true);
        me_tick_player_move(w, pawn, dt);
        const Vec3 v_acc = w.get_vec(pawn, "Velocity");
        CHECK(v_acc.x < 0.f);
        CHECK_NEAR(std::sqrt(v_acc.x * v_acc.x + v_acc.y * v_acc.y), 400.f, 1e-2f);
        CHECK_NEAR(w.get_float(pawn, "EnterFallingHeight"), 777.f, 1e-4f);

        // Post: bUncontrolledSlide false -> TimeFalling accumulates; > 0.1f with miss calls SetMove(2) & keeps TimeFalling.
        w.set_bool(pawn, "bUncontrolledSlide", false);
        w.set_float(m_rumpslide, "TimeFalling", 0.05f);
        w.set_float(m_rumpslide, "MoveActiveTime", 2.f);
        mock.calls.clear();
        SweepHit slope_hit{};
        slope_hit.time = 0.5f;
        slope_hit.normal = {0.f, 0.f, 1.f};
        mock.push_hit(slope_hit);
        me_tick_pawn_special(w, pawn, 0.1f);  // TimeFalling=0.15 > 0.1, hit resets to 0!
        CHECK_EQ(mock.calls.size(), size_t(1));
        CHECK_NEAR(w.get_float(m_rumpslide, "TimeFalling"), 0.f, 1e-5f);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 38);

        w.set_float(m_rumpslide, "TimeFalling", 0.05f);
        mock.push_miss();
        me_tick_pawn_special(w, pawn, 0.1f);  // TimeFalling=0.15 > 0.1, miss -> SetMove(2), TimeFalling retained, age still advances!
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 2);
        CHECK_NEAR(w.get_float(m_rumpslide, "TimeFalling"), 0.15f, 1e-5f);
        CHECK_NEAR(w.get_float(m_rumpslide, "MoveActiveTime"), 2.2f, 1e-5f);
    }

    // 6. EnterCover pre (0x011fe0d0): fail condition on slow XY progress and PreviousLocation update.
    {
        Class* ec_cls = w.linker().find_class("TdGame.TdMove_EnterCover");
        CHECK(ec_cls != nullptr);
        if (ec_cls) {
            Object* ec = runtime.vm->new_object(ec_cls, pawn, names().make("Phase1EnterCover"));
            w.set_object(ec, "PawnOwner", pawn);
            w.set_float(ec, "PreciseLocationSpeed", 400.f);
            w.set_bool(ec, "bPerformedPhysics", false);
            w.set_bool(ec, "bCheckFailCondition", true);
            w.set_vec(pawn, "Location", {50.f, 60.f, 70.f});
            // Slot into Moves[75] temporarily and tick via pre_physics_move.
            auto moves_arr = apt::property(pawn, "Moves").array();
            Object** slot = static_cast<Object**>(moves_arr.data) + 75;
            Object* prev_slot = *slot;
            *slot = ec;
            w.set_byte(pawn, "MovementState", 75);

            // First tick: records PreviousLocation and sets bPerformedPhysics, does not fail.
            me_tick_player_move(w, pawn, dt);
            CHECK(w.get_bool(ec, "bPerformedPhysics"));
            CHECK(w.get_bool(ec, "bCheckFailCondition"));
            CHECK_NEAR(w.get_vec(ec, "PreviousLocation").x, 50.f, 1e-4f);

            // Second tick: moved 5uu < 400*0.1*0.25 = 10uu -> fires FailedToReachPreciseLocation (clears bCheckFailCondition).
            w.set_vec(pawn, "Location", {55.f, 60.f, 70.f});
            me_tick_player_move(w, pawn, dt);
            CHECK(!w.get_bool(ec, "bCheckFailCondition"));
            CHECK_NEAR(w.get_vec(ec, "PreviousLocation").x, 55.f, 1e-4f);

            *slot = prev_slot;
        }
    }

    // 7. TdPhysicsMove uncontrolled falling exit (0x01206ef3 -> SetMove(72)).
    {
        w.set_byte(pawn, "MovementState", 2);
        w.set_bool(m_falling, "bCheckForSoftLanding", false);
        w.set_bool(m_falling, "bCheckExitToUncontrolledFalling", true);
        w.set_float(pawn, "EnterFallingHeight", 2000.f);
        w.set_float(pawn, "FallingUncontrolledHeight", 1000.f);
        w.set_vec(pawn, "Location", {0.f, 0.f, 1000.f});  // diff == 1000.f (not strict >)
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 2);

        w.set_vec(pawn, "Location", {0.f, 0.f, 999.f});  // diff == 1001.f > 1000.f -> SetMove(72)
        me_tick_player_move(w, pawn, dt);
        CHECK_EQ(w.get_byte(pawn, "MovementState"), 72);
    }

    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_parkour_phase1c_engine_anim_parity) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;

    World& w = session->world;
    Vm& vm = *runtime.vm;
    Object* pawn = game.pawn;
    Object* mesh1p = w.get_object(pawn, "Mesh1p");
    CHECK(mesh1p != nullptr);
    if (!mesh1p) return;
    Object* skel_mesh = w.get_object(mesh1p, "SkeletalMesh");
    CHECK(skel_mesh != nullptr);
    if (!skel_mesh) return;

    auto set_children = [&](Object* parent, const std::vector<std::pair<Object*, float>>& entries) {
        Property* p = w.prop_of(parent, "Children");
        CHECK(p != nullptr);
        if (!p) return;
        auto* arr = reinterpret_cast<ScriptArray*>(parent->props + p->offset);
        Property* inner = prop_inner(p);
        Struct* st = prop_struct_type(inner);
        const int stride = prop_element_stride(inner);
        array_resize(*arr, int32_t(entries.size()), stride);
        Property* p_anim = st->find_prop(names().make("Anim"));
        Property* p_weight = st->find_prop(names().make("Weight"));
        for (size_t i = 0; i < entries.size(); ++i) {
            uint8_t* row = static_cast<uint8_t*>(arr->data) + i * stride;
            std::memset(row, 0, size_t(stride));
            std::memcpy(row + p_anim->offset, &entries[i].first, sizeof(Object*));
            std::memcpy(row + p_weight->offset, &entries[i].second, sizeof(float));
        }
    };

    auto copy_anim_sets = [&](Object* dst, Object* src) {
        Property* ps = w.prop_of(src, "AnimSets");
        Property* pd = w.prop_of(dst, "AnimSets");
        CHECK(ps && pd);
        if (!ps || !pd) return;
        const auto* sa = reinterpret_cast<const ScriptArray*>(src->props + ps->offset);
        auto* da = reinterpret_cast<ScriptArray*>(dst->props + pd->offset);
        array_resize(*da, sa->num, sizeof(Object*));
        if (sa->num > 0 && sa->data && da->data)
            std::memcpy(da->data, sa->data, size_t(sa->num) * sizeof(Object*));
    };

    auto read_int = [&](Object* o, const char* name) -> int32_t {
        Property* p = w.prop_of(o, name);
        int32_t v = 0;
        if (p && o && o->props) std::memcpy(&v, o->props + p->offset, sizeof v);
        return v;
    };
    auto write_int = [&](Object* o, const char* name, int32_t v) {
        Property* p = w.prop_of(o, name);
        if (p && o && o->props) std::memcpy(o->props + p->offset, &v, sizeof v);
    };

    Class* comp_cls = w.linker().find_class("Engine.SkeletalMeshComponent");
    Class* tree_cls = w.linker().find_class("Engine.AnimTree");
    Class* slot_cls = w.linker().find_class("Engine.AnimNodeSlot");
    Class* blist_cls = w.linker().find_class("Engine.AnimNodeBlendList");
    Class* seq_cls = w.linker().find_class("Engine.AnimNodeSequence");
    Class* tdseq_cls = w.linker().find_class("TdGame.TdAnimNodeSequence");
    CHECK(comp_cls && tree_cls && slot_cls && blist_cls && seq_cls && tdseq_cls);
    if (!comp_cls || !tree_cls || !slot_cls || !blist_cls || !seq_cls || !tdseq_cls) return;

    // 1. Sequence setters, StopAnim, SetPosition, Queries, AdvanceBy exact endpoints.
    {
        Object* comp = vm.new_object(comp_cls, nullptr, names().make("P1C_SeqComp"));
        Object* root = vm.new_object(tree_cls, comp, names().make("P1C_SeqTree"));
        Object* seq = vm.new_object(seq_cls, root, names().make("P1C_SeqNode"));
        w.set_object(comp, "Owner", pawn);
        w.set_object(comp, "SkeletalMesh", skel_mesh);
        w.set_object(comp, "AnimTreeTemplate", root);
        w.set_object(comp, "Animations", root);
        w.set_float(comp, "GlobalAnimRateScale", 1.f);
        copy_anim_sets(comp, mesh1p);
        set_children(root, {{seq, 1.f}});

        AnimTreeRuntime* rt = animtree_runtime(w, comp);
        CHECK(rt && rt->valid());
        if (!rt || !rt->valid()) return;

        // SetAnim preserves clocks & bPlaying, sets AnimLinkupIndex=-1 on unresolved, >=0 on resolved.
        w.set_float(seq, "CurrentTime", 0.25f);
        w.set_float(seq, "PreviousTime", 0.10f);
        w.set_bool(seq, "bPlaying", false);
        call_native(vm, seq, "SetAnim",
            [&](Function* fn, uint8_t* parms) { put_field(fn, parms, "Sequence", names().make("NoSuchClipP1C")); },
            [&](Function*, const uint8_t*) {});
        CHECK(w.get_name(seq, "AnimSeqName") == names().make("NoSuchClipP1C"));
        CHECK(w.get_object(seq, "AnimSeq") == nullptr);
        CHECK_EQ(read_int(seq, "AnimLinkupIndex"), -1);
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), 0.25f, 1e-6f);
        CHECK_NEAR(w.get_float(seq, "PreviousTime"), 0.10f, 1e-6f);
        CHECK(!w.get_bool(seq, "bPlaying"));

        call_native(vm, seq, "SetAnim",
            [&](Function* fn, uint8_t* parms) { put_field(fn, parms, "Sequence", names().make("RunFwd")); },
            [&](Function*, const uint8_t*) {});
        Object* q_run = w.get_object(seq, "AnimSeq");
        CHECK(q_run != nullptr);
        CHECK(read_int(seq, "AnimLinkupIndex") >= 0);
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), 0.25f, 1e-6f);
        CHECK(!w.get_bool(seq, "bPlaying"));

        // bIsIssuingNotifies guard ignores a different name.
        w.set_bool(seq, "bIsIssuingNotifies", true);
        call_native(vm, seq, "SetAnim",
            [&](Function* fn, uint8_t* parms) { put_field(fn, parms, "Sequence", names().make("Stand")); },
            [&](Function*, const uint8_t*) {});
        CHECK(w.get_name(seq, "AnimSeqName") == names().make("RunFwd"));
        w.set_bool(seq, "bIsIssuingNotifies", false);

        const float L = q_run ? w.get_float(q_run, "SequenceLength") : 0.f;
        CHECK(L > 0.1f);

        // PlayAnim: unclamped StartTime, Rate=0 allowed, clears bForceRefpose when requested.
        w.set_bool(seq, "bForceRefposeWhenNotPlaying", true);
        write_int(comp, "bForceRefpose", 1);
        rt->play_anim(seq, false, 0.f, true, L + 2.f, true);
        CHECK(w.get_bool(seq, "bPlaying"));
        CHECK(!w.get_bool(seq, "bLooping"));
        CHECK_NEAR(w.get_float(seq, "Rate"), 0.f, 1e-6f);
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), L + 2.f, 1e-5f);
        CHECK_NEAR(w.get_float(seq, "PreviousTime"), L + 2.f, 1e-5f);
        CHECK_EQ(read_int(comp, "bForceRefpose"), 0);

        // Queries on zero rate & unclamped start.
        float out_f = -1.f;
        call_native(vm, seq, "GetNormalizedPosition", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { out_f = get_field<float>(fn, parms, "ReturnValue"); });
        CHECK_NEAR(out_f, 1.f, 1e-6f);
        call_native(vm, seq, "GetTimeLeft", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { out_f = get_field<float>(fn, parms, "ReturnValue"); });
        CHECK_NEAR(out_f, 0.f, 1e-6f);
        call_native(vm, seq, "GetAnimPlaybackLength", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { out_f = get_field<float>(fn, parms, "ReturnValue"); });
        CHECK_NEAR(out_f, 0.f, 1e-6f);

        // StopAnim preserves CurrentTime, PreviousTime, Rate, bLooping.
        call_native(vm, seq, "StopAnim", [](Function*, uint8_t*) {}, [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(seq, "bPlaying"));
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), L + 2.f, 1e-5f);
        CHECK_NEAR(w.get_float(seq, "PreviousTime"), L + 2.f, 1e-5f);

        // SetPosition: binary64 L + 0.0001 clamp (no loop wrap!), fire=false updates PreviousTime, fire=true does not.
        w.set_bool(seq, "bLooping", true);
        call_native(vm, seq, "SetPosition",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "NewTime", L + 1.f);
                bool_set(req_prop(fn, "bFireNotifies"), parms + req_prop(fn, "bFireNotifies")->offset, false);
            },
            [](Function*, const uint8_t*) {});
        const float expected_hi = float(double(L) + 0.0001);
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), expected_hi, 1e-6f);
        CHECK_NEAR(w.get_float(seq, "PreviousTime"), expected_hi, 1e-6f);

        call_native(vm, seq, "SetPosition",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "NewTime", 0.1f);
                bool_set(req_prop(fn, "bFireNotifies"), parms + req_prop(fn, "bFireNotifies")->offset, true);
            },
            [](Function*, const uint8_t*) {});
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), 0.1f, 1e-6f);
        CHECK_NEAR(w.get_float(seq, "PreviousTime"), expected_hi, 1e-6f);

        // Signed negative GetAnimPlaybackLength & positive GetTimeLeft on negative Rate.
        w.set_float(seq, "Rate", -2.f);
        w.set_float(comp, "GlobalAnimRateScale", 1.f);
        const float rs = q_run ? w.get_float(q_run, "RateScale") : 1.f;
        const float eff_rate = -2.f * (rs != 0.f ? rs : 1.f);
        call_native(vm, seq, "GetAnimPlaybackLength", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { out_f = get_field<float>(fn, parms, "ReturnValue"); });
        CHECK_NEAR(out_f, L / eff_rate, 1e-5f);
        CHECK(out_f < 0.f);
        call_native(vm, seq, "GetTimeLeft", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { out_f = get_field<float>(fn, parms, "ReturnValue"); });
        CHECK_NEAR(out_f, -(0.1f / eff_rate), 1e-5f);

        // AdvanceBy exact endpoint: raw == L stays at L with bPlaying == true; next tick ends & sets bForceRefpose.
        const float step_to_L = L / (rs != 0.f ? rs : 1.f);
        rt->play_anim(seq, false, 1.f, true, 0.f, true);
        rt->tick(step_to_L);
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), L, 1e-5f);
        CHECK(w.get_bool(seq, "bPlaying"));
        rt->tick(0.05f);
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), L, 1e-5f);
        CHECK(!w.get_bool(seq, "bPlaying"));
        CHECK_EQ(read_int(comp, "bForceRefpose"), 1);

        // AdvanceBy reverse exact 0 stays playing, next tick stops at 0.
        rt->play_anim(seq, false, -1.f, true, 0.2f, true);
        rt->tick(0.2f / (rs != 0.f ? rs : 1.f));
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), 0.f, 1e-5f);
        CHECK(w.get_bool(seq, "bPlaying"));
        rt->tick(0.05f);
        CHECK_NEAR(w.get_float(seq, "CurrentTime"), 0.f, 1e-5f);
        CHECK(!w.get_bool(seq, "bPlaying"));

        // A failed search must see a set added later, even without another
        // SetAnim or UpdateAnimations. Only the field layout can be cached.
        Property* sets_prop = w.prop_of(comp, "AnimSets");
        CHECK(sets_prop);
        if (!sets_prop) return;
        auto* sets = reinterpret_cast<ScriptArray*>(comp->props + sets_prop->offset);
        const int32_t count = sets->num;
        sets->num = 0;
        CHECK(!rt->set_anim(seq, names().make("RunFwd")));
        rt->play_anim(seq, true, 1.f, true, 0.f, true);
        rt->tick(0.03125f);
        CHECK(!w.get_object(seq, "AnimSeq"));
        CHECK_EQ(w.get_float(seq, "CurrentTime"), 0.f);
        sets->num = count;
        rt->tick(0.03125f);
        CHECK(w.get_object(seq, "AnimSeq") == q_run);
        CHECK_EQ(w.get_float(seq, "CurrentTime"), rs * 0.03125f);

        // Reusing an accumulator must not carry a contribution into an
        // empty frame or change any bone when the same clip returns.
        std::vector<BoneXform> running, empty, restored;
        CHECK(rt->component_bones(&running) && !running.empty());
        sets->num = 0;
        CHECK(!rt->set_anim(seq, names().make("RunFwd")));
        rt->tick(0.03125f);
        CHECK(rt->component_bones(&empty));
        sets->num = count;
        rt->play_anim(seq, true, 1.f, true, 0.f, true);
        rt->tick(0.03125f);
        CHECK(rt->component_bones(&restored));
        CHECK_EQ(empty.size(), running.size());
        CHECK_EQ(restored.size(), running.size());
        if (!running.empty() && empty.size() == running.size() && restored.size() == running.size()) {
            const size_t bytes = running.size() * sizeof(BoneXform);
            CHECK(std::memcmp(running.data(), empty.data(), bytes) != 0);
            CHECK(std::memcmp(running.data(), restored.data(), bytes) == 0);
        }
    }

    // 2. Slot (6-arg ABI, channel selection, bCauseActorAnimEnd clear, StopCustomAnim, missing-clip recovery)
    //    & BlendList SetActiveChild (invalid -> 0, negative BlendTimeToGo, bPlayActiveChild on reselect).
    {
        Object* comp = vm.new_object(comp_cls, nullptr, names().make("P1C_SlotComp"));
        Object* root = vm.new_object(tree_cls, comp, names().make("P1C_SlotTree"));
        Object* slot = vm.new_object(slot_cls, root, names().make("P1C_Slot"));
        Object* blist = vm.new_object(blist_cls, slot, names().make("P1C_BlendList"));
        Object* bl_seq0 = vm.new_object(seq_cls, blist, names().make("P1C_BLSeq0"));
        Object* bl_seq1 = vm.new_object(seq_cls, blist, names().make("P1C_BLSeq1"));
        Object* slot_c1 = vm.new_object(seq_cls, slot, names().make("P1C_SlotSeq1"));
        Object* slot_c2 = vm.new_object(seq_cls, slot, names().make("P1C_SlotSeq2"));
        w.set_object(comp, "Owner", pawn);
        w.set_object(comp, "SkeletalMesh", skel_mesh);
        w.set_object(comp, "AnimTreeTemplate", root);
        w.set_object(comp, "Animations", root);
        copy_anim_sets(comp, mesh1p);
        set_children(blist, {{bl_seq0, 1.f}, {bl_seq1, 0.f}});
        set_children(slot, {{blist, 1.f}, {slot_c1, 0.f}, {slot_c2, 0.f}});
        set_children(root, {{slot, 1.f}});

        AnimTreeRuntime* rt = animtree_runtime(w, comp);
        CHECK(rt && rt->valid());
        if (!rt || !rt->valid()) return;

        // BlendList SetActiveChild: invalid index normalizes to 0, negative BlendTimeToGo stored unscaled,
        // bPlayActiveChild replays even on reselection.
        w.set_bool(blist, "bPlayActiveChild", true);
        rt->set_anim(bl_seq0, names().make("Stand"));
        rt->play_anim(bl_seq0, true, 1.5f, true, 0.3f, true);
        call_native(vm, blist, "SetActiveChild",
            [&](Function* fn, uint8_t* parms) {
                put_field<int32_t>(fn, parms, "ChildIndex", 99);
                put_field<float>(fn, parms, "BlendTime", -0.25f);
            },
            [](Function*, const uint8_t*) {});
        CHECK_EQ(read_int(blist, "ActiveChildIndex"), 0);
        CHECK_NEAR(w.get_float(blist, "BlendTimeToGo"), -0.25f, 1e-6f);
        CHECK_NEAR(w.get_float(bl_seq0, "CurrentTime"), 0.f, 1e-6f);
        CHECK(w.get_bool(bl_seq0, "bPlaying"));
        CHECK(w.get_bool(bl_seq0, "bLooping"));
        CHECK_NEAR(w.get_float(bl_seq0, "Rate"), 1.5f, 1e-6f);

        // Slot PlayCustomAnim (v536 6-arg ABI): negative rate starts at L, returns negative length,
        // clears bCauseActorAnimEnd on ALL children from index 1.
        w.set_bool(slot_c1, "bCauseActorAnimEnd", true);
        w.set_bool(slot_c2, "bCauseActorAnimEnd", true);
        float len_ret = 0.f;
        call_native(vm, slot, "PlayCustomAnim",
            [&](Function* fn, uint8_t* parms) {
                put_field(fn, parms, "AnimName", names().make("RunFwd"));
                put_field<float>(fn, parms, "Rate", -1.f);
                put_field<float>(fn, parms, "BlendInTime", 0.2f);
                put_field<float>(fn, parms, "BlendOutTime", 0.1f);
                bool_set(req_prop(fn, "bLooping"), parms + req_prop(fn, "bLooping")->offset, false);
                bool_set(req_prop(fn, "bOverride"), parms + req_prop(fn, "bOverride")->offset, true);
            },
            [&](Function* fn, const uint8_t* parms) { len_ret = get_field<float>(fn, parms, "ReturnValue"); });
        CHECK(len_ret < 0.f);
        CHECK_EQ(read_int(slot, "CustomChildIndex"), 1);
        CHECK(w.get_bool(slot, "bIsPlayingCustomAnim"));
        CHECK(!w.get_bool(slot_c1, "bCauseActorAnimEnd"));
        CHECK(!w.get_bool(slot_c2, "bCauseActorAnimEnd"));
        CHECK(w.get_float(slot_c1, "CurrentTime") > 0.1f);

        // GetCustomAnimNodeSeq reads CustomChildIndex even after StopCustomAnim.
        const float time_before_stop = w.get_float(slot_c1, "CurrentTime");
        call_native(vm, slot, "StopCustomAnim",
            [&](Function* fn, uint8_t* parms) { put_field<float>(fn, parms, "BlendOutTime", 0.2f); },
            [](Function*, const uint8_t*) {});
        CHECK(!w.get_bool(slot, "bIsPlayingCustomAnim"));
        CHECK_EQ(read_int(slot, "CustomChildIndex"), 1);
        CHECK_NEAR(w.get_float(slot_c1, "CurrentTime"), time_before_stop, 1e-6f);
        CHECK(w.get_bool(slot_c1, "bPlaying"));
        Object* got_seq = nullptr;
        call_native(vm, slot, "GetCustomAnimNodeSeq", [](Function*, uint8_t*) {},
            [&](Function* fn, const uint8_t* parms) { got_seq = get_field<Object*>(fn, parms, "ReturnValue"); });
        CHECK(got_seq == slot_c1);

        // Missing clip recovery during Slot::TickAnim immediately clears bIsPlayingCustomAnim and targets 0.
        rt->play_custom_anim(slot, names().make("RunFwd"), 1.f, 0.f, 0.1f, false, true, 0.f);
        CHECK(w.get_bool(slot, "bIsPlayingCustomAnim"));
        rt->set_anim(slot_c1, names().make("MissingClipRecoveryP1C"));
        rt->tick(0.033f);
        CHECK(!w.get_bool(slot, "bIsPlayingCustomAnim"));
        CHECK_EQ(read_int(slot, "TargetChildIndex"), 0);
    }

    // 3. TickAnimNodes (additive 2-parent accumulation, 1e-5 boundary, just-lost final tick,
    //    bSkipTickWhenZeroWeight=false, bPauseAnims + bTickDuringPausedAnims) & UpdateAnimations & TdAnimNodeSequence.
    {
        Object* comp = vm.new_object(comp_cls, nullptr, names().make("P1C_GraphComp"));
        Object* root = vm.new_object(tree_cls, comp, names().make("P1C_GraphTree"));
        Object* pA = vm.new_object(blist_cls, root, names().make("P1C_ParentA"));
        Object* pB = vm.new_object(blist_cls, root, names().make("P1C_ParentB"));
        Object* shared = vm.new_object(seq_cls, root, names().make("P1C_Shared"));
        Object* zero_tick = vm.new_object(seq_cls, root, names().make("P1C_ZeroTick"));
        Object* skip_zero = vm.new_object(seq_cls, root, names().make("P1C_SkipZero"));
        Object* td_seq = vm.new_object(tdseq_cls, root, names().make("P1C_TdSeq"));
        w.set_object(comp, "Owner", pawn);
        w.set_object(comp, "SkeletalMesh", skel_mesh);
        w.set_object(comp, "AnimTreeTemplate", root);
        w.set_object(comp, "Animations", root);
        copy_anim_sets(comp, mesh1p);
        set_children(pA, {{shared, 0.6f}, {zero_tick, 0.f}, {skip_zero, 0.f}});
        set_children(pB, {{shared, 0.7f}, {td_seq, 1.f}});
        set_children(root, {{pA, 1.f}, {pB, 1.f}});

        AnimTreeRuntime* rt = animtree_runtime(w, comp);
        CHECK(rt && rt->valid());
        if (!rt || !rt->valid()) return;

        rt->set_anim(shared, names().make("Stand"));
        rt->play_anim(shared, true, 1.f, true, 0.f, true);
        rt->set_anim(zero_tick, names().make("Stand"));
        rt->play_anim(zero_tick, true, 1.f, true, 0.f, true);
        w.set_bool(zero_tick, "bSkipTickWhenZeroWeight", false);
        rt->set_anim(skip_zero, names().make("Stand"));
        rt->play_anim(skip_zero, true, 1.f, true, 0.f, true);
        w.set_bool(skip_zero, "bSkipTickWhenZeroWeight", true);

        // Shared class bindings must read each instance's live flags. Even
        // skipped nodes publish weight and clear the one-frame relevance bit.
        w.set_float(skip_zero, "NodeTotalWeight", 0.75f);
        w.set_bool(skip_zero, "bJustBecameRelevant", true);
        write_int(skip_zero, "NodeTickTag", -7);

        // Two-parent additive weight: 0.6 + 0.7 = 1.3 -> clamped to 1.0f; zero_tick advances at w=0, skip_zero does not.
        rt->tick(0.05f);
        CHECK_NEAR(w.get_float(shared, "NodeTotalWeight"), 1.f, 1e-6f);
        CHECK(w.get_bool(shared, "bRelevant"));
        CHECK(w.get_bool(shared, "bJustBecameRelevant"));
        CHECK(w.get_float(zero_tick, "CurrentTime") > 0.04f);
        CHECK_NEAR(w.get_float(skip_zero, "CurrentTime"), 0.f, 1e-6f);

        CHECK_EQ(w.get_float(skip_zero, "NodeTotalWeight"), 0.f);
        CHECK(!w.get_bool(skip_zero, "bJustBecameRelevant"));
        CHECK(w.get_bool(skip_zero, "bSkipTickWhenZeroWeight"));
        CHECK_EQ(read_int(skip_zero, "NodeTickTag"), -7);
        const int first_tag = read_int(comp, "TickTag");
        CHECK_EQ(read_int(shared, "NodeTickTag"), first_tag);
        CHECK_EQ(read_int(zero_tick, "NodeTickTag"), first_tag);

        // Just-lost node gets ONE final tick even with bSkipTickWhenZeroWeight == true!
        w.set_bool(shared, "bSkipTickWhenZeroWeight", true);
        rt->set_active_child(pA, 1, 0.f);  // drop shared from pA
        rt->set_active_child(pB, 1, 0.f);  // drop shared from pB -> W == 0
        const float t_before_loss = w.get_float(shared, "CurrentTime");
        rt->tick(0.05f);  // loses relevance -> still gets 1 final tick!
        CHECK(!w.get_bool(shared, "bRelevant"));
        CHECK(!w.get_bool(shared, "bJustBecameRelevant"));
        CHECK_EQ(read_int(comp, "TickTag"), first_tag + 1);
        CHECK_EQ(read_int(shared, "NodeTickTag"), first_tag + 1);
        const float t_after_loss = w.get_float(shared, "CurrentTime");
        CHECK(t_after_loss > t_before_loss + 0.04f);
        rt->tick(0.05f);  // already irrelevant + bSkipTickWhenZeroWeight -> does NOT tick!
        CHECK_NEAR(w.get_float(shared, "CurrentTime"), t_after_loss, 1e-6f);

        CHECK_EQ(read_int(shared, "NodeTickTag"), first_tag + 1);
        CHECK_EQ(read_int(comp, "TickTag"), first_tag + 2);

        // Change flags and clocks after binding, without rebuilding the graph.
        w.set_bool(skip_zero, "bSkipTickWhenZeroWeight", false);
        w.set_float(skip_zero, "CurrentTime", 0.125f);
        w.set_float(skip_zero, "Rate", 2.f);
        w.set_float(comp, "GlobalAnimRateScale", 0.5f);
        rt->tick(0.0625f);
        CHECK_EQ(w.get_float(skip_zero, "PreviousTime"), 0.125f);
        CHECK_EQ(w.get_float(skip_zero, "CurrentTime"), 0.1875f);
        CHECK_EQ(read_int(skip_zero, "NodeTickTag"), first_tag + 3);
        CHECK_EQ(read_int(shared, "NodeTickTag"), first_tag + 1);
        w.set_float(comp, "GlobalAnimRateScale", 1.f);

        // bPauseAnims + bTickDuringPausedAnims opt-in.
        w.set_bool(comp, "bPauseAnims", true);
        w.set_bool(zero_tick, "bTickDuringPausedAnims", true);
        const float zt0 = w.get_float(zero_tick, "CurrentTime");
        const float td0 = w.get_float(td_seq, "CurrentTime");
        // The lock thresholds are in seconds. RunFwd loops at 2/3 s, before the unlock.
        rt->set_anim(td_seq, names().make("Stand"));
        Object* stand = w.get_object(td_seq, "AnimSeq");
        CHECK(stand && w.get_float(stand, "SequenceLength") > 0.98f);
        rt->play_anim(td_seq, true, 1.f, true, td0, true);
        rt->tick(0.05f);
        CHECK(w.get_float(zero_tick, "CurrentTime") > zt0 + 0.04f);
        CHECK_EQ(read_int(zero_tick, "NodeTickTag"), first_tag + 4);
        CHECK_EQ(read_int(skip_zero, "NodeTickTag"), first_tag + 3);
        CHECK_EQ(w.get_float(skip_zero, "CurrentTime"), 0.1875f);
        CHECK_NEAR(w.get_float(td_seq, "CurrentTime"), td0, 1e-6f);
        w.set_bool(comp, "bPauseAnims", false);

        // TdAnimNodeSequence: ScalePlayRateBySpeed, bSnapToKeyFrames, bForceFullPlayback (0.05 / 0.95).
        const Vec3 saved_vel = w.get_vec(pawn, "Velocity");
        const bool saved_fwd = w.get_bool(pawn, "bGoingForward");
        const uint8_t saved_lock = w.get_byte(pawn, "AnimLockRefCount");
        w.set_vec(pawn, "Velocity", {300.f, 0.f, 0.f});
        w.set_bool(pawn, "bGoingForward", true);
        w.set_byte(pawn, "AnimLockRefCount", 0);
        w.set_bool(td_seq, "ScalePlayRateBySpeed", true);
        w.set_byte(td_seq, "ScalePlayRateType", 4);
        w.set_float(td_seq, "BaseSpeed", 150.f);
        w.set_float(td_seq, "ScaleByValue", 1.f);
        w.set_float(td_seq, "RateMin", 0.1f);
        w.set_float(td_seq, "RateMax", 3.f);
        w.set_bool(td_seq, "bSnapToKeyFrames", true);
        w.set_bool(td_seq, "bForceFullPlayback", true);
        w.set_float(td_seq, "AccualCurrentTime", 0.f);
        rt->play_anim(td_seq, true, 1.f, true, 0.f, true);
        rt->tick(0.04f);  // rate = 300/150 = 2.0, cur = 0.08 > 0.05 -> locks! snapped = floor(0.08/(1/30))*(1/30) = 2/30
        CHECK_NEAR(w.get_float(td_seq, "Rate"), 2.f, 1e-4f);
        CHECK_EQ(w.get_byte(pawn, "AnimLockRefCount"), 1);
        CHECK(w.get_bool(td_seq, "bHasLockedAnimation"));
        CHECK_NEAR(w.get_float(td_seq, "AccualCurrentTime"), 0.08f, 1e-4f);
        CHECK_NEAR(w.get_float(td_seq, "CurrentTime"), 2.f * 0.03333333507180214f, 1e-5f);
        w.set_float(td_seq, "AccualCurrentTime", 0.94f);
        rt->tick(0.02f);  // cur = 0.94 + 0.04 = 0.98 > 0.95 -> unlocks!
        CHECK_NEAR(w.get_float(td_seq, "PreviousTime"), 0.94f, 1e-5f);
        CHECK_NEAR(w.get_float(td_seq, "AccualCurrentTime"), 0.98f, 1e-5f);
        CHECK_EQ(w.get_byte(pawn, "AnimLockRefCount"), 0);
        CHECK(!w.get_bool(td_seq, "bHasLockedAnimation"));

        // UpdateAnimations: TdAnimNodeSequence skips when W > 0 && !bUpdateSequenceOnAnimSetsUpdated,
        // rebinds when bUpdateSequenceOnAnimSetsUpdated == true.
        w.set_bool(td_seq, "bUpdateSequenceOnAnimSetsUpdated", false);
        w.set_name(td_seq, "AnimSeqName", names().make("RunFwd"));
        call_native(vm, comp, "UpdateAnimations", [](Function*, uint8_t*) {}, [](Function*, const uint8_t*) {});
        CHECK(w.get_object(td_seq, "AnimSeq") == stand);
        w.set_bool(td_seq, "bUpdateSequenceOnAnimSetsUpdated", true);
        call_native(vm, comp, "UpdateAnimations", [](Function*, uint8_t*) {}, [](Function*, const uint8_t*) {});
        CHECK(w.get_object(td_seq, "AnimSeq") && w.get_name(w.get_object(td_seq, "AnimSeq"), "SequenceName") == names().make("RunFwd"));

        // A clip that the walk passes over comes back in the tick that gives it weight.
        const int idle_tag = read_int(shared, "NodeTickTag");
        rt->tick(0.01f);
        CHECK(!w.get_bool(shared, "bRelevant"));
        CHECK_EQ(read_int(shared, "NodeTickTag"), idle_tag);
        rt->set_active_child(pA, 0, 0.f);
        rt->tick(0.05f);
        CHECK(w.get_bool(shared, "bRelevant") && w.get_bool(shared, "bJustBecameRelevant"));
        CHECK_EQ(w.get_float(shared, "NodeTotalWeight"), 1.f);
        CHECK_EQ(read_int(shared, "NodeTickTag"), read_int(comp, "TickTag"));
        rt->tick(0.05f);
        CHECK(w.get_bool(shared, "bRelevant") && !w.get_bool(shared, "bJustBecameRelevant"));
        // It fades through two weights too small to count, then to 0, and has to hear of each.
        rt->set_active_child(pA, 1, 0.5f);
        rt->tick(0.5f - 4e-6f);
        CHECK(!w.get_bool(shared, "bRelevant"));
        rt->tick(2e-6f);
        CHECK(w.get_float(shared, "NodeTotalWeight") > 0.f && w.get_float(shared, "NodeTotalWeight") < 1e-5f);
        rt->tick(0.05f);
        CHECK_EQ(w.get_float(shared, "NodeTotalWeight"), 0.f);

        // A fading slot can reach zero weight before OnAnimEnd. The Td script
        // consumes this flag in OnCeaseRelevant even while the clip is playing.
        w.set_bool(td_seq, "bCauseActorCeaseRelevant", true);
        rt->set_active_child(pB, 0, 0.f);
        rt->tick(0.01f);
        CHECK(!w.get_bool(td_seq, "bRelevant"));
        CHECK(w.get_bool(td_seq, "bPlaying"));
        CHECK(!w.get_bool(td_seq, "bCauseActorCeaseRelevant"));

        w.set_vec(pawn, "Velocity", saved_vel);
        w.set_bool(pawn, "bGoingForward", saved_fwd);
        w.set_byte(pawn, "AnimLockRefCount", saved_lock);
    }

    // 4. GetBoneMatrix (identity fallback, ParentAnimComponent + ParentBoneMap remap + child LocalToWorld)
    //    & GetBoneLocation (Space == 1 component, Space != 1 world, missing bone returns zero without fail).
    {
        Object* child_comp = vm.new_object(comp_cls, pawn, names().make("P1C_ChildBoneComp"));
        w.set_object(child_comp, "Owner", pawn);
        w.set_object(child_comp, "SkeletalMesh", skel_mesh);
        w.set_object(child_comp, "ParentAnimComponent", mesh1p);
        w.set_vec(child_comp, "Translation", {100.f, 200.f, 300.f});

        AnimTreeRuntime* prt = animtree_runtime(w, mesh1p);
        CHECK(prt && prt->valid());
        int eye_idx = -1;
        CHECK(prt && prt->find_bone_index(names().make("EyeJoint"), &eye_idx) && eye_idx >= 0);
        if (!prt || eye_idx < 0) return;
        // Startup binds the skeleton. The first animation tick populates SpaceBases.
        prt->tick(1.f / 30.f);
        std::vector<BoneXform> pose;
        CHECK(prt->component_bones(&pose) && size_t(eye_idx) < pose.size());
        if (size_t(eye_idx) >= pose.size()) return;

        // Map child bone index 0 -> parent's eye_idx.
        Property* p_map = w.prop_of(child_comp, "ParentBoneMap");
        CHECK(p_map != nullptr);
        if (p_map) {
            auto* map_arr = reinterpret_cast<ScriptArray*>(child_comp->props + p_map->offset);
            array_resize(*map_arr, 1, sizeof(int32_t));
            std::memcpy(map_arr->data, &eye_idx, sizeof(int32_t));
        }

        // Invalid index returns exact identity matrix (not zero-filled).
        Mat4 bad_m{};
        call_native(vm, child_comp, "GetBoneMatrix",
            [&](Function* fn, uint8_t* parms) { put_field<int32_t>(fn, parms, "BoneIndex", 9999); },
            [&](Function* fn, const uint8_t* parms) { bad_m = get_field<Mat4>(fn, parms, "ReturnValue"); });
        CHECK_NEAR(bad_m.m[0], 1.f, 1e-6f);
        CHECK_NEAR(bad_m.m[5], 1.f, 1e-6f);
        CHECK_NEAR(bad_m.m[10], 1.f, 1e-6f);
        CHECK_NEAR(bad_m.m[15], 1.f, 1e-6f);
        CHECK_NEAR(bad_m.m[12], 0.f, 1e-6f);

        // Remapped child bone 0 uses parent SpaceBases[eye_idx] * child LocalToWorld (shifted by child Translation).
        Mat4 parent_m{}, child_m{};
        call_native(vm, mesh1p, "GetBoneMatrix",
            [&](Function* fn, uint8_t* parms) { put_field<int32_t>(fn, parms, "BoneIndex", eye_idx); },
            [&](Function* fn, const uint8_t* parms) { parent_m = get_field<Mat4>(fn, parms, "ReturnValue"); });
        call_native(vm, child_comp, "GetBoneMatrix",
            [&](Function* fn, uint8_t* parms) { put_field<int32_t>(fn, parms, "BoneIndex", 0); },
            [&](Function* fn, const uint8_t* parms) { child_m = get_field<Mat4>(fn, parms, "ReturnValue"); });
        const float dx = child_m.m[12] - parent_m.m[12];
        const float dy = child_m.m[13] - parent_m.m[13];
        const float dz = child_m.m[14] - parent_m.m[14];
        CHECK_NEAR(std::sqrt(dx * dx + dy * dy + dz * dz), std::sqrt(100.f * 100.f + 200.f * 200.f + 300.f * 300.f), 1.f);

        // GetBoneLocation: Space == 0 and Space == 2 both return world translation; Space == 1 returns local;
        // missing bone returns (0,0,0) with no error.
        auto bone_loc = [&](Object* c, Name b, int sp) {
            Vec3 out{};
            call_native(vm, c, "GetBoneLocation",
                [&](Function* fn, uint8_t* parms) {
                    put_field(fn, parms, "BoneName", b);
                    put_field<int32_t>(fn, parms, "Space", sp);
                },
                [&](Function* fn, const uint8_t* parms) { out = get_field<Vec3>(fn, parms, "ReturnValue"); });
            return out;
        };
        const Vec3 loc0 = bone_loc(mesh1p, names().make("EyeJoint"), 0);
        const Vec3 loc1 = bone_loc(mesh1p, names().make("EyeJoint"), 1);
        const Vec3 loc2 = bone_loc(mesh1p, names().make("EyeJoint"), 2);
        const Vec3 loc_bad = bone_loc(mesh1p, names().make("NoSuchBoneP1C"), 0);
        CHECK_NEAR(loc0.x, parent_m.m[12], 1e-4f);
        CHECK_NEAR(loc0.y, parent_m.m[13], 1e-4f);
        CHECK_NEAR(loc0.z, parent_m.m[14], 1e-4f);
        CHECK_NEAR(loc2.x, loc0.x, 1e-4f);
        CHECK_NEAR(loc2.y, loc0.y, 1e-4f);
        CHECK_NEAR(loc2.z, loc0.z, 1e-4f);
        CHECK_NEAR(loc1.x, pose[size_t(eye_idx)].pos.x, 1e-4f);
        CHECK_NEAR(loc1.y, pose[size_t(eye_idx)].pos.y, 1e-4f);
        CHECK_NEAR(loc1.z, pose[size_t(eye_idx)].pos.z, 1e-4f);
        CHECK(std::fabs(loc1.x - loc0.x) > 1.f || std::fabs(loc1.y - loc0.y) > 1.f || std::fabs(loc1.z - loc0.z) > 1.f);
        CHECK_NEAR(loc_bad.x, 0.f, 1e-6f);
        CHECK_NEAR(loc_bad.y, 0.f, 1e-6f);
        CHECK_NEAR(loc_bad.z, 0.f, 1e-6f);
    }

    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

namespace {

// A fresh runtime per case owns these script functions. Replace only the
// event bodies under test so we can record self and mutate the live frame.
struct MoveEvents {
    static thread_local MoveEvents* active;
    std::vector<std::pair<Object*, std::string>> log;
    std::function<void(Object*, Function*, uint8_t*)> handler;
    MoveEvents() { active = this; }
    ~MoveEvents() { active = nullptr; }
    void watch(World& w, Object* receiver, const char* event) {
        auto* fn = w.vm().find_function(receiver, names().make(event));
        if (!fn) throw std::runtime_error(std::string("missing callback ") + event);
        fn->func_flags |= FUNC_Native;
        fn->native_owner = &w.vm();
        fn->native_fn = [](Vm&, Frame& f, Object* self, uint8_t*) {
            auto* called = static_cast<Function*>(f.node);
            active->log.emplace_back(self, names().str(called->name));
            if (active->handler) active->handler(self, called, f.locals);
        };
    }
    bool saw(size_t index, Object* self, const char* event) const {
        return index < log.size() && log[index].first == self && log[index].second == event;
    }
};
thread_local MoveEvents* MoveEvents::active = nullptr;

void disable_checks(World& w, Object* m) {
    for (auto flag : {"bCheckForWallClimb", "bCheckForGrab", "bCheckForVaultOver",
                      "bCheckExitToFalling", "bCheckExitToUncontrolledFalling", "bCheckForSoftLanding"})
        w.set_bool(m, flag, false);
}

void queue_hand(ScriptedCollisionWorld& mock, float y, bool top = true,
                Vec3 normal = {-1,0,0}, Vec3 up = {0,0,1}, Object* actor = nullptr) {
    mock.push_miss();
    SweepHit face{};
    face.time = .5f;
    face.normal = normal;
    face.location = {20,y,50};
    mock.push_hit(face);
    if (!top) mock.push_miss();
    else {
        face.location.z = 60;
        face.actor = actor;
        face.normal = up;
        mock.push_hit(face);
    }
}
}  // namespace

TEST(me_parkour_phase2a_component_contacts) {
    // The full Plant probe is 2 * TdPhysicsMove.HandPlantExtentCheckHeight.
    // Geometric t=.5, with a different pullback for each LineCheck family.
    const Vec3 from{0, 0, 80}, to{0, 0, -80};
    auto contact = [&](CollisionSource source, Vec3 extent, float time, float z) {
        SweepHit hit{};
        hit.source = source;
        hit.time = .5f;
        me_trace::component_contact(hit, from, to, extent);
        CHECK_NEAR(hit.time, time, 1.e-6f);
        CHECK_NEAR(hit.location.z, z, .0001f);
    };
    contact(CollisionSource::Brush, {}, .49375f, 1.f);
    contact(CollisionSource::Convex, {}, .49375f, 1.f);
    contact(CollisionSource::StaticMesh, {}, .475f, 4.f);
    contact(CollisionSource::Bsp, {}, .496875f, .5f);  // 0x00f0c610
    contact(CollisionSource::Bsp, {5, 5, 1}, .49375f, 1.f);
}

TEST(me_parkour_phase2a_precise_dispatch_timers) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    auto* c = game.player_controller;
    auto move = [&](int i) { return apt::property(p, "Moves").element(i).object(); };
    auto* m = move(1);
    disable_checks(w, m);
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    MoveEvents events;
    for (auto event : {"ReachedPreciseLocation", "ReachedPreciseRotation", "ReachedPreciseLocationAndRotation",
                       "FailedToReachPreciseLocation", "OnMoveTimer"}) events.watch(w, m, event);
    events.watch(w, p, "UpdateSlideEffect");
    events.watch(w, p, "SetMove");
    w.set_byte(p, "MovementState", 1);
    w.set_byte(p, "Physics", PHYS_Walking);
    w.set_vec(p, "Location", {});
    const float nan = std::numeric_limits<float>::quiet_NaN();
    auto aim = [&](uint8_t mode, Vec3 goal, float speed = 80.f) {
        events.log.clear();
        w.set_bool(m, "bUsePreciseLocation", true);
        w.set_byte(m, "PreciseLocationInterpMode", mode);
        w.set_vec(m, "PreciseLocation", goal);
        w.set_float(m, "PreciseLocationSpeed", speed);
        w.set_vec(p, "Velocity", {1,2,-100});
        w.set_vec(p, "Acceleration", {3,4,5});
        me_tick_player_move(w, p, .125f);
        return w.get_vec(p, "Velocity");
    };
    for (int mode = 0; mode <= 5; ++mode) {
        for (float x : {std::nextafter(2.f, 0.f), 2.f, std::nextafter(2.f, 3.f), nan}) {
            const auto v = aim(mode, {x,0,mode == 1 ? 500.f : 0.f});
            if (!(x > 2.f)) {
                CHECK(events.saw(0, m, "ReachedPreciseLocation"));
                CHECK(events.saw(1, m, "ReachedPreciseLocationAndRotation"));
                CHECK_EQ(v.z, -100.f);
            } else {
                CHECK(events.log.empty());
                CHECK_EQ(w.get_bool(m, "bUsePreciseLocation"), true);
                if (mode == 5) CHECK_EQ(v.x, 1.f);
            }
        }
    }
    CHECK_NEAR(aim(0, {30,0,40}).z, 64.f, .001f);
    CHECK_NEAR(aim(1, {30,0,40}).x, 80.f, .001f);
    CHECK_EQ(aim(1, {30,0,40}, 0).x, 0.f);
    CHECK_EQ(aim(2, {0,0,100}).z, 640.f);
    CHECK_EQ(aim(2, {20,0,10}).z, 80.f);
    CHECK_EQ(aim(2, {20,0,-10}).z, -40.f);
    const float g = std::fabs(me_pawn_gravity_z(w, p));
    CHECK_NEAR(aim(3, {20,0,10}).z, 40.f+.125f*g, .001f);
    CHECK_NEAR(aim(3, {0,0,10}).z, std::min(80.f, 2.f*std::sqrt(10.f*g)), .001f);
    CHECK_EQ(aim(3, {0,0,-10}).z, -80.f);
    CHECK_EQ(aim(2, {.00009f,0,10}).x, 0.f);
    CHECK(aim(2, {.00011f,0,10}).x > 0);
    CHECK_EQ(aim(2, {1,0,10}).x, 8.f);
    mock.calls.clear();
    CHECK_EQ(aim(4, {10,0,-4}).z, -100.f);
    CHECK(mock.calls.empty());
    CHECK_NEAR(aim(4, {5,0,-4}).z, -32.f+.125f*g, .001f);
    CHECK_EQ(mock.calls.size(), size_t(1));
    if (!mock.calls.empty()) {
        CHECK_EQ(mock.calls.back().mask, 0x26ceu);
        CHECK_EQ(mock.calls.back().end.z, -4.f);
        CHECK_EQ(mock.calls.back().extent.x, 30.f);
    }
    mock.push_hit({});
    CHECK_NEAR(aim(4, {5,0,-4}).x, 40.f, .001f);
    CHECK_EQ(w.get_vec(p, "Acceleration").z, 5.f);
    CHECK(events.saw(0, m, "FailedToReachPreciseLocation"));
    CHECK(!w.get_bool(m, "bUsePreciseLocation"));
    aim(4, {5,0,4});
    CHECK(events.saw(0, m, "FailedToReachPreciseLocation"));

    w.set_rot(p, "Rotation", {5,32760,7});
    w.set_rot(p, "DesiredRotation", {8,9,10});
    w.set_rot(c, "Rotation", {0,32760,0});
    w.set_bool(m, "bUsePreciseRotation", true);
    w.set_bool(m, "bDisableControllerFacingPawnYawRotation", false);
    w.set_float(m, "PreciseRotationInterpolationTime", .25f);
    w.set_rot(m, "PreciseRotation", {0,-32760,0});
    aim(0, {});
    CHECK_EQ(w.get_rot(p, "Rotation").yaw, -32768);
    CHECK_EQ(w.get_rot(c, "Rotation").yaw, -32768);
    CHECK_EQ(w.get_rot(p, "DesiredRotation").pitch, 8);
    CHECK_EQ(w.get_rot(p, "DesiredRotation").roll, 10);
    CHECK(w.get_bool(m, "bDelayRotationAndLocationCallback"));
    w.set_bool(m, "bDisableControllerFacingPawnYawRotation", true);
    w.set_float(m, "PreciseRotationInterpolationTime", nan);
    me_tick_player_move(w, p, .125f);
    CHECK_EQ(w.get_rot(c, "Rotation").yaw, -32768);
    CHECK_EQ(w.get_rot(p, "DesiredRotation").yaw, -32760);
    CHECK(events.saw(1, m, "ReachedPreciseRotation"));
    CHECK(events.saw(2, m, "ReachedPreciseLocationAndRotation"));
    w.set_bool(m, "bUsePreciseRotation", true);
    aim(0, {});
    CHECK_EQ(events.log.size(), size_t(4));
    CHECK(events.saw(1, m, "ReachedPreciseLocationAndRotation"));
    CHECK(events.saw(3, m, "ReachedPreciseLocationAndRotation"));
    events.handler = [&](Object* self, Function* fn, uint8_t*) {
        if (fn->name == names().make("ReachedPreciseLocation")) {
            w.set_bool(self, "bUsePreciseLocation", true);
            w.set_bool(self, "bUsePreciseRotation", true);
            w.set_byte(p, "MovementState", 20);
        }
    };
    aim(0, {});
    CHECK(w.get_bool(m, "bDelayRotationAndLocationCallback"));
    CHECK(w.get_bool(m, "bUsePreciseLocation") && w.get_bool(m, "bUsePreciseRotation"));
    events.log.clear();
    w.set_byte(p, "MovementState", 0);
    w.set_bool(p, "bIsPlayingSlideEffect", true);
    w.set_float(p, "SlideEffectUpdateTimer", .125f);
    me_tick_player_move(w, p, .125f);
    CHECK_EQ(w.get_float(p, "SlideEffectUpdateTimer"), 0.f);
    CHECK(events.log.empty());
    me_tick_player_move(w, p, .125f);
    CHECK(events.saw(0, p, "UpdateSlideEffect"));
    CHECK_EQ(w.get_float(p, "SlideEffectUpdateTimer"), .2f);

    w.set_byte(p, "MovementState", 1);
    w.set_float(m, "Timer", 1.f);
    events.log.clear();
    me_tick_pawn_special(w, p, nan);
    CHECK(std::isnan(w.get_float(m, "Timer")));
    CHECK(events.log.empty());
    events.handler = [&](Object* self, Function* fn, uint8_t* args) {
        if (self == m) {
            CHECK_EQ(w.get_float(self, "Timer"), 0.f);
            w.set_float(self, "MoveActiveTime", 5.f);
            w.set_float(self, "Timer", 7.f);
            w.set_byte(p, "MovementState", 20);
        } else if (self == p) {
            CHECK_EQ(get_field<uint8_t>(fn, args, "NewMove"), 38);
            CHECK(get_bool_field(fn, args, "bCheckCanDo"));
            w.set_byte(p, "MovementState", 38);
        }
    };
    w.set_float(m, "Timer", .01f);
    me_tick_pawn_special(w, p, .125f);
    CHECK(events.saw(0, m, "OnMoveTimer"));
    CHECK_EQ(w.get_float(m, "MoveActiveTime"), 5.125f);
    CHECK_EQ(w.get_float(m, "Timer"), 7.f);
    w.set_bool(p, "bUncontrolledSlide", true);
    w.set_float(move(38), "MoveActiveTime", 10.f);
    me_tick_pawn_special(w, p, .125f);
    CHECK(events.saw(1, p, "SetMove"));
    CHECK_EQ(w.get_float(move(38), "MoveActiveTime"), 10.125f);
}

TEST(me_parkour_phase2a_automatic_ledge_slots) {
    PcLedgeOrder order;  // a cast writes nothing, and 27,682 searches gave the same answer in both orders
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    auto move = [&](int i) { return apt::property(p, "Moves").element(i).object(); };
    auto* m = move(1);
    auto* into = move(14);
    auto* climb = move(6);
    auto* cyl = apt::property(p, "CylinderComponent").object();
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    MoveEvents events;
    events.watch(w, p, "SetMove");
    events.watch(w, m, "FoundReachableHandPlant");
    for (int i : {40,81,9}) events.watch(w, move(i), "OnCanDoMove");
    int chosen = -1;
    bool allow_run = false, change = false, clear_vault = false;
    events.handler = [&](Object* self, Function* fn, uint8_t* args) {
        if (fn->name == names().make("OnCanDoMove")) {
            bool_set(fn->return_prop, args+fn->return_prop->offset, self == move(40) && allow_run);
            if (self == move(81) && clear_vault) w.set_bool(m, "bCheckForVaultOver", false);
        } else if (self == p) {
            chosen = get_field<uint8_t>(fn, args, "NewMove");
            if (change) w.set_byte(p, "MovementState", chosen);
        } else {
            CHECK(self == m && !w.get_bool(p, "bFoundLedge"));
        }
    };
    disable_checks(w, m);
    w.set_bool(m, "bCheckForWallClimb", true);
    w.set_bool(m, "bCheckForGrab", true);
    w.set_bool(m, "bCheckForVaultOver", true);
    w.set_float(m, "MoveActiveTime", 1.f);
    w.set_float(m, "bDelayTimeCheckAutoMoves", 0.f);
    w.set_float(m, "HandPlantExtentCheckWidth", 10.f);
    w.set_float(m, "HandPlantExtentCheckHeight", 20.f);
    w.set_float(m, "HandPlantCheckDistance", 60.f);
    w.set_float(m, "HandPlantCheckHeight", 140.f);
    w.set_float(cyl, "CollisionHeight", 61.f);
    w.set_float(cyl, "CollisionRadius", 19.f);
    w.set_byte(p, "MovementState", 1);
    w.set_byte(p, "Physics", PHYS_Walking);
    w.set_vec(p, "Location", {});
    w.set_rot(p, "Rotation", {});
    w.set_vec(p, "Velocity", {200,0,-10});
    w.set_object(p, "MyWeapon", nullptr);
    w.set_byte(p, "MoveActionHint", 0);
    w.set_vec(into, "GrabDesiredLedgeOffset", {0,0,65});
    w.set_float(into, "IntoGrabMaxDistance", 100.f);
    w.set_float(into, "IntoGrabMaxAngle", 35.f);
    w.set_float(into, "IntoGrabMinInitialAlignSpeed", 0.f);
    auto tick = [&] {
        chosen = -1;
        events.log.clear();
        mock.calls.clear();
        w.set_bool(p, "bFoundLedge", false);
        me_tick_player_move(w, p, .125f);
        return apt::property(p, "MoveLedgeResult").as<int32_t>(PropKind::Int);
    };
    auto pair = [&](bool top = true) {
        queue_hand(mock, 25, top);
        queue_hand(mock, -25, top);
    };
    allow_run = true;
    w.set_byte(move(40), "NextMove", 75);
    tick();
    CHECK_EQ(chosen, 75);
    CHECK(mock.calls.empty());
    allow_run = false;
    CHECK_EQ(tick(), 0);
    CHECK_EQ(mock.calls.size(), size_t(6));
    if (mock.calls.size() == 6) {
        CHECK_EQ(mock.calls[0].mask, 0x24c6u);
        CHECK_EQ(mock.calls[1].mask, 0x24ceu);
        CHECK_EQ(mock.calls[0].extent.z, 1.f);
        CHECK_EQ(mock.calls[0].start.z, 31.f);
        CHECK_EQ(mock.calls[0].end.z, 69.f);
        CHECK_EQ(mock.calls[1].extent.z, 20.f);
        CHECK_EQ(mock.calls[1].extent.x, 5.f);
        CHECK_EQ(mock.calls[1].start.y, 25.f);
        CHECK_EQ(mock.calls[3].start.y, 55.f);
        CHECK_EQ(mock.calls[5].start.y, -5.f);
    }
    pair();
    CHECK_EQ(tick(), 2);
    CHECK(events.saw(0, move(40), "OnCanDoMove"));
    CHECK(events.saw(1, m, "FoundReachableHandPlant"));
    CHECK(events.saw(2, move(81), "OnCanDoMove"));
    CHECK(events.saw(3, move(9), "OnCanDoMove"));
    CHECK(events.saw(4, p, "SetMove"));
    CHECK_EQ(chosen, 14);
    CHECK(w.get_bool(p, "bFoundLedge"));
    CHECK_EQ(w.get_vec(p, "MoveLedgeLocation").y, 0.f);
    CHECK_EQ(mock.calls.size(), size_t(6));
    clear_vault = true;
    pair();
    tick();
    CHECK(events.saw(3, p, "SetMove"));
    CHECK_EQ(chosen, 14);
    w.set_rot(p, "Rotation", {16384,0,0});
    pair();
    tick();
    CHECK_EQ(chosen, -1);
    w.set_rot(p, "Rotation", {});
    w.set_float(p, "bIllegalLedgeTimer", 1.f);
    w.set_vec(p, "IllegalLedgeNormal", {-1,0,0});
    queue_hand(mock, 25);
    CHECK_EQ(tick(), 0);
    w.set_float(p, "bIllegalLedgeTimer", 0.f);
    w.set_bool(m, "bCheckForEdgeInVelDir", true);
    w.set_vec(p, "Velocity", {300,0,400});
    w.set_byte(p, "MoveActionHint", 3);
    w.set_float(climb, "WallClimbingMaxDistance2D", 100.f);
    w.set_float(climb, "WallClimbingVelocityStartLimit", 300.f);
    w.set_float(climb, "WallClimbingVerticalStartAngle", 35.f);
    w.set_float(climb, "MinWallHeight", 121.f);
    w.set_rot(game.player_controller, "Rotation", {});
    pair(false);
    CHECK_EQ(tick(), 1);
    CHECK_EQ(chosen, 6);
    CHECK_EQ(mock.calls.size(), size_t(6));
    if (mock.calls.size() == 6) CHECK_NEAR(mock.calls[1].end.z, 98.f, .001f);
    w.set_bool(m, "bCheckForEdgeInVelDir", false);
    SweepHit face{};
    face.time = .5f;
    face.normal = {-1,0,0};
    for (int deny = 0; deny < 3; ++deny) {
        face.actor = p;
        face.component = cyl;
        w.set_bool(p, "bExludeFootMoves", deny == 1);
        w.set_bool(cyl, "bDenyFootMoves", deny == 2);
        pair();
        mock.push_hit(face);
        CHECK_EQ(tick(), 2);
        CHECK_EQ(chosen, deny ? -1 : 6);
        CHECK_EQ(mock.calls.size(), size_t(7));
        if (mock.calls.size() == 7) {
            CHECK_EQ(mock.calls.back().mask, 0x224ceu);
            CHECK_EQ(mock.calls.back().extent.x, 0.f);
            CHECK_EQ(mock.calls.back().start.z, -3.f);
            CHECK_EQ(mock.calls.back().end.x, 27.f);
        }
    }
    w.set_bool(cyl, "bDenyFootMoves", false);
    w.set_vec(p, "Velocity", {200,0,-10});
    w.set_byte(p, "MovementState", 14);
    disable_checks(w, into);
    w.set_float(into, "MinGrabLedgeAdjustDistance", 5.f);
    w.set_vec(p, "MoveLocation", {5,0,0});
    w.set_vec(p, "MoveLedgeLocation", {10,0,60});
    pair();
    tick();
    CHECK_EQ(w.get_vec(p, "MoveLedgeLocation").x, 10.f);
    w.set_vec(p, "MoveLocation", {6,0,0});
    w.set_vec(p, "MoveNormal", {1,0,0});
    pair();
    tick();
    CHECK_EQ(w.get_vec(p, "MoveLedgeLocation").x, 10.f);
    w.set_vec(p, "MoveNormal", {-1,0,0});
    for (float y : {25.f,-25.f}) queue_hand(mock, y, true, {0,0,-1});
    tick();
    CHECK_EQ(w.get_vec(p, "MoveLocation").z, -5.f);
    CHECK_EQ(w.get_vec(p, "MoveLocation").x, w.get_vec(p, "MoveLedgeLocation").x);

    // 011F9BA0 tests the old lip, even though Plant has already supplied
    // different local output. Use a real cooked, diagonal movement volume.
    auto* zip = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdZiplineVolume_0");
    if (!zip) throw std::runtime_error("missing SP00 movement volume");
    const auto points = apt::property(zip, "SplineLocations").array();
    if (points.num < 6) throw std::runtime_error("short SP00 zipline");
    const Vec3 at = static_cast<const Vec3*>(points.data)[5];
    CHECK(volume_contains_point(w, zip, at));
    w.set_vec(p, "Location", {at.x-10,at.y,at.z-60});
    w.set_vec(p, "MoveNormal", {-1,0,0});
    w.set_vec(p, "MoveLedgeLocation", at);
    w.set_vec(p, "MoveLedgeNormal", {0,0,1});
    pair();
    tick();
    CHECK_EQ(w.get_vec(p, "MoveLedgeLocation").x, at.x);
    w.set_vec(p, "Location", {});

    // Back-facing view rejects positive pawn speed. A hand exclusion on
    // the first top contact skips the second hand and tries both offsets.
    w.set_byte(p, "MovementState", 1);
    w.set_vec(p, "Velocity", {300,0,10});
    w.set_rot(game.player_controller, "Rotation", {0,32768,0});
    pair(false);
    CHECK_EQ(tick(), 1);
    CHECK_EQ(chosen, -1);
    w.set_bool(p, "bExludeHandMoves", true);
    queue_hand(mock, 25, true, {-1,0,0}, {0,0,1}, p);
    CHECK_EQ(tick(), 0);
    CHECK_EQ(mock.calls.size(), size_t(7));
    w.set_bool(p, "bExludeHandMoves", false);

    // Non-falling +124 changes the state. Only the replacement gets pre.
    w.set_byte(p, "MovementState", 1);
    w.set_byte(move(40), "NextMove", 2);
    allow_run = change = true;
    disable_checks(w, move(2));
    w.set_float(move(2), "AirTime", 1.f);
    tick();
    CHECK_EQ(w.get_float(move(2), "AirTime"), 1.125f);
    CHECK(w.event_errors().empty());
}

TEST(me_parkour_phase2a_grab_and_slide) {
    PcLedgeOrder order;  // a cast writes nothing, and 27,682 searches gave the same answer in both orders
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    auto* grab = apt::property(p, "Moves").element(3).object();
    auto* slide = apt::property(p, "Moves").element(16).object();
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    MoveEvents events;
    for (auto event : {"AbortShimmy", "UpdateGrabType", "CanShimmyAroundCorner", "StartShimmyAroundCorner"})
        events.watch(w, grab, event);
    events.watch(w, slide, "AbortMove");
    disable_checks(w, grab);
    w.set_byte(p, "Physics", PHYS_Walking);
    w.set_byte(p, "MovementState", 3);
    w.set_vec(p, "Location", {0,0,10});
    w.set_rot(p, "Rotation", {});
    w.set_vec(p, "MoveNormal", {-1,0,0});
    w.set_float(grab, "HandPlantExtentCheckWidth", 10);
    w.set_float(grab, "HangFreeZDistanceCheck", 80);
    w.set_float(grab, "DistanceToWallFromFeet", 77);
    w.set_byte(grab, "CurrentShimmyMove", 2);
    auto tick = [&] {
        mock.calls.clear();
        events.log.clear();
        me_tick_player_move(w, p, .125f);
    };
    tick();
    CHECK(mock.calls.empty());
    w.set_byte(grab, "CurrentShimmyMove", 3);
    w.set_float(grab, "ShimmyVelocity", 0);
    tick();
    CHECK_EQ(w.get_float(grab, "DistanceToWallFromFeet"), 77.f);
    CHECK_EQ(mock.calls.size(), size_t(4));
    if (mock.calls.size() >= 2) {
        CHECK_EQ(mock.calls[0].mask, 0x224ceu);
        CHECK_EQ(mock.calls[0].start.y, -25.f);
        CHECK_EQ(mock.calls[1].start.y, 25.f);
        CHECK_EQ(mock.calls[0].start.z, 20.f);
        CHECK_EQ(mock.calls[1].start.z, 20.f);
        CHECK_EQ(mock.calls[1].end.x, 62.f);
    }
    SweepHit foot{};
    foot.time = .5f;
    foot.location = {35,25,20};
    mock.push_miss();
    mock.push_hit(foot);
    queue_hand(mock, 25);
    queue_hand(mock, -25);
    w.set_vec(p, "MoveNormal", {-.98f,0,0});
    tick();
    CHECK_EQ(w.get_float(grab, "DistanceToWallFromFeet"), 5.f);
    CHECK_EQ(w.get_vec(p, "MoveLedgeLocation").z, 60.f);
    auto* node = runtime.vm->new_object(w.linker().find_class("Engine.AnimNodeSequence"), p,
                                        names().make("ShimmyWeight"));
    w.set_object(grab, "CustomAnimNode", node);
    w.set_float(node, "NodeTotalWeight", .5f);
    w.set_float(grab, "ShimmyTime", 0);
    w.set_float(grab, "ShimmyVelocity", -100);
    bool forced = false, timed = false;
    events.handler = [&](Object* self, Function* fn, uint8_t* args) {
        if (fn->name != names().make("AbortShimmy")) return;
        if (get_bool_field(fn, args, "bForceVelStop")) {
            forced = true;
            CHECK_EQ(w.get_float(self, "ShimmyVelocity"), 0.f);
            w.set_float(self, "ShimmyVelocity", -80);
        } else timed = true;
    };
    mock.push_hit(foot);
    tick();
    CHECK(forced && timed);
    CHECK_EQ(mock.calls.size(), size_t(3));
    CHECK_EQ(w.get_vec(p, "Location").y, 0.f);
    CHECK_EQ(w.get_vec(p, "Velocity").y, -40.f);
    CHECK_EQ(w.get_float(grab, "ShimmyTime"), -.125f);
    timed = forced = false;
    w.set_float(grab, "ShimmyVelocity", .0001f);
    w.set_float(node, "NodeTotalWeight", 0);
    mock.push_hit(foot);
    queue_hand(mock, 25);
    queue_hand(mock, -25);
    tick();
    CHECK(!forced && timed);
    CHECK_EQ(w.get_vec(p, "Velocity").y, 0.f);
    events.handler = [&](Object*, Function* fn, uint8_t* args) {
        if (fn->name == names().make("CanShimmyAroundCorner"))
            bool_set(fn->return_prop, args+fn->return_prop->offset, true);
    };
    put_field(grab->cls, grab->props, "TargetYaw", int32_t(65536));
    w.set_vec(grab, "TargetLocation", {30,40,50});
    w.set_float(grab, "HandPlantCheckDistance", 70);
    mock.push_hit(foot);
    mock.push_miss();
    mock.push_miss();
    queue_hand(mock, 25);
    queue_hand(mock, -25);
    tick();
    CHECK(events.saw(0, grab, "CanShimmyAroundCorner"));
    CHECK(events.saw(1, grab, "AbortShimmy"));
    CHECK(events.saw(2, grab, "StartShimmyAroundCorner"));
    if (mock.calls.size() >= 5) CHECK_EQ(mock.calls[4].end.x, 100.f);

    w.set_byte(p, "MovementState", 16);
    w.set_byte(p, "MoveActionHint", 4);
    w.set_object(p, "Controller", nullptr);
    tick();
    CHECK(mock.calls.empty() && events.log.empty());
    w.set_object(p, "Controller", game.player_controller);
    put_field(p->cls, p->props, "Health", int32_t(0));
    tick();
    CHECK(mock.calls.empty() && events.log.empty());
    put_field(p->cls, p->props, "Health", int32_t(100));
    auto* cls = w.linker().find_class("Engine.SkelControlSingleBone");
    auto* first = runtime.vm->new_object(cls, p, names().make("SlideFirst"));
    auto* third = runtime.vm->new_object(cls, p, names().make("SlideThird"));
    put_field(p->cls, p->props, "SwingControl1p", first);
    put_field(p->cls, p->props, "SwingControl3p", third);
    w.set_rot(p, "Rotation", {0,32760,0});
    w.set_rot(game.player_controller, "Rotation", {0,-32676,0});
    w.set_vec(p, "Floor", {1,0,0});
    events.handler = [&](Object* self, Function*, uint8_t*) {
        CHECK(self == slide);
        w.set_byte(p, "MoveActionHint", 2);
        w.set_vec(p, "Velocity", {300,0,400});
    };
    mock.push_hit(foot);
    tick();
    CHECK(events.saw(0, slide, "AbortMove"));
    CHECK_EQ(w.get_rot(p, "Rotation").yaw, 33012);
    CHECK_NEAR(w.get_vec(p, "Velocity").z, 240.f, .2f);
    CHECK_EQ(apt::property(slide, "SlideAngleTarget").as<int32_t>(PropKind::Int), 16384);
    CHECK_EQ(w.get_rot(first, "BoneRotation").roll, 20480);
    CHECK_EQ(w.get_rot(third, "BoneRotation").roll, 20480);
    CHECK(!w.get_bool(p, "bCanUnCrouch"));
    CHECK_EQ(mock.calls.size(), size_t(1));
    if (!mock.calls.empty()) {
        CHECK_EQ(mock.calls[0].extent.x, 30.f);
        CHECK_EQ(mock.calls[0].extent.z, 90.f);
        CHECK_EQ(mock.calls[0].mask, 0x26ceu);
    }
    put_field(p->cls, p->props, "SwingControl1p", static_cast<Object*>(nullptr));
    w.set_float(slide, "SlideAbortSpeed", 500.f);
    w.set_vec(p, "Velocity", {300,0,400});
    w.set_byte(p, "MoveActionHint", 1);
    tick();
    CHECK(events.log.empty());
    CHECK(w.get_bool(p, "bCanUnCrouch"));
    CHECK_EQ(w.get_rot(third, "BoneRotation").roll, 20480);
}

TEST(me_parkour_phase2a_melee_children) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    MoveEvents events;
    auto* slots = static_cast<Object**>(apt::property(p, "Moves").array().data);
    auto* saved = slots[75];
    w.set_byte(p, "MovementState", 75);
    w.set_byte(p, "Physics", PHYS_Walking);
    w.set_rot(p, "Rotation", {});
    w.set_byte(w.world_info(), "NetMode", 0);
    events.handler = [&](Object* self, Function* fn, uint8_t* args) {
        for (auto* prop : fn->own_props)
            if ((prop->prop_flags & CPF_Parm) && prop->pk == PropKind::Object) {
                Object* victim = p;
                std::memcpy(&victim, args+prop->offset, sizeof victim);
                CHECK(victim == nullptr);
            }
        w.set_vec(self, "HitDetectionStart", {90,80,70});
    };
    for (const char* suffix : {"Melee", "MeleeAir", "MeleeSlide", "MeleeWallrun", "MeleeCrouch",
                               "MeleeAirAbove", "MeleeBarge", "MeleeVault"}) {
        auto* cls = w.linker().find_class(std::string("TdGame.TdMove_")+suffix);
        if (!cls) throw std::runtime_error(suffix);
        auto* m = slots[75] = runtime.vm->new_object(cls, p, names().make(suffix));
        events.watch(w, m, "TriggerDamage");
        disable_checks(w, m);
        w.set_object(m, "PawnOwner", p);
        w.set_bool(m, "bHitDetection", true);
        w.set_bool(m, "bTargeting", false);
        w.set_object(m, "TargetPawn", nullptr);
        put_field(m->cls, m->props, "HitDetectionBone", Name{});
        w.set_vec(m, "TraceOffset", {0,10,0});
        w.set_vec(m, "TraceExtent", {2,3,4});
        w.set_vec(m, "HitDetectionLastStart", {});
        SweepHit hit{};
        hit.actor = game.player_controller;
        hit.time = .25f;
        mock.calls.clear();
        mock.push_hit(hit);
        events.log.clear();
        me_tick_player_move(w, p, .1f);
        CHECK(events.saw(0, m, "TriggerDamage"));
        CHECK_EQ(w.get_vec(m, "HitDetectionLastStart").x, 90.f);
        me_tick_pawn_special(w, p, .1f);
        CHECK_EQ(mock.calls.size(), size_t(1));
        if (!mock.calls.empty()) {
            const auto& trace = mock.calls[0];
            CHECK_EQ(trace.mask, 0x401u);
            CHECK_EQ(trace.extent.y, 3.f);
            CHECK_NEAR(trace.start.y, 10.f, .001f);
            CHECK_NEAR(trace.end.x, 8.674f, .01f);
            CHECK_NEAR(trace.end.y, 14.976f, .01f);
        }
    }
    auto* m = slots[75];
    mock.calls.clear();
    w.set_object(p, "Controller", nullptr);
    me_tick_player_move(w, p, .1f);
    CHECK(mock.calls.empty());
    w.set_byte(w.world_info(), "NetMode", 3);
    w.set_object(p, "Controller", p);
    me_tick_player_move(w, p, .1f);
    CHECK(mock.calls.empty());
    w.set_object(p, "Controller", game.player_controller);
    auto* local = w.get_object(game.player_controller, "Player");
    w.set_object(game.player_controller, "Player", nullptr);
    me_tick_player_move(w, p, .1f);
    CHECK(mock.calls.empty());
    w.set_object(game.player_controller, "Player", local);
    // Populate the actual controller list. Target acquisition occurs
    // while the hit window is closed and must not filter the next sweep.
    auto* target = runtime.vm->new_object(p->cls, p->outer, names().make("MeleeTarget"));
    auto* struck = runtime.vm->new_object(p->cls, p->outer, names().make("OtherPawn"));
    auto* list = req_prop(game.player_controller->cls, "LocalEnemies");
    auto* inner = prop_inner(list);
    auto* row = prop_struct_type(inner);
    auto* enemies = reinterpret_cast<ScriptArray*>(game.player_controller->props + list->offset);
    array_resize(*enemies, 1, prop_element_stride(inner));
    auto* data = static_cast<uint8_t*>(enemies->data);
    put_field(row, data, "Enemy", target);
    auto* visible = req_prop(row, "bVisible");
    bool_set(visible, data + visible->offset, true);
    w.set_vec(p, "Location", {});
    w.set_vec(target, "Location", {50,0,0});
    w.set_float(m, "TargetingMaxDistance", 100.f);
    w.set_bool(m, "bTargeting", true);
    w.set_bool(m, "bHitDetection", false);
    me_tick_player_move(w, p, .1f);
    CHECK(mock.calls.empty());
    CHECK(w.get_object(m, "TargetPawn") == target);
    w.set_bool(m, "bHitDetection", true);
    w.set_bool(struck, "bHidden", true);
    events.handler = [&](Object* self, Function* fn, uint8_t* args) {
        CHECK(self == m);
        bool seen = false;
        for (auto* prop : fn->own_props) {
            if (!(prop->prop_flags & CPF_Parm) || prop->pk != PropKind::Object) continue;
            Object* victim = nullptr;
            std::memcpy(&victim, args+prop->offset, sizeof victim);
            CHECK(victim == struck);
            seen = true;
        }
        CHECK(seen);
    };
    SweepHit other{};
    other.actor = struck;
    other.time = .25f;
    mock.push_hit(other);
    events.log.clear();
    me_tick_player_move(w, p, .1f);
    CHECK(events.saw(0, m, "TriggerDamage"));
    CHECK(w.get_object(m, "TargetPawn") == target);
    w.set_object(m, "TargetPawn", p);
    w.set_bool(p, "bHidden", true);
    for (float dx : {0.f, 1.e-6f, -10.f, 10.f}) {
        w.set_vec(m, "HitDetectionLastStart", {-dx,10,0});
        mock.calls.clear();
        events.log.clear();
        me_tick_player_move(w, p, .1f);
        CHECK_EQ(mock.calls.size(), size_t(1));
        CHECK(events.log.empty());
        if (!mock.calls.empty()) CHECK_NEAR(mock.calls[0].end.x, std::fabs(dx) < .001f ? 0.f : 10.f, .001f);
    }
    // The branch compares against the angle itself, not its cosine.
    w.set_vec(m, "TraceOffset", {});
    const float cutoff = 35.f * .01745329238474369f;
    for (float x : {cutoff-.00001f, cutoff+.00001f}) {
        w.set_vec(m, "HitDetectionLastStart", {-x,-std::sqrt(1.f-x*x),0});
        mock.calls.clear();
        me_tick_player_move(w, p, .1f);
        CHECK_EQ(mock.calls.size(), size_t(1));
        if (!mock.calls.empty())
            CHECK_NEAR(mock.calls.front().end.x, x < cutoff ? 8.674f : x*10.f, .001f);
    }
    slots[75] = saved;
}

TEST(me_parkour_phase2a_soft_contact_priority) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    auto* m = apt::property(p, "Moves").element(2).object();
    auto make = [&](const char* path, const char* name) {
        auto* cls = w.linker().find_class(path);
        if (!cls) throw std::runtime_error(path);
        return runtime.vm->new_object(cls, p, names().make(name));
    };
    auto* soft = make("Engine.PhysicalMaterial", "Soft");
    auto* hard = make("Engine.PhysicalMaterial", "Hard");
    auto* prop = make("TdGame.TdPhysicalMaterialProperty", "LandingProp");
    auto* mat = make("Engine.Material", "ParentMat");
    auto* instance = make("Engine.MaterialInstanceConstant", "ChildMat");
    auto* comp = make("Engine.StaticMeshComponent", "Contact");
    w.set_bool(prop, "bEnableSoftLanding", true);
    w.set_object(soft, "PhysicalMaterialProperty", prop);
    w.set_object(mat, "PhysMaterial", soft);
    w.set_object(instance, "Parent", mat);
    w.set_object(comp, "PhysMaterialOverride", hard);
    w.set_byte(p, "MovementState", 2);
    w.set_byte(p, "Physics", PHYS_Falling);
    w.set_vec(p, "Location", {10,20,500});
    w.set_vec(p, "Velocity", {10,0,-500});
    w.set_vec(p, "Acceleration", {10,0,500});
    w.set_bool(p, "bIsUsingRootRotation", false);
    disable_checks(w, m);
    w.set_bool(m, "bCheckForSoftLanding", true);
    w.set_float(m, "SoftLandingZSpeedThreshold", -499);
    w.set_bool(m, "bCheckExitToFalling", true);
    w.set_float(m, "ExitToFallingZSpeed", -499);
    w.set_bool(m, "bCheckExitToUncontrolledFalling", true);
    w.set_float(p, "EnterFallingHeight", 5000);
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    MoveEvents events;
    events.watch(w, p, "SetMove");
    int chosen = -1;
    events.handler = [&](Object*, Function* fn, uint8_t* args) {
        chosen = get_field<uint8_t>(fn, args, "NewMove");
    };
    SweepHit contact{};
    contact.time = .25f;
    contact.normal.z = 1.f;
    contact.component = comp;
    contact.material_interface = instance;
    auto tick = [&](Object* producer, float z, int expected) {
        contact.producer_phys_material = producer;
        contact.location.z = z;
        mock.calls.clear();
        mock.push_hit(contact);
        events.log.clear();
        chosen = -1;
        me_tick_player_move(w, p, .125f);
        CHECK_EQ(chosen, expected);
        CHECK_EQ(events.log.size(), size_t(1));
        CHECK_EQ(mock.calls.size(), size_t(1));
        if (mock.calls.empty()) return;
        CHECK_EQ(mock.calls.front().mask, 0x24ceu);
        CHECK_EQ(mock.calls.front().start.z, 410.f);
        CHECK_EQ(mock.calls.front().end.x, 50.f);
        CHECK_EQ(mock.calls.front().extent.z, 0.f);
    };
    tick(soft, 319.f, 78);
    tick(hard, 319.f, 2);
    tick(nullptr, 319.f, 78);
    tick(nullptr, 320.f, 2);
    w.set_bool(m, "bCheckExitToFalling", false);
    contact.normal.z = .9f;
    tick(soft, 319.f, 72);
    CHECK(w.event_errors().empty());
}

TEST(me_parkour_phase3a_dispatch_and_wall_support) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    w.set_bool(p,"bForceRegularVelocity",true);
    w.set_bool(p,"bUncontrolledSlide",true);
    w.set_byte(p,"Physics",17);
    tick_pawn(w,p,std::nextafter(.0003f,0.f));
    tick_pawn(w,p,.0003f,8);
    CHECK(w.get_bool(p,"bUncontrolledSlide"));
    CHECK_EQ(w.get_byte(p,"Physics"),17);
    tick_pawn(w,p,.0003f,7);
    CHECK(!w.get_bool(p,"bUncontrolledSlide"));
    CHECK_EQ(w.get_byte(p,"Physics"),0);
    auto* cylinder = apt::property(p,"CylinderComponent").object();
    const float height = w.get_float(cylinder,"CollisionHeight");
    const float radius = w.get_float(cylinder,"CollisionRadius");
    CHECK(height>0 && radius>0);
    for (int physics : {12,13}) {
        w.set_byte(p,"Physics",physics);
        w.set_byte(p,"MovementState",physics==12 ? 4 : 6);
        w.set_vec(p,"Location",{0,0,100});
        w.set_vec(p,"Floor",{0,1,0});
        w.set_vec(p,"Velocity",{100,0,0});
        w.set_vec(p,"Acceleration",{});
        w.set_bool(p,"bIsWallWalking",true);
        w.set_float(me_current_move(w,p),"FrictionModifier",0);
        mock.calls.clear();
        mock.push_hit({true,.5f,{},{0,1,0}});
        tick_pawn(w,p,.01f);
        CHECK_EQ(w.get_byte(p,"Physics"),physics);
        CHECK_EQ(mock.calls.size(),size_t(1));
        if (mock.calls.empty()) continue;
        const auto call = mock.calls[0];
        CHECK_EQ(call.mask,0x20dfu);
        CHECK_NEAR(call.start.x,physics==12 ? 36.f : 1.f,.001f);
        CHECK_EQ(call.start.z,physics==12 ? 100.f-.1875f*height : 100.f);
        CHECK_EQ(call.extent.x,physics==12 ? .25f*radius : radius);
        CHECK_EQ(call.extent.z,physics==12 ? .25f*height : height);
        CHECK_EQ(call.end.z,call.start.z);
        CHECK_EQ(call.end.y,-(w.get_float(p,"MaxWallStepHeight")+2));
        actor_set_physics(w,p,2);
        CHECK(!w.get_bool(p,"bIsWallWalking"));
        w.set_float(p,"EnterFallingHeight",123);
        w.set_byte(p,"AnimLockRefCount",3);
        actor_set_physics(w,p,2);
        CHECK_EQ(w.get_float(p,"EnterFallingHeight"),123.f);
        CHECK_EQ(w.get_byte(p,"AnimLockRefCount"),0);
    }
    // The unattached wall-run probe starts strictly after 0.2 s.
    w.set_byte(p,"Physics",12);
    w.set_byte(p,"MovementState",4);
    w.set_vec(p,"Floor",{0,1,0});
    w.set_vec(p,"Velocity",{100,0,0});
    w.set_vec(p,"Acceleration",{});
    w.set_float(me_current_move(w,p),"MoveActiveTime",.2f);
    mock.calls.clear();
    tick_pawn(w,p,.01f);
    CHECK(mock.calls.empty());
    w.set_float(me_current_move(w,p),"MoveActiveTime",std::nextafter(.2f,1.f));
    mock.push_hit({true,.5f,{},{0,1,0}});
    tick_pawn(w,p,.01f);
    CHECK_EQ(mock.calls.size(),size_t(1));
    CHECK(!w.get_bool(p,"bIsWallWalking"));
    w.set_vec(p,"Location",{0,0,321});
    actor_set_physics(w,p,1);
    CHECK_EQ(w.get_float(p,"NewFloorSmooth"),321.f-height-2);
    w.set_timer(p,.2f,false,names().make("SlideOffLedge"),p);
    actor_set_physics(w,p,2);
    CHECK_EQ(w.get_float(p,"EnterFallingHeight"),321.f);
    CHECK(!w.is_timer_active(p,names().make("SlideOffLedge"),p));
}

// ATdPawn::PostBeginPlay (012C34E0): until a second has passed, the average counts the time before she existed as rest.
TEST(me_parkour_phase3a_speed_history_starts_full) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    std::string why;
    auto* pawn = w.spawn(game.pawn->cls,nullptr,{},{0,0,30000},{},nullptr,&why);
    if (!pawn) throw std::runtime_error("no pawn: "+why);
    const auto& times = *reinterpret_cast<ScriptArray*>(pawn->props+w.prop_of(pawn,"ASTimeData")->offset);
    const auto& way = *reinterpret_cast<ScriptArray*>(pawn->props+w.prop_of(pawn,"ASDistanceData")->offset);
    int32_t slots = 0;
    std::memcpy(&slots,pawn->props+w.prop_of(pawn,"ASPollSlots")->offset,4);
    CHECK(slots >= 10);
    CHECK_EQ(times.num,slots);
    CHECK_EQ(way.num,slots);
    if (times.num != slots || way.num != slots) return;
    const float interval = w.get_float(pawn,"ASPollInterval");
    CHECK_EQ(interval,w.get_float(pawn,"ASFilterTime")/float(slots));
    for (int i=0;i<slots;++i) {
        CHECK_EQ(static_cast<float*>(times.data)[i],interval);
        CHECK_EQ(static_cast<float*>(way.data)[i],0.f);
    }
    w.set_vec(pawn,"Velocity",{600,0,0});
    w.set_bool(pawn,"bGoingForward",true);
    for (int i=0;i<4;++i) me_tick_pawn_special(w,pawn,interval*.3f);
    // One slot of 600 units a second among slots of rest.
    CHECK_NEAR(w.get_float(pawn,"AverageSpeed"),600.f*1.2f/(float(slots)-1+1.2f),.5f);
}

TEST(me_parkour_phase3a_leg_before_speed) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    w.set_byte(p,"MovementState",1);
    w.set_byte(p,"Physics",1);
    w.set_rot(p,"Rotation",{});
    w.set_bool(p,"bGoingForward",true);
    int32_t slots = 0;
    std::memcpy(&slots,p->props+w.prop_of(p,"ASPollSlots")->offset,4);
    w.set_float(p,"ASPollInterval",.1f);
    w.set_float(p,"ASPollTimer",0);
    w.set_float(p,"ASDistanceAccum",0);
    w.set_float(p,"GravityModifierTimer",.1f);
    w.set_float(p,"GravityModifier",.5f);
    w.set_float(p,"EvadeTimer",.05f);
    w.set_float(p,"bIllegalLedgeTimer",.125f);
    w.set_vec(p,"Velocity",{-200,0,0});
    me_tick_pawn_special(w,p,.1f);
    CHECK_EQ(w.get_float(p,"EvadeTimer"),0.f);
    CHECK_EQ(w.get_float(p,"bIllegalLedgeTimer"),.125f-.1f);
    CHECK(!w.get_bool(p,"bGoingForward"));
    CHECK_EQ(w.get_float(p,"LegRotationSlowTimer"),.4f);
    CHECK_EQ(w.get_float(p,"ASDistanceAccum"),0.f);
    CHECK_EQ(w.get_float(p,"ASPollTimer"),.1f);
    CHECK_EQ(w.get_float(p,"GravityModifier"),.5f);
    w.set_float(p,"GravityModifierTimer",.01f);
    w.set_vec(p,"Velocity",{200,0,0});
    me_tick_pawn_special(w,p,.1f);
    CHECK(w.get_bool(p,"bGoingForward"));
    CHECK_EQ(w.get_float(p,"ASPollTimer"),0.f);
    // 20 units in this slot of .2 s, and rest in all the others.
    CHECK_NEAR(w.get_float(p,"AverageSpeed"),20.f/(w.get_float(p,"ASFilterTime")*(1-1/float(slots))+.2f),.01f);
    CHECK_EQ(w.get_float(p,"GravityModifier"),1.f);
}

TEST(me_parkour_phase3a_walk_hitch_ledge_and_slide) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    w.set_byte(p,"MovementState",1);
    w.set_byte(p,"Physics",1);
    w.set_bool(p,"bForceRegularVelocity",true);
    w.set_bool(p,"bAvoidLedges",false);
    auto* m = me_current_move(w,p);
    w.set_bool(m,"bUsePreciseLocation",true);
    w.set_float(m,"SpeedModifier",1);
    w.set_float(p,"GroundSpeed",600);
    w.set_vec(p,"Location",{});
    w.set_vec(p,"Velocity",{100,0,0});
    w.set_vec(p,"Acceleration",{100,0,0});
    w.set_vec(p,"Floor",{0,0,1});
    auto* material = runtime.vm->new_object(w.linker().find_class("Engine.PhysicalMaterial"),p,names().make("Ice"));
    auto* prop = runtime.vm->new_object(w.linker().find_class("TdGame.TdPhysicalMaterialProperty"),p,names().make("IceProp"));
    w.set_object(material,"PhysicalMaterialProperty",prop);
    w.set_bool(prop,"bEnableUncontrolledSlide",true);
    SweepHit floor{true,2.15f/(w.get_float(p,"MaxStepHeight")+2),{},{0,0,1}};
    floor.producer_phys_material = material;
    mock.push_hit(floor);
    mock.push_hit(floor);
    tick_pawn(w,p,.1f);
    CHECK_EQ(mock.calls.size(),size_t(2));
    CHECK_NEAR(w.get_vec(p,"Location").x,11.f,.001f);
    CHECK_NEAR(w.get_vec(p,"Velocity").x,110.f,.001f);
    CHECK(w.get_bool(p,"bUncontrolledSlide"));
    CHECK_EQ(w.get_vec(p,"UncontrolledSlideNormal").z,1.f);
    mock.calls.clear();
    w.set_bool(p,"bAvoidLedges",true);
    w.set_bool(m,"bAvoidLedges",true);
    w.set_float(p,"EdgeCheckMaxSpeed",500);
    w.set_float(p,"EdgeCheckDistance",20);
    w.set_byte(p,"MoveActionHint",0);
    for (int state : {15,1}) {
        w.set_byte(p,"MovementState",state);
        w.set_byte(p,"CurrentWalkingState",4);
        w.set_bool(me_current_move(w,p),"bAvoidLedges",true);
        mock.calls.clear();
        for (int i=0;i<3;++i) mock.push_miss();
        for (int i=0;i<2;++i) mock.push_hit({true,.5f,w.get_vec(p,"Location"),{-1,0,0}});
        CHECK_EQ(me_check_ledge(w,p,{1,0,0}).x,state==15 ? 0.f : 1.f);
        CHECK_EQ(mock.calls.size(),state==15 ? size_t(5) : size_t(6));
        for (size_t i=0;i<mock.calls.size();++i)
            CHECK_EQ(mock.calls[i].mask,i<3 || i==5 ? 0x22dfu : 0x20dfu);
        if (mock.calls.size()>=3) {
            CHECK_NEAR(mock.calls[0].start.x,32.f,.001f);
            CHECK_NEAR(mock.calls[1].start.y,20.70710677f,.001f);
            CHECK_NEAR(mock.calls[2].start.y,-20.70710677f,.001f);
        }
    }
    // 0x012b8a30, crouched, one shoulder without ground: the ray for the edge goes along the sum of two unit directions, not
    // made unit, so it is 1.41 times longer than the diameter.
    w.set_byte(p,"MovementState",15);
    w.set_bool(me_current_move(w,p),"bAvoidLedges",true);
    const SweepHit ground{true,.1f,{},{0,0,1}};
    mock.calls.clear();
    mock.push_hit(ground);
    mock.push_miss();
    mock.push_hit(ground);
    mock.push_miss();
    me_check_ledge(w,p,{1,0,0});
    CHECK_EQ(mock.calls.size(),size_t(4));
    if (mock.calls.size()==4) {
        const float wide = 2*(actor_shape(w,p).half_extent.x-4);
        CHECK_NEAR(std::fabs(mock.calls[3].start.x-mock.calls[3].end.x),wide,.01f);
        CHECK_NEAR(std::fabs(mock.calls[3].start.y-mock.calls[3].end.y),wide,.01f);
    }
    // Both shoulders without ground: an edge that no ray finds counts as near. Another edge near too: she stops. Far: along
    // the near one, if a ray found it.
    const auto at = w.get_vec(p,"Location");
    const SweepHit near_edge{true,.5f,at,{-1,0,0}}, far_edge{true,.5f,{at.x+100,at.y,at.z},{-1,0,0}};
    struct Edges { const SweepHit *first, *second; float along; };
    for (const auto& c : {Edges{&near_edge,nullptr,0}, Edges{nullptr,&near_edge,0}, Edges{nullptr,&far_edge,1}, Edges{&near_edge,&far_edge,0}}) {
        mock.calls.clear();
        for (int i=0;i<3;++i) mock.push_miss();
        for (const auto* h : {c.first,c.second}) if (h) mock.push_hit(*h); else mock.push_miss();
        const auto moved = me_check_ledge(w,p,{1,1,0});
        CHECK_NEAR(moved.x,c.along,.001f);
        CHECK_NEAR(moved.y,c.second==&far_edge ? 1.f : 0.f,.001f);
    }
    w.set_byte(p,"MovementState",1);
    w.set_bool(p,"bAvoidLedges",false);
    w.set_vec(p,"Velocity",{100,10,0});
    w.set_vec(p,"Acceleration",{});
    mock.moves.clear();
    mock.sweeps.push_back({true,{true,0,w.get_vec(p,"Location"),{-1,0,0}}});
    mock.sweeps.push_back({});
    mock.sweeps.push_back({true,{true,0,w.get_vec(p,"Location"),{-1,0,0}}});
    mock.push_miss();
    mock.push_hit(floor);
    tick_pawn(w,p,.01f);
    bool shifted = false;
    for (auto d : mock.moves) if (std::abs(d.y-32.f)<.001f) shifted = true;
    CHECK(shifted);
    CHECK(mock.results.empty());

    // A hit on the final down sweep supplies the floor. No second floor trace.
    w.set_vec(p,"Location",{});
    w.set_vec(p,"Velocity",{100,0,0});
    w.set_vec(p,"Floor",{0,0,1});
    w.set_bool(p,"bForceMaxAccelOneFrame",true);
    w.set_float(p,"AccelRate",400);
    mock.calls.clear();
    mock.moves.clear();
    mock.sweeps.push_back({true,{true,.5f,{.52f,0,0},{-1,0,0}}});
    mock.sweeps.push_back({});
    mock.sweeps.push_back({});
    floor.actor = w.world_info();
    w.set_object(p,"Base",floor.actor);
    floor.location = {1.04f,0,5};
    mock.sweeps.push_back({true,floor});
    mock.push_miss();
    tick_pawn(w,p,.01f);
    CHECK_EQ(mock.calls.size(),size_t(1));
    CHECK_EQ(mock.moves.size(),size_t(4));
    CHECK(!w.get_bool(p,"bForceMaxAccelOneFrame"));
    CHECK_NEAR(w.get_vec(p,"Acceleration").x,400.f,.001f);
    CHECK(w.get_bool(p,"bUncontrolledSlide"));
    CHECK_EQ(w.get_vec(p,"Floor").z,1.f);

    w.set_object(p,"Controller",nullptr);
    w.set_bool(p,"bRunPhysicsWithNoController",false);
    mock.moves.clear();
    tick_pawn(w,p,.01f);
    CHECK(mock.moves.empty());
    CHECK_EQ(w.get_vec(p,"Acceleration").x,0.f);
    CHECK_EQ(w.get_vec(p,"Velocity").x,0.f);
}

TEST(me_parkour_phase3b_perform_physics_and_single_touch) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    auto* c = w.get_object(p,"Controller");
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    auto* a = runtime.vm->new_object(w.linker().find_class("Engine.Actor"),p,names().make("TouchA"));
    auto* b = runtime.vm->new_object(w.linker().find_class("Engine.Actor"),p,names().make("TouchB"));
    w.set_object(p,"PendingTouch",a);
    w.set_object(a,"PendingTouch",b);
    w.set_float(p,"AvgPhysicsTime",.1f);
    w.set_float(c,"MoveTimer",1);
    w.set_byte(p,"Physics",1);
    w.set_vec(p,"Location",{0,0,1234});
    w.set_bool(p,"bIsCrouched",true);
    w.set_bool(p,"bCanCrouch",true);
    w.set_bool(p,"bWantsToCrouch",true);
    w.set_bool(p,"bTryToUncrouch",true);
    w.set_float(p,"UncrouchTime",.0002f);
    // +3E8 refuses the tick, but its caller still runs both halves.
    tick_pawn(w,p,.0002f);
    CHECK_EQ(w.get_float(p,"OldZ"),1234.f);
    CHECK_EQ(w.get_float(p,"UncrouchTime"),0.f);
    CHECK(w.get_bool(p,"bTryToUncrouch"));
    CHECK(w.get_bool(p,"bSimulateGravity"));
    CHECK_EQ(w.get_float(c,"MoveTimer"),1.f-.0002f);
    CHECK_EQ(w.get_float(p,"AvgPhysicsTime"),.1f*.8f+.0002f*.2f);
    CHECK(w.get_object(p,"PendingTouch")==b);
    CHECK(!w.get_object(a,"PendingTouch"));
    tick_pawn(w,p,.0002f);
    CHECK(!w.get_bool(p,"bTryToUncrouch"));
    CHECK(!w.get_bool(p,"bWantsToCrouch"));
    CHECK(!w.get_object(p,"PendingTouch"));
    w.set_byte(p,"Physics",7);
    w.set_rot(p,"Rotation",{0,0,71});
    tick_pawn(w,p,.01f);
    CHECK_EQ(w.get_rot(p,"Rotation").roll,71);
    CHECK(!w.get_bool(p,"bSimulateGravity"));
}

TEST(me_parkour_phase3b_precise_flight_clear_sweep) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime, session, game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    auto* m = apt::property(p, "Moves").element(1).object();
    disable_checks(w, m);
    w.set_byte(p, "MovementState", 1);
    w.set_byte(p, "Physics", 4);
    w.set_bool(p, "bCollideWorld", false);
    w.set_bool(p, "bJustTeleported", true);
    w.set_vec(p, "Floor", {1, 0, 0});
    w.set_vec(p, "Location", {0, 0, 5800});
    w.set_bool(m, "bUsePreciseLocation", true);
    w.set_byte(m, "PreciseLocationInterpMode", 0);
    w.set_vec(m, "PreciseLocation", {30, 0, 5840});
    w.set_float(m, "PreciseLocationSpeed", 80.f);
    const float dt = 1.f / 30.f;
    me_tick_player_move(w, p, dt);
    const auto pos = w.get_vec(p, "Location");
    const auto velocity = w.get_vec(p, "Velocity");
    CHECK(pos.x > 0 && pos.z > 5800.f);
    CHECK(!w.get_bool(p, "bJustTeleported"));
    CHECK_EQ(w.get_vec(p, "Floor").x, 0.f);
    CHECK_EQ(w.get_vec(p, "Floor").z, 1.f);
    CHECK_EQ(velocity.x, pos.x * (1.f / dt));
    CHECK_EQ(velocity.z, (pos.z - 5800.f) * (1.f / dt));
}

TEST(me_parkour_phase3b_air_probe_reconstruction_and_terminal) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    auto* cylinder = apt::property(p,"CollisionComponent").object();
    auto* volume = runtime.vm->new_object(w.linker().find_class("Engine.PhysicsVolume"),p,names().make("FallVolume"));
    w.set_object(p,"PhysicsVolume",volume);
    w.set_float(volume,"TerminalVelocity",1000);
    w.set_byte(p,"Physics",2);
    w.set_bool(p,"bForceRegularVelocity",true);
    w.set_bool(p,"bCollideWorld",true);
    w.set_float(p,"GravityModifier",0);
    w.set_float(p,"AirControl",.5f);
    w.set_float(p,"AccelRate",200);
    w.set_float(p,"GroundSpeed",600);
    w.set_vec(cylinder,"Translation",{1,2,3});
    w.set_vec(p,"Location",{0,0,1000});
    w.set_vec(p,"Velocity",{20,0,-10});
    w.set_vec(p,"Acceleration",{500,0,17});
    mock.push_hit({true,.5f,{},{-1,0,0},w.world_info()});
    tick_pawn(w,p,.05f);
    CHECK_EQ(mock.calls.size(),size_t(1));
    if (mock.calls.empty()) return;
    auto probe = mock.calls[0];
    CHECK_EQ(probe.mask,0x2286u);
    CHECK_EQ(probe.start.x,1.f);
    CHECK_EQ(probe.start.y,2.f);
    CHECK_EQ(probe.start.z,1003.f);
    CHECK_NEAR(probe.end.x,7.f,.0001f);
    CHECK_EQ(probe.extent.x,w.get_float(cylinder,"CollisionRadius"));
    CHECK_EQ(probe.extent.z,w.get_float(cylinder,"CollisionHeight"));
    CHECK_EQ(w.get_vec(p,"Velocity").x,20.f);
    CHECK_EQ(w.get_vec(p,"Acceleration").z,17.f);
    // The touch pass resolves the level volume again after each tick.
    w.set_object(p,"PhysicsVolume",volume);
    w.set_vec(volume,"ZoneVelocity",{0,0,5});
    tick_pawn(w,p,.05f);
    // Descending but less rapidly. No 2*V-oldV on any axis.
    CHECK_NEAR(w.get_vec(p,"Velocity").x,25.f,.0001f);
    CHECK_EQ(w.get_vec(p,"Velocity").z,-5.f);
    w.set_object(p,"PhysicsVolume",volume);
    w.set_vec(volume,"ZoneVelocity",{});
    w.set_vec(p,"Acceleration",{});
    w.set_vec(p,"Velocity",{60,0,80});
    w.set_float(volume,"TerminalVelocity",50);
    tick_pawn(w,p,.05f);
    CHECK_NEAR(w.get_vec(p,"Velocity").x,30.f,.001f);
    CHECK_NEAR(w.get_vec(p,"Velocity").z,40.f,.001f);
    w.set_float(volume,"TerminalVelocity",1000);
    w.set_float(p,"GravityModifier",1);
    w.set_vec(p,"Velocity",{0,0,0});
    w.set_vec(p,"Location",{});
    const float g = me_pawn_gravity_z(w,p);
    tick_pawn(w,p,.05f);
    CHECK_NEAR(w.get_vec(p,"Location").z,g*.05f*.05f,.0001f);
    CHECK_NEAR(w.get_vec(p,"Velocity").z,2*g*.05f,.0001f);
    mock.moves.clear();
    tick_pawn(w,p,.5f);
    CHECK_EQ(mock.moves.size(),size_t(8));
}

TEST(me_parkour_phase3b_ceilings_and_nonplayer_falling) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    auto* bot = runtime.vm->new_object(w.linker().find_class("TdGame.TdBotPawn"),game.pawn,names().make("CeilingBot"));
    CHECK(bot!=nullptr);
    if (!bot) return;
    for (auto* p : {game.pawn,bot}) {
        if (p==bot) w.set_vec(game.pawn,"Location",{2000,0,1000});
        mock.moves.clear();
        mock.calls.clear();
        w.set_byte(p,"Physics",2);
        w.set_bool(p,"bForceRegularVelocity",true);
        w.set_bool(p,"bCollideWorld",true);
        w.set_float(p,"GravityModifier",0);
        w.set_float(p,"AirControl",0);
        w.set_vec(p,"Location",{0,0,1000});
        w.set_vec(p,"Velocity",{100,0,100});
        w.set_vec(p,"Acceleration",{});
        mock.sweeps.push_back({true,{true,.5f,{},{0,0,-1}}});
        tick_pawn(w,p,.04f);
        CHECK_EQ(mock.calls.size(),p==bot ? size_t(0) : size_t(8));
        CHECK_EQ(mock.moves.size(),size_t(2));
        if (mock.calls.size()==8) {
            auto* cylinder = apt::property(p,"CollisionComponent").object();
            const auto r = w.get_float(cylinder,"CollisionRadius")+1;
            const auto z = 1002+w.get_float(cylinder,"CollisionHeight")+1;
            for (int i=0;i<8;++i) {
                const auto ray = mock.calls[i];
                CHECK_EQ(ray.mask,0x20dfu);
                CHECK_EQ(ray.start.z,z+4*(i/4));
                CHECK_EQ(ray.extent.x,0.f);
                CHECK_EQ(ray.extent.z,0.f);
                CHECK_EQ(ray.end.x-ray.start.x,i&1 ? r : -r);
                CHECK_EQ(ray.end.y-ray.start.y,i&2 ? r : -r);
            }
        }
        CHECK_NEAR(w.get_vec(p,"Location").x,4.f,.001f);
        CHECK_NEAR(w.get_vec(p,"Velocity").z,0.f,.001f);
    }
}

namespace {
struct BumpLog {
    std::vector<std::pair<Object*, Object*>> calls;  // who was told, whom he met
    bool consume = false;
} g_bumps;

template <bool component>
void log_bump(Vm& vm, Frame& f, Object* self, uint8_t* ret) {
    auto* other = vm.get_object(f);
    if (component) vm.get_object(f);
    Vec3 normal{};
    vm.get_struct(f, &normal, sizeof normal);
    vm.finish(f);
    g_bumps.calls.push_back({self, other});
    const uint32_t consumed = g_bumps.consume;
    if (ret) std::memcpy(ret, &consumed, sizeof consumed);
}
}  // namespace

// UWorld::MoveActor (PC 0x00c12e27) and APawn::NotifyBump (0x00c103e0): the one who was hit hears of
// it first, a pawn through his controller, and his own Bump only runs when the controller did not
// take it. A policeman whom Faith touches gets out of her way from there.
TEST(me_bump_asks_the_controller_first) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    auto* p = game.pawn;
    auto* bot = runtime.vm->new_object(w.linker().find_class("TdGame.TdBotPawn"),p,names().make("BumpedBot"));
    auto* mind = runtime.vm->new_object(w.linker().find_class("TdGame.TdAIController"),p,names().make("BumpedMind"));
    CHECK(bot && mind);
    if (!bot || !mind) return;
    w.set_object(bot,"Controller",mind);
    using Hook = void (*)(Vm&, Frame&, Object*, uint8_t*);
    for (const auto& [path, hook] : {std::pair<const char*, Hook>{"TdGame.TdAIController.NotifyBump",log_bump<false>},
                                     {"TdGame.TdPawn.Bump",log_bump<true>}}) {
        auto* fn = static_cast<Function*>(w.linker().find(path,"Function"));
        CHECK(fn != nullptr);
        if (!fn) return;
        fn->func_flags |= FUNC_Native;
        fn->script.clear();
        CHECK(runtime.vm->register_native(path,hook));
    }
    using Calls = std::vector<std::pair<Object*, Object*>>;
    for (const bool consume : {true,false}) {
        g_bumps = {{},consume};
        w.set_byte(p,"Physics",2);
        w.set_bool(p,"bCollideWorld",true);
        w.set_vec(p,"Location",{0,0,1000});
        w.set_vec(p,"Velocity",{100,0,0});
        w.set_vec(p,"Acceleration",{});
        mock.sweeps.clear();
        mock.sweeps.push_back({true,{true,.5f,{},{-1,0,0},bot,w.get_object(bot,"CollisionComponent"),
                                    CollisionSource::Synthetic}});
        tick_pawn(w,p,.04f);
        CHECK(g_bumps.calls == (consume ? Calls{{mind,p},{p,bot}} : Calls{{mind,p},{bot,p},{p,bot}}));
    }
    // The level is no actor: nobody is told about a wall of brushes.
    auto* level = p->outer;
    CHECK(level && !level->is_a(w.actor_class()));
    g_bumps = {};
    w.set_byte(p,"Physics",2);
    w.set_vec(p,"Location",{0,0,1000});
    w.set_vec(p,"Velocity",{100,0,0});
    mock.sweeps.clear();
    mock.sweeps.push_back({true,{true,.5f,{},{-1,0,0},level,nullptr,CollisionSource::Bsp}});
    tick_pawn(w,p,.04f);
    CHECK(mock.sweeps.empty() && g_bumps.calls.empty());
}

TEST(me_parkour_phase3b_forced_floor_rollback_and_retry) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    w.set_vec(p,"Location",{0,0,1000});
    w.set_bool(p,"bCollideWorld",true);
    const auto edge = [&] {
        mock.push_hit({true,.75f,{-15,0,900},{1,0,0}});
        mock.push_miss();
        mock.push_miss();
    };
    edge();
    mock.sweeps.push_back({true,{true,.25f,{},{-1,0,0}}});
    CHECK(me_check_valid_floor(w,p,{1,0,0},{0,0,1},true));
    CHECK_EQ(mock.moves.size(),size_t(2));
    if (mock.moves.size()!=2) return;
    CHECK_EQ(mock.moves[1].x,-.25f*mock.moves[0].x);
    CHECK_EQ(w.get_vec(p,"Location").x,0.f);
    CHECK_EQ(mock.calls.size(),size_t(3));
    CHECK_EQ(mock.calls[0].mask,0x20dfu);
    CHECK_EQ(mock.calls[2].mask,0x22dfu);
    CHECK_EQ(mock.calls[2].extent.z,w.get_float(apt::property(p,"CollisionComponent").object(),"CollisionHeight"));
    mock.moves.clear();
    edge();
    w.set_byte(p,"Physics",2);
    w.set_byte(p,"MovementState",25);
    w.set_float(p,"GravityModifier",0);
    w.set_float(p,"AirControl",0);
    w.set_bool(p,"bForceRegularVelocity",true);
    w.set_vec(p,"Velocity",{100,0,-100});
    w.set_vec(p,"Acceleration",{});
    mock.sweeps.push_back({true,{true,.25f,{},{0,0,1}}});
    tick_pawn(w,p,.04f);
    CHECK_EQ(mock.moves.size(),size_t(3));
    if (mock.moves.size()==3) {
        CHECK_EQ(mock.moves[2].x,3.f);
        CHECK_EQ(mock.moves[2].z,-3.f);
    }
    CHECK_EQ(w.get_float(p,"EvadeTimer"),.2f);
    CHECK(w.get_bool(p,"bJustTeleported"));
    CHECK(w.is_timer_active(p,names().make("SlideOffLedge"),p));
    CHECK_EQ(w.get_byte(p,"Physics"),2);
    // The console option: same push, but the timer of the grab check is left alone.
    struct Console {
        Console() { me_edge_push_stops_grab = false; }
        ~Console() { me_edge_push_stops_grab = true; }
    } console;
    for (float before : {0.f,.125f}) {
        mock.moves.clear();
        edge();
        w.set_vec(p,"Location",{0,0,1000});
        w.set_vec(p,"Velocity",{100,0,-100});
        w.set_bool(p,"bJustTeleported",false);
        w.set_float(p,"EvadeTimer",before);
        mock.sweeps.push_back({true,{true,.25f,{},{0,0,1}}});
        tick_pawn(w,p,.04f);
        CHECK_EQ(mock.moves.size(),size_t(3));
        CHECK_EQ(w.get_float(p,"EvadeTimer"),before);
        CHECK(w.get_bool(p,"bJustTeleported"));
        CHECK_EQ(w.get_byte(p,"Physics"),2);
    }
}

TEST(me_parkour_phase3b_second_contact_zero_remaining) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    w.set_byte(p,"Physics",2);
    w.set_byte(p,"MovementState",72);
    w.set_float(p,"GravityModifier",0);
    w.set_float(p,"AirControl",0);
    w.set_bool(p,"bCollideWorld",true);
    w.set_bool(p,"bForceRegularVelocity",true);
    w.set_vec(p,"Location",{0,0,1000});
    w.set_vec(p,"Velocity",{100,200,-10});
    w.set_vec(p,"Acceleration",{});
    mock.sweeps.push_back({true,{true,.5f,{}, {-1,0,0}}});
    mock.sweeps.push_back({true,{true,.5f,{}, {0,0,1},w.world_info()}});
    mock.push_hit({true,.5f,{}, {0,0,1},w.world_info()});
    const int before = pawn_movement_info(p).landings;
    tick_pawn(w,p,.1f);
    CHECK_EQ(pawn_movement_info(p).landings,before+1);
    CHECK_EQ(mock.moves.size(),size_t(2));
    CHECK(!mock.calls.empty());
    if (mock.calls.empty()) return;
    const auto support = mock.calls[0];
    auto* cylinder = apt::property(p,"CollisionComponent").object();
    CHECK_EQ(support.mask,0x22dfu);
    CHECK_EQ(support.extent.x,w.get_float(cylinder,"CollisionRadius")*.9f);
    CHECK_EQ(support.start.z-support.end.z,8+w.get_float(cylinder,"CollisionHeight")*.2f);
}

TEST(me_parkour_phase3b_special_root_apex_and_immersion) {
    MeRuntime runtime;
    std::unique_ptr<MeWorld> session;
    GameStartup game;
    if (!boot_sp00(runtime,session,game)) return;
    auto& w = session->world;
    auto* p = game.pawn;
    auto* c = w.get_object(p,"Controller");
    auto* mesh = apt::property(p,"Mesh").object();
    ScriptedCollisionWorld mock;
    ScopedCollision guard(&mock);
    auto* volume = runtime.vm->new_object(w.linker().find_class("Engine.PhysicsVolume"),p,names().make("Immersion"));
    w.set_object(p,"PhysicsVolume",volume);
    w.set_float(volume,"TerminalVelocity",10);
    w.set_byte(p,"Physics",2);
    w.set_bool(p,"bForceRegularVelocity",false);
    w.set_bool(p,"bForceRMVelocity",false);
    w.set_byte(mesh,"RootMotionMode",3);
    w.set_byte(mesh,"PreviousRMM",1);
    auto* atom = req_prop(mesh->cls,"RootMotionDelta");
    auto* translation = req_prop(prop_struct_type(atom),"Translation");
    auto* value = mesh->props+atom->offset+translation->offset;
    Vec3 delta{5,2,100};
    std::memcpy(value,&delta,sizeof delta);
    w.set_float(p,"GravityModifier",0);
    w.set_float(p,"AirControl",1);
    w.set_vec(p,"Location",{0,0,1000});
    w.set_vec(p,"Velocity",{0,0,-40});
    w.set_vec(p,"Acceleration",{500,500,500});
    tick_pawn(w,p,.05f);
    CHECK(mock.calls.empty());
    CHECK_EQ(w.get_vec(p,"Velocity").x,100.f);
    CHECK_EQ(w.get_vec(p,"Velocity").y,40.f);
    CHECK_EQ(w.get_vec(p,"Velocity").z,-40.f);
    CHECK_EQ(w.get_vec(p,"RMVelocity").z,-40.f);
    CHECK_EQ(w.get_vec(p,"Acceleration").x,0.f);
    std::memcpy(&delta,value,sizeof delta);
    CHECK_EQ(delta.x,0.f);
    CHECK_EQ(delta.y,0.f);
    CHECK_EQ(delta.z,0.f);
    w.set_byte(mesh,"RootMotionMode",1);
    w.set_bool(p,"bForceRMVelocity",true);
    delta.x = 7;
    std::memcpy(value,&delta,sizeof delta);
    w.set_vec(p,"RMVelocity",{40,0,-50});
    w.set_vec(p,"Velocity",{});
    w.set_object(p,"PhysicsVolume",volume);
    w.set_bool(volume,"bWaterVolume",true);
    w.set_float(volume,"FluidFriction",5);
    w.set_float(p,"Buoyancy",1);
    w.set_float(p,"GravityModifier",1);
    w.set_bool(c,"bNotifyApex",true);
    tick_pawn(w,p,.05f);
    CHECK_EQ(w.get_vec(p,"Velocity").x,30.f);
    CHECK_EQ(w.get_vec(p,"Velocity").z,-37.5f);
    CHECK(!w.get_bool(c,"bNotifyApex"));
    CHECK(w.get_bool(p,"bJustTeleported"));
    std::memcpy(&delta,value,sizeof delta);
    CHECK_EQ(delta.x,7.f);
}
