// Run this scenario in its own test process. Scenario owns the global
// collision world, package-read accounting and streaming state.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#include "core/game.h"
#include "core/kismet.h"
#include "core/scenario.h"
#include "core/sphinx/world_service.h"
#include "core/streaming.h"
#include "core/world.h"
#include "test.h"

using namespace amr;

namespace {
int32_t health(World& world, Object* pawn) {
    int32_t value{};
    if (const auto* p = world.prop_of(pawn, "Health"); p && pawn->props && p->pk == PropKind::Int)
        std::memcpy(&value, pawn->props + p->offset, sizeof value);
    return value;
}

void set_health(World& world, Object* pawn, int32_t value) {
    auto* p = world.prop_of(pawn, "Health");
    CHECK(p && pawn->props && p->pk == PropKind::Int);
    if (p && pawn->props && p->pk == PropKind::Int)
        std::memcpy(pawn->props + p->offset, &value, sizeof value);
}
}

TEST(w1_lethal_message_interrupts_live_eyepot_health_executor) {
    const char* packages = std::getenv("AMR_PACKAGE_DIR");
    const char* coalesced = std::getenv("AMR_W1_COALESCED");
    if (!packages || !coalesced) return;
    constexpr const char* npc = "Chapter1_W1_TMaker_01_NPC";
    if (!std::ifstream(coalesced) || !std::ifstream(std::string(packages) + "/" + npc + ".upk")) return;
    struct Host final : ScenarioHost {
        double now_ms() override {
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
        std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* err) override {
            return Package::load_file(path, Package::Mode::kStream, err);
        }
        bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
        void log(const std::string&) override {}
        void error(const std::string& line) override { std::printf("    %s\n", line.c_str()); }
    } host;
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.start = "w1_blade_approach";
    opt.levels = {"Chapter1_W1_P", "Chapter1_W1_TMaker_01", "Chapter1_W1_TMaker_01_S", npc};
    opt.ticks = 130;
    Object* pawn = nullptr;
    bool entered_health = false, entered_death = false;
    opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
        auto& world = *frame.world;
        if (frame.frame == 0 && streaming_instance())
            streaming_instance()->set_view_location({1.e8f,1.e8f,1.e8f});
        if (frame.frame == 2) {
            for (const auto& pkg : frame.linker->packages()) {
                if (pkg->name() != npc) continue;
                auto* entry = frame.linker->resolve(pkg.get(), 2913);
                const std::vector<int> outputs{0};
                if (entry && world.kismet() && world.kismet()->activate_event(entry, entry->outer, frame.game->pawn, &outputs))
                    return true;
            }
            CHECK(false);
            return false;
        }
        if (frame.frame == 90) {
            auto* cls = frame.linker->find_class("AliceGame.AliceGameEyePotPawn");
            for (auto* object : world.actors())
                if (object->cls == cls && health(world, object) == 50) { pawn = object; break; }
            CHECK(pawn && world.sphinx_service());
            if (!pawn || !world.sphinx_service()) return false;
            // Reflect the health result of nonlethal damage, then deliver
            // the normal brain message with its pre-hit amount.
            set_health(world, pawn, 40);
            CHECK(world.sphinx_service()->queue_damage(pawn, 10, nullptr, 0));
        }
        if (entered_health && !entered_death) {
            set_health(world, pawn, 0);
            CHECK(world.sphinx_service()->queue_death(pawn));
        }
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& frame, double) {
        if (!pawn) return true;
        auto* service = frame.world->sphinx_service();
        const auto package = service->active_package(pawn);
        if (entered_death) {
            CHECK(package.name == "Death" && package.cursor > 0);
            CHECK(frame.world->event_errors().empty());
            return false;
        }
        if (entered_health) {
            entered_death = package.name == "Death" && package.cursor == 0;
            CHECK(entered_death);
            return entered_death;
        }
        if (package.name == "DisabledByPepper_A_HealthPackage1") entered_health = true;
        return true;
    };
    ScenarioStats stats;
    CHECK_EQ(run_scenario(host, opt, &stats), 0);
    CHECK(entered_health);
    CHECK(entered_death);
}
