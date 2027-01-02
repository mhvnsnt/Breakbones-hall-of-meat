#include "core/actor_collision.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/natives_engine.h"
#include "core/particle_source.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/world.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

using namespace amr;
namespace {
const std::string prefix = "Chapter2_L1_", map = prefix + "P";

struct Host final : ScenarioHost {
    bool no_reopens = false, saved = false;
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& row) override {
        no_reopens = row == "gameplay package reopens 0" || no_reopens;
        saved = row.rfind("checkpoint write OK", 0) == 0 || saved;
        std::cout << row << '\n';
    }
    void error(const std::string& line) override { std::cerr << line << '\n'; }
};

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

Object* exported(const ScenarioFrame& f, const std::string& package, int index) {
    for (const auto& p : f.linker->packages())
        if (p->name() == package) return f.linker->resolve(p.get(), index);
    return nullptr;
}

int id(Object* o) { return o ? o->export_index + 1 : 0; }

void vector_out(Vec3 v) { std::cout << ' ' << v.x << ' ' << v.y << ' ' << v.z; }

struct Value : apt::Value {
    explicit Value(apt::Value p) : apt::Value(p) {}
    Value field(const char* label) const { return Value(apt::Value::field(label)); }
    Name name() const { return as<Name>(PropKind::Name); }
    std::string text() const { return str_get(as<ScriptArray>(PropKind::Str)); }
    template<class F> void each(F&& f) const {
        for (int32_t i = 0, n = array().num; i < n; ++i) f(Value(element(i)));
    }
};

Value prop(const Object* o, const char* field) { return Value(apt::property(o, field)); }

double brush_distance(Object* volume, Vec3 point) {
    auto* brush = prop(volume, "CollisionComponent").object();
    const auto origin = prop(volume, "Location").as<Vec3>(PropKind::Struct);
    const auto r = prop(volume, "Rotation").as<Rot3>(PropKind::Struct);
    require(!r.yaw && !r.pitch && !r.roll, "plane fixture assumes translation only");
    point = {point.x - origin.x, point.y - origin.y, point.z - origin.z};
    double nearest = std::numeric_limits<double>::infinity();
    prop(brush, "BrushAggGeom").field("ConvexElems").each([&](auto elem) {
        double largest = -std::numeric_limits<double>::infinity();
        elem.field("FacePlaneData").each([&](auto plane) {
            struct Plane { float w, x, y, z; };
            const auto v = plane.template as<Plane>(PropKind::Struct);
            const double d = double(v.x) * point.x + double(v.y) * point.y +
                             double(v.z) * point.z - v.w;
            largest = std::max(largest, d);
        });
        if (largest != -std::numeric_limits<double>::infinity()) nearest = std::min(nearest, largest);
    });
    require(nearest != std::numeric_limits<double>::infinity(), "missing brush planes " + volume->path());
    return nearest;
}

