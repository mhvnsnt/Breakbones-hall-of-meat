// Isolated required-data integration executable: run_scenario retains global
// native subsystem owners; do not run it before unrelated fixture worlds.
#include <cstdio>
#include <cstring>
#include "core/scenario.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/player.h"
#include "core/props.h"
#include "core/world.h"
#include "core/package.h"
#include "test.h"
#include "test_package_dir.h"
using namespace amr;
using namespace amrtest;

namespace {
int32_t int_value(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    CHECK(p && p->pk == PropKind::Int);
    int32_t value = 0;
    if (p && p->pk == PropKind::Int) std::memcpy(&value, o->props + p->offset, 4);
    return value;
}

class PlayerDataHost : public ScenarioHost {
public:
    double now_ms() override { return 0; }
    bool file_exists(const std::string& path) override {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* err) override {
        return Package::load_file(path, err);
    }
    bool pressed = false;
    std::string action_log;
    void log(const std::string& line) override {
        if (line.find(": context press accepted") != std::string::npos) {
            pressed = true;
            action_log = line;
        }
    }
    void error(const std::string& s) override { std::printf("    %s\n", s.c_str()); }
};
}

// Required-data test: missing private assets fail explicitly, never count an
// early return as executed evidence. Run in its own executable.
static void real_context_route(bool release_packages) {
    PlayerDataHost host;
    ScenarioOptions opt;
    opt.package_dir = amrtest::package_data_dir();
    CHECK(host.file_exists(opt.package_dir + "/AliceGame.upk"));
    if (!host.file_exists(opt.package_dir + "/AliceGame.upk")) return;
    opt.release_packages = release_packages;
    opt.begin_route = "original";
    opt.route = "chapter1_progress";
    opt.ticks = 260;
    Object* context = nullptr;
    Object* event = nullptr;
    Object* ui = nullptr;
    Object* camera = nullptr;
    bool lifecycle = false, downstream = false;
    int press = 0, release = 0;
    bool observed_actor = false;
    int press_frame = -1;
    opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
        auto& w = *frame.world;
        Object* pawn = frame.game->pawn;
        Object* current = w.get_object(pawn, "CurrentContextActor");
        if (!host.pressed && current && !context) {
            context = current;
            CHECK(context->path() == "Chapter1_L1_Doctor_S.TheWorld.PersistentLevel.ContextActor_0");
            CHECK(w.get_object(context, "Alice") == pawn);
            CHECK(w.get_bool(context, "bEnabled"));
            CHECK_EQ(w.get_byte(pawn, "Physics"), 1);
            CHECK(!w.get_bool(pawn, "bShrinkingModeActive"));
            CHECK_EQ(int_value(context, "MaxTriggerTimers"), -1);
            CHECK_EQ(int_value(context, "TriggerTimes"), 0);
            CHECK(!w.get_bool(context, "bBlendPosition"));
            CHECK(!w.get_bool(context, "bBlendRotation"));
            for (Object* ev : w.kismet()->events())
                if (ev->cls->path() == "AliceGame.SeqEvent_ContextActionActivated" &&
                    w.get_object(ev, "Originator") == context) event = ev;
            CHECK(event != nullptr);
            if (event) {
                CHECK(event->path() == "Chapter1_L1_Doctor_S.TheWorld.PersistentLevel.Main_Sequence.Prefabs.PRE_LDN_Interact_Seq_0.SeqEvent_ContextActionActivated_0");
                CHECK_EQ(int_value(event, "TriggerCount"), 0);
                for (Object* op : w.kismet()->sequence_objects(event->outer)) {
                    if (names().str(op->name) == "SeqAct_ToggleUI_1") ui = op;
                    if (names().str(op->name) == "SeqAct_SetCameraTargetAdvanced_0") camera = op;
                }
                CHECK(ui && camera);
            }
        }
        // Route press goes through the same public entry point as a manual
        // sample. A held sample here must not dispatch a second call.
        if (host.pressed && press == 0) {
            press_frame = frame.frame;
            Object* pawn = frame.game->pawn;
            Property* p = pawn->cls->find_prop(names().make("CurrentContextActor"));
            Object* ctx = nullptr;
            if (p) std::memcpy(&ctx, pawn->props + p->offset, sizeof ctx);
            observed_actor = ctx != nullptr;
            CHECK(ctx == context);
            CHECK_EQ(int_value(context, "TriggerTimes"), 1);
            CHECK(!w.get_bool(context, "bContextActionStarted"));
            CHECK(!w.get_bool(pawn, "bIsDoingContextAction"));
            if (event) {
                CHECK_EQ(int_value(event, "TriggerCount"), 1);
                CHECK(w.get_object(event, "Originator") == context);
                CHECK(w.get_object(event, "Instigator") == pawn);
                lifecycle = int_value(event, "TriggerCount") == 1;
            }
            auto held = frame.player->set_context_button(true);
            CHECK(held.accepted && !held.changed && !held.dispatched);
            ++press;
        }
        if (press_frame >= 0 && frame.frame == press_frame + 1) {
            auto up = frame.player->set_context_button(false);
            CHECK(up.accepted && !up.changed && !up.dispatched);
            ++release;
        }
        if (press_frame >= 0 && frame.frame == press_frame + 5 && ui && camera) {
            CHECK(int_value(ui, "ActivateCount") > 0);
            CHECK(int_value(camera, "ActivateCount") > 0);
            CHECK(!w.get_bool(ui, "bActive"));
            CHECK(!w.get_bool(camera, "bActive"));
            CHECK_EQ(int_value(event, "TriggerCount"), 1);
            CHECK_EQ(int_value(context, "TriggerTimes"), 1);
            downstream = true;
        }
        return true;
    };
    ScenarioStats st;
    CHECK_EQ(run_scenario(host, opt, &st), 0);
    CHECK_EQ(st.script_error_groups, size_t(0));
    CHECK(host.action_log.find("accepted 1, dispatched 1, script ok 1") != std::string::npos);
    CHECK(host.action_log.find("diagnostic activation disabled") != std::string::npos);
    CHECK(observed_actor);
    CHECK(lifecycle && downstream);
    CHECK_EQ(press, 1);
    CHECK_EQ(release, 1);
}

TEST(player_context_real_route_required_data) { real_context_route(false); }
TEST(player_context_real_route_released_packages) { real_context_route(true); }