void graph(const ScenarioFrame& f) {
    auto* streaming = streaming_instance();
    auto& w = *f.world;
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
    for (const auto& pkg : f.linker->packages()) {
        const auto& name = pkg->name();
        if (name.rfind(prefix, 0) != 0) continue;
        for (size_t i = 1; i <= pkg->exports().size(); ++i) {
            auto* o = f.linker->resolve(pkg.get(), int32_t(i));
            if (!o || !o->props || !o->cls) continue;
            const auto& cls = o->cls->path();
            if (cls.find("Seq") == std::string::npos && cls.find("Interp") == std::string::npos &&
                cls.find("Volume") == std::string::npos && cls.find("Trigger") == std::string::npos &&
                cls.find("PathNode") == std::string::npos && cls != "Engine.PlayerStart" &&
                cls != "Engine.WorldInfo" && cls != "Engine.LevelStreamingKismet" &&
                cls != "Engine.CylinderComponent" && cls != "Engine.CameraActor") continue;
            const auto key = name.substr(prefix.size()) + ' ' + std::to_string(i);
            std::cout << "graph node " << key << ' ' << cls << ' ' << o->path() << '\n';
            prop(o, "OutputLinks").each([&](auto out) {
                std::cout << "graph out " << key << ' ' << std::quoted(out.field("LinkDesc").text()) << ' '
                          << out.field("ActivateDelay").template as<float>(PropKind::Float);
                out.field("Links").each([&](auto link) {
                    if (auto* to = link.field("LinkedOp").object())
                        std::cout << ' ' << id(to) << ' ' << link.field("InputLinkIdx").template as<int32_t>(PropKind::Int);
                });
                std::cout << '\n';
            });
            prop(o, "VariableLinks").each([&](auto var) {
                std::cout << "graph var " << key << ' ' << std::quoted(var.field("LinkDesc").text());
                var.field("LinkedVariables").each([&](auto ref) { std::cout << ' ' << id(ref.object()); });
                std::cout << '\n';
            });
            prop(o, "Levels").each([&](auto row) {
                auto name = row.field("LevelName").name();
                if (name.none()) name = w.get_name(row.field("Level").object(), "PackageName");
                std::cout << "graph levels " << key << ' ' << names().str(name) << '\n';
            });
            for (const char* field : {"LevelNames", "StreamingLevels", "EditorStreamingVolumes"})
                prop(o, field).each([&](auto row) {
                    std::cout << "graph " << field << ' ' << key << ' ';
                    if (row.property->pk == PropKind::Name) std::cout << names().str(row.name());
                    else std::cout << id(row.object());
                    std::cout << '\n';
                });
            for (const char* field : {"EventName", "VarName", "FindVarName", "PackageName", "ObjValue",
                                      "Originator", "CollisionComponent", "PostLoadedChapter", "newPhysics",
                                      "LoadChapterName", "PawnPhysics", "bShouldBlockOnLoad", "bOpen",
                                      "AutoCloseCount", "CurrentCloseCount", "bIsSkippable", "bHidePlayer",
                                      "bLooping", "bValue", "FadeTime", "Duration", "InterpLength", "BlendTime",
                                      "Location", "Rotation", "CollisionHeight", "CollisionRadius"}) {
                const auto p = prop(o, field);
                if (!p.property || !p.data) continue;
                std::cout << "graph field " << key << ' ' << field;
                switch (p.property->pk) {
                    case PropKind::Name: std::cout << ' ' << std::quoted(names().str(p.name())); break;
                    case PropKind::Object: case PropKind::Component: std::cout << ' ' << id(p.object()); break;
                    case PropKind::Int: std::cout << ' ' << p.as<int32_t>(PropKind::Int); break;
                    case PropKind::Bool: std::cout << ' ' << bool_get(p.property, p.data); break;
                    case PropKind::Byte: std::cout << ' ' << int(p.as<uint8_t>(PropKind::Byte)); break;
                    case PropKind::Float: std::cout << ' ' << p.as<float>(PropKind::Float); break;
                    case PropKind::Struct:
                        if (std::string(field) == "Location") vector_out(p.as<Vec3>(PropKind::Struct));
                        else if (std::string(field) == "Rotation") {
                            auto r = p.as<Rot3>(PropKind::Struct);
                            std::cout << ' ' << r.pitch << ' ' << r.yaw << ' ' << r.roll;
                        }
                        break;
                    default: break;
                }
                std::cout << '\n';
            }
        }
    }
    auto* manager = w.get_object(f.game->game, "MyCheckPointManager");
    for (int n : {13, 14, 15}) {
        require(w.load_chapter(manager, uint8_t(n)), "chapter config could not resolve index " + std::to_string(n));
        std::cout << "graph chapter P " << n << ' ' << w.chapter_travel().map << ' '
                  << w.chapter_travel().chapter << '\n';
    }
    const Vec3 probes[] = {{-47383.53515625f, -15982.4140625f, 600.7721557617188f},
                           {-47371.02734375f, -15800.154296875f, 598.481201171875f},
                           {-42365.0078125f, -9051.359375f, 998.34033203125f},
                           {-41936.8515625f, -8850.40625f, 942.7474365234375f},
                           {-41575.80078125f, -9525.9521484375f, 1478.69873046875f}};
    for (int i = 0; i < 5; ++i) {
        const auto p = probes[i];
        double margin = std::numeric_limits<double>::infinity();
        std::cout << "graph volumes P " << i;
        for (int v = 49; v <= 63; ++v) {
            const auto side = brush_distance(exported(f, map, v), p);
            if (side <= 0.) std::cout << ' ' << v;
            margin = std::min(margin, std::abs(side));
        }
        std::cout << '\n' << "graph margin P " << i << ' ' << margin << '\n';
        std::cout << "graph coverage P " << i;
        for (const auto& coverage : streaming->coverage_at(p)) std::cout << ' ' << coverage.name;
        std::cout << '\n';
    }
    auto* exit = exported(f, map, 171);
    for (Vec3 point : {Vec3{-43410.f, -13018.f, 946.f}, Vec3{-43410.f, -13258.f, 946.f}})
        std::cout << "graph distance P 171 " << brush_distance(exit, point) << '\n';
}

int count(const ScenarioFrame& f, const std::string& package, int n) {
    return prop(exported(f, package, n), "ActivateCount").as<int32_t>(PropKind::Int);
}

int triggers(const ScenarioFrame& f, const std::string& package, int n) {
    return prop(exported(f, package, n), "TriggerCount").as<int32_t>(PropKind::Int);
}

void contact(const ScenarioFrame& f, Vec3 point) {
    // A checked placement isolates the authored overlap from navigation.
    // No Kismet impulse or Matinee completion is injected.
    auto& w = *f.world;
    require(actor_checked_far_move(w, f.game->pawn, point), "collision refused probe placement");
    tick_actor_collision(w, f.game->pawn);
}

void route(ScenarioOptions& opt, Host& host) {
    constexpr int intro = 310, second = 359;
    const auto dock = prefix + "Dock_01", side = dock + "_S", wh = prefix + "WH_01";
    const auto cin211 = prefix + "Cin_211", cin212 = prefix + "Cin_212", cin214 = prefix + "Cin_214";
    int stage = 0, last = 0;
    opt.chapter_arrival = 13;
    opt.ticks = 4200;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& w = *f.world;
        auto* stream = streaming_instance();
        auto act = [&](int id) { return count(f, map, id); };
        auto advance = [&](const char* label) {
            std::cout << "witness route " << stage << ' ' << f.frame << ' ' << label << '\n';
            ++stage;
            last = f.frame;
        };
        switch (stage) {
        case 0:
            if (!count(f, cin211, intro)) break;
            require(act(121) == 1 && act(119) == 1 && act(120) == 1 && act(124) == 1 &&
                    act(107) == 1 && act(112) == 1 && act(118) == 1 && act(103) == 1 &&
                    triggers(f, map, 126) == 1, "opening did not use the authored chapter chain");
            require(stream->level_visible(dock) && stream->level_visible(side) &&
                    stream->level_visible(cin211) && act(109) == 0 &&
                    count(f, cin211, 309) == 0 && w.get_bool(f.game->pawn, "bInLondon"),
                    "opening streams, idle latch or London form incorrect");
            advance("chapter event, wait, checkpoint, audio, Walking, intro and London pawn");
            break;
        case 1: {
            if (!act(117)) break;
            require(prop(exported(f, map, 156), "bValue").as<int32_t>(PropKind::Int) == 1 &&
                    count(f, cin211, intro) == 1 && count(f, cin211, 309) == 1 &&
                    count(f, cin211, 304) == 1 && act(116) == 0,
                    "Cin_211 terminal did not latch idle or leaked Cin_212 cleanup");
            const auto pose = w.get_vec(f.game->pawn, "Location");
            const auto spawn = w.get_vec(exported(f, map, 85), "Location");
            require(pose.x - spawn.x > 300.f, "Cin_211 movement track did not drive the live pawn");
            contact(f, w.get_vec(exported(f, side, 519), "Location"));
            advance("Cin_211 moved live pawn, completed once, marker ran once, idle latched");
            break;
        }
        case 2:
            if (!count(f, side, 356)) break;
            contact(f, w.get_vec(exported(f, side, 521), "Location"));
            advance("ambient first actor overlap");
            break;
        case 3:
            if (!count(f, side, 357)) break;
            contact(f, {-43410.f, -13018.f, 946.f});
            require(triggers(f, map, 135) == 0, "brush origin incorrectly triggered docks exit");
            contact(f, {-43410.f, -13258.f, 946.f});
            advance("ambient second overlap and exact docks brush");
            break;
        case 4:
            if (stream->level_loaded(dock) || stream->level_loaded(side) || stream->level_loaded(wh)) break;
            require(act(115) == 1 && w.get_bool(exported(f, map, 56), "bDisabled") &&
                    w.get_bool(exported(f, map, 57), "bDisabled"), "wrong docks unload");
            // Position the streaming camera before touching the checkpoint.
            // Coverage and async adoption still use the authored WorldInfo.
            stream->set_view_location(w.get_vec(exported(f, map, 169), "Location"));
            advance("P:135 disabled only dock volumes and unloaded docks");
            break;
        case 5:
            if (!stream->level_visible(cin212)) break;
            contact(f, w.get_vec(exported(f, map, 170), "Location"));
            advance("independent Trigger_2 contact");
            break;
        case 6:
            if (!act(108) || f.frame - last < 5) break;
            require(act(104) == 0 && act(109) == 0, "Trigger_2 incorrectly starts 212");
            contact(f, w.get_vec(exported(f, map, 169), "Location"));
            advance("Trigger_1 contact");
            break;
        case 7:
            if (!count(f, cin212, second)) break;
            require(act(109) == 1 && act(104) == 1 && act(116) == 0 &&
                    triggers(f, map, 134) == 1, "checkpoint did not start Cin_212");
            advance("PathNode_17 checkpoint triggered Cin_212");
            break;
        case 8:
            if (!act(123)) break;
            require(w.get_bool(exported(f, map, 52), "bDisabled") &&
                    w.get_bool(exported(f, map, 54), "bDisabled") &&
                    !w.get_bool(exported(f, map, 55), "bDisabled"), "wrong Cin_212 volumes");
            advance("Cin212Done disabled exactly two volumes");
            break;
        case 9:
            if (stream->level_loaded(cin212)) break;
            require(act(116) == 1, "Cin_212 left without the authored unload");
            stream->set_view_location({-41575.80078125f, -9525.9521484375f, 1478.69873046875f});
            advance("Cin_212 unloaded after its completion");
            break;
        case 10:
            if (!stream->level_visible(cin214)) break;
            contact(f, w.get_vec(exported(f, cin214, 626), "Location"));
            advance("Cin_214 trigger contact");
            break;
        }
        return true;
    };
    ScenarioStats stats;
    const int result = run_scenario(host, opt, &stats);
    require(!result && host.no_reopens && host.saved && !stats.script_error_groups &&
            stage == 11 && stats.travel_map == "Chapter2_W1_P" &&
            stats.travel_chapter == "C2_L_Tundra" && stats.travel_chapter_index == 15,
            "Docks progression failed at stage " + std::to_string(stage));
    std::cout << "witness route 11 " << stats.ticks_done << " Tundra travel boundary\n";
}

void admission(ScenarioOptions opt, int chapter) {
    opt.chapter_arrival = chapter;
    opt.ticks = 18;
    opt.save_dir.clear();
    int accepted = -1;
    Object* initial_pawn = nullptr;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        if (f.frame == 0) initial_pawn = f.game->pawn;
        if (f.frame != 17) return true;
        accepted = triggers(f, map, 126);
        const auto* pawn = f.game->pawn;
        require(count(f, map, 120) == 1 && count(f, map, 113) == 1 && count(f, map, 114) == 1,
                "ordinary Loaded and Visible was not independent");
        require(pawn && initial_pawn != pawn && f.world->get_bool(f.game->pawn, "bInLondon") &&
                f.world->get_byte(f.game->game, "AliceArcheTypeID") == 0 &&
                names().str(pawn->archetype->name) == "ArcheType_AliceLondon",
                "SwitchLand did not replace Wonderland with the cooked London pawn");
        if (chapter == 13) {
            require(count(f, map, 119) == 1 && count(f, map, 103) == 1, "same-ID path did not finish");
            unsigned live_pawns = 0;
            for (auto* a : f.world->actors())
                if (f.world->is_live(a) && a->is_a(f.linker->find_class("AliceGame.AlicePawn"))) ++live_pawns;
            require(live_pawns == 1, "same-ID SwitchLand spawned another pawn");
            std::cout << "witness archetype 1 0 replaced-with-cooked-archetype 1\n"
                         "witness archetype 0 0 live-pawns 1\n";
        } else {
            require(!count(f, map, 121) && !count(f, map, 103), "ordinary lane synthesized chapter event");
        }
        return false;
    };
    Host host;
    ScenarioStats stats;
    require(!run_scenario(host, opt, &stats) && !stats.script_error_groups && host.no_reopens &&
            accepted == (chapter == 13), "unexpected chapter event admission");
    std::cout << "witness admission " << chapter << ' ' << accepted << '\n';
}

void visibility(ScenarioOptions opt, int physics, bool test_rows) {
    using Row = Streaming::VisibilityRow;
    opt.save_dir.clear();
    opt.ticks = 50;
    int seen = 0;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& world = *f.world;
        auto* stream = streaming_instance();
        auto* wait = exported(f, map, 124);
        const auto name = prefix + "Cin_211";
        auto* level = f.linker->find(name + ".TheWorld.PersistentLevel");
        if (f.frame == 0) {
            require(stream->visibility_row(prefix + "Cin_212") == Row::PackageOrWorldAbsent,
                    "absent package has visibility");
            require(stream->visibility_row(prefix + "Dock_01") == Row::Ready &&
                    stream->visibility_row(name) == Row::Ready, "initial cooked levels not ready");
            world.set_streamed_level_visible(level, false);
            require(stream->visibility_row(name) == Row::NotAssociated, "hidden level remained associated");
        }
        if (f.frame == 1) {
            // Ordinary SwitchLand ran on the first frame; hold the new pawn in
            // the selected mode and execute the real P:124 action.
            actor_set_physics(world, f.game->pawn, uint8_t(physics));
            require(world.kismet()->activate_input(wait, 0), "visibility gate did not activate");
        }
        if (f.frame >= 2 && !seen && prop(wait, "PawnPhysics").as<int32_t>(PropKind::Int) == physics) {
            require(world.get_byte(f.game->pawn, "Physics") == 0 && !count(f, map, 107), "held pawn or save incorrect");
            world.set_streamed_level_visible(level, true);
            seen = 1;
            return true;
        }
        if (seen == 1 && prop(wait, "PawnPhysics").as<int32_t>(PropKind::Int) == -1) {
            const int restored = world.get_byte(f.game->pawn, "Physics");
            require(restored == (physics == 10 ? 10 : 1) && !count(f, map, 107), "restore output order wrong");
            std::cout << "witness physics " << physics << " 0 " << restored << " -1\n";
            if (!test_rows) { seen = 3; return false; }
            // Use an authored nonvisible streaming row to distinguish a
            // committed association from outstanding visibility integration.
            require(level, "missing tested level");
            stream->set_view_location({-42365.f, -9051.f, 998.f});
            require(stream->request(name, false), "resident test request failed");
            seen = 2;
        }
        if (seen == 2 && !stream->level_visible(name)) {
            require(stream->visibility_row(name) == Row::NotAssociated, "hidden package mistaken for association");
            world.set_streamed_level_visible(level, true);
            require(stream->visibility_row(name) == Row::IntegrationPending, "pending integration unobserved");
            world.set_streamed_level_visible(level, false);
            std::cout << "witness row package_or_world_absent\n"
                         "witness row not_in_world_levels\n"
                         "witness row visibility_integration_pending\n"
                         "witness row ready\n";
            seen = 3;
            return false;
        }
        return true;
    };
    Host host;
    ScenarioStats stats;
    require(!run_scenario(host, opt, &stats) && !stats.script_error_groups && host.no_reopens &&
            seen == 3, "visibility fixture did not finish");
}

} // namespace

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::string lane = argv[1], mode = argv[2];
    const char* packages = std::getenv("AMR_CH2_PACKAGES");
    const char* coalesced = std::getenv("AMR_CH2_COALESCED");
    const char* manifest = std::getenv("AMR_CH2_NATIVE_RETENTION");
    const char* save = std::getenv("AMR_CH2_SAVE");
    require(mode == "retained" || mode == "nrm1", "unknown package mode");
    if (!packages || !coalesced || !save || (mode == "nrm1" && !manifest)) return 77;
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.levels = {map};
    opt.start = "playerstart";
    opt.save_dir = save;
    opt.kismet_trace = true;
    opt.retail_extent = true;
    opt.stock_streaming_kismet = true;
    opt.collision_cache_disabled = true;
    opt.release_packages = mode == "nrm1";
    if (opt.release_packages) opt.native_retention_file = manifest;
    Host host;
    ScenarioStats stats;
    bool complete = false;
    if (lane == "graph") {
        opt.ticks = 36;
        opt.frames.begin = [&](const ScenarioFrame& f, float*) {
            if (f.frame == 0)
                for (const char* suffix : {"Cin_212", "Cin_214", "MMRoad_01", "MMRoad_01_S", "MMint_01_S"})
                    require(streaming_instance()->request(prefix + suffix, true), "graph stream request");
            if (f.frame != 10) return true;
            graph(f);
            complete = true;
            return false;
        };
    } else if (lane == "route") {
        route(opt, host);
        return 0;
    } else if (lane == "contracts") {
        for (const int chapter : {13, 15, -1}) admission(opt, chapter);
        for (const int physics : {1, 2, 10}) visibility(opt, physics, physics == 1);
        return 0;
    } else {
        throw std::runtime_error("unknown fixture lane");
    }
    const auto result = run_scenario(host, opt, &stats);
    require(result == 0 && host.no_reopens && stats.script_error_groups == 0, "scenario failed");
    require(complete, "fixture did not complete");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ch2-docks: " << e.what() << '\n';
    return 1;
}
