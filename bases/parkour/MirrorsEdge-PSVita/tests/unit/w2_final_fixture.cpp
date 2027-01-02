#include "core/game.h"
#include "core/kismet.h"
#include "core/npc_projectile.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/world.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using namespace amr;

namespace {
constexpr const char* map = "Chapter1_W2_P";
constexpr const char* cine = "Chapter1_W2_Cin_1102";
constexpr const char* smelt4 = "Chapter1_W2_SMELT_04_S";

struct Host : ScenarioHost {
    bool zero_reopens = false, wrote_save = false;
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& line) override {
        if (line == "gameplay package reopens 0") zero_reopens = true;
        if (line.find("checkpoint write OK") != std::string::npos) wrote_save = true;
        std::cout << line << '\n';
    }
    void error(const std::string& line) override { std::cerr << line << '\n'; }
};

struct Movie : BinkMovieBackend {
    int starts = 0, stops = 0;
    bool running = false;
    std::string name;
    bool start(const std::string& value) override {
        ++starts;
        name = value;
        return running = true;
    }
    bool playing() override { return running; }
    void stop() override { ++stops; running = false; }
};

void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

Object* export_at(const ScenarioFrame& f, const char* package, int index) {
    for (const auto& p : f.linker->packages())
        if (p->name() == package) return f.linker->resolve(p.get(), index);
    return nullptr;
}

int32_t get_int(World& w, Object* o, const char* field, int row = 0) {
    const auto* p = w.prop_of(o, field);
    require(o && o->props && p && p->pk == PropKind::Int && row < p->array_dim,
            std::string("missing integer ") + field);
    int32_t n;
    std::memcpy(&n, o->props + p->offset + row * p->elem_size, sizeof n);
    return n;
}

int activate_count(const ScenarioFrame& f, const char* package, int index) {
    auto* o = export_at(f, package, index);
    return o ? get_int(*f.world, o, "ActivateCount") : 0;
}

void assert_no_errors(const ScenarioFrame& f) {
    for (const auto& [message, count] : f.world->event_errors())
        std::cerr << "script error " << count << " " << message << '\n';
    require(f.world->event_errors().empty(), "world emitted script errors");
}

void touch(const ScenarioFrame& f, const char* package, int index) {
    auto* event = export_at(f, package, index);
    auto* originator = f.world->get_object(event, "Originator");
    require(event && originator && f.world->kismet()->touch_check(event, originator, f.game->pawn, true),
            "cooked touch not admitted");
}

struct Row {
    const Struct* type;
    const uint8_t* data;
    template <class T> T get(const char* field) const {
        T value{};
        auto* p = type->find_prop(names().make(field));
        if (p && p->elem_size == sizeof(T)) std::memcpy(&value, data + p->offset, sizeof(T));
        return value;
    }
};

std::vector<Row> rows(const Struct* type, const uint8_t* data, const char* field) {
    auto* p = type ? type->find_prop(names().make(field)) : nullptr;
    auto* inner = prop_inner(p);
    auto* row_type = prop_struct_type(inner);
    if (!p || !data || !row_type) return {};
    const auto& a = *reinterpret_cast<const ScriptArray*>(data + p->offset);
    std::vector<Row> result;
    for (int32_t i = 0; a.data && i < a.num; ++i)
        result.push_back({row_type, static_cast<const uint8_t*>(a.data) + size_t(i) * prop_element_stride(inner)});
    return result;
}

Object* spawned(const ScenarioFrame& f, const char* package, int id) {
    auto* factory = export_at(f, package, id);
    if (!factory) return nullptr;
    for (auto v : rows(factory->cls, factory->props, "VariableLinks")) {
        if (str_get(v.get<ScriptArray>("LinkDesc")) != "Spawned") continue;
        const auto vars = v.get<ScriptArray>("LinkedVariables");
        for (int32_t i = 0; i < vars.num; ++i) {
            auto* var = static_cast<Object* const*>(vars.data)[i];
            if (auto* object = f.world->get_object(var, "ObjValue")) return object;
            const auto name = f.world->get_name(var, "FindVarName");
            if (name.none()) continue;
            for (auto* candidate : f.world->kismet()->sequence_objects(factory->outer))
                if (f.world->get_name(candidate, "VarName") == name)
                    if (auto* object = f.world->get_object(candidate, "ObjValue")) return object;
        }
    }
    return nullptr;
}

void kill_factory_pawn(const ScenarioFrame& f, const char* package, int id) {
    auto* pawn = spawned(f, package, id);
    require(pawn && f.world->is_live(pawn), "factory did not spawn a live pawn: " + std::to_string(id));
    if (f.world->kismet()->notify_death(pawn, f.game->pawn) == 0) {
        for (const auto& [frame, line] : f.world->kismet()->trace_lines())
            if (line.find("attach ") != std::string::npos) std::cerr << line << '\n';
        throw std::runtime_error("spawned pawn has no death binding: " + std::to_string(id) + " " + pawn->path());
    }
    require(f.world->destroy(pawn), "could not retire test pawn");
}

void assembly(ScenarioOptions& opt, Host& host) {
    constexpr const char* npc = "Chapter1_W2_ASSEM_NPC";
    constexpr const char* arena = "Chapter1_W2_ASSEM_01_S";
    int phase = 0;
    bool finished = false;
    opt.ticks = 1800;
    opt.frames.ui_input = [](const ScenarioFrame& f) {
        if (f.frame % 30 == 29) f.world->ui().set_buttons(ui_button(UiButton::Back));
        return true;
    };
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto* stream = streaming_instance();
        auto& world = *f.world;
        auto count = [&](int id) { return activate_count(f, npc, id); };
        auto alive = [&](std::initializer_list<int> ids) {
            for (int id : ids) if (!world.is_live(spawned(f, npc, id))) return false;
            return true;
        };
        auto defeat = [&](std::initializer_list<int> ids) { for (int id : ids) kill_factory_pawn(f, npc, id); };
        if (f.frame == 0) {
            require(stream->request(arena, true) && stream->request(npc, true), "Assembly streaming request failed");
        }
        if (phase == 0 && stream->level_visible(arena) && stream->level_visible(npc)) {
            touch(f, arena, 532);
            ++phase;
        }
        if (phase == 1 && alive({3018, 3019, 3023}) && count(3043) == 1 && activate_count(f, arena, 489) > 0) {
            require(count(3094) == 1 && count(3157) == 0, "Assembly fallback replayed the one-pass gate");
            defeat({3018, 3019, 3023});
            ++phase;
        }
        if (phase == 2 && alive({3020, 3021}) && count(3040) == 1 && count(3041) == 1) {
            require(count(3157) == 3 && count(3109) == 1, "Assembly platform 1 did not count to three");
            defeat({3020, 3021});
            ++phase;
        }
        if (phase == 3 && alive({3017, 3022, 3024, 3025, 3029}) && count(3037) == 1 && count(3042) == 1 && count(3046) == 1) {
            require(count(3158) == 2 && count(3108) == 1 && count(3093) == 1,
                    "Assembly platform 2 or third-wave delay did not run");
            for (int id : {3026, 3027, 3028, 3030}) require(count(id) == 0, "wrong shield-grunt factory pin");
            defeat({3017, 3022, 3024, 3025, 3029});
            ++phase;
        }
        if (phase == 4 && count(3159) == 5 && count(3107) == 1) ++phase;
        if (phase == 5 && !stream->level_loaded(npc) && activate_count(f, map, 529) > 0) {
            require(activate_count(f, arena, 507) == 1 && activate_count(f, map, 574) == 1 &&
                    world.chapter_travel().map.empty(), "Assembly did not separate outro/save/unload from travel");
            assert_no_errors(f);
            std::cout << "w2final witness assembly 3/2/5 Gate3136 one pass, outro, save and unload, no chapter travel\n";
            ++phase;
            // Stop on the cooked milestone, not the physical writer's race
            // with the fixture. The scenario drains outstanding writes.
            finished = true;
            return false;
        }
        return true;
    };
    ScenarioStats stats;
    require(run_scenario(host, opt, &stats) == 0 && host.zero_reopens && stats.script_error_groups == 0 &&
            finished && host.wrote_save, "Assembly did not qualify, last phase " + std::to_string(phase));
}

Object* attached_origin(const ScenarioFrame& f, const char* package, int id) {
    auto* event = export_at(f, package, id);
    if (!event) return nullptr;
    if (auto* origin = f.world->get_object(event, "Originator")) return origin;
    const auto duplicates = Row{event->cls, event->props}.get<ScriptArray>("DuplicateEvts");
    if (!duplicates.num || !duplicates.data) return nullptr;
    return f.world->get_object(static_cast<Object**>(duplicates.data)[0], "Originator");
}

void smeltery(ScenarioOptions& opt, Host& host) {
    constexpr const char* s1 = "Chapter1_W2_SMELT_01_S", *h1 = "Chapter1_W2_SMELT_01_NPC_H";
    constexpr const char* s2 = "Chapter1_W2_SMELT_02_S", *h2 = "Chapter1_W2_SMELT_02_NPC_H";
    constexpr const char* c2 = "Chapter1_W2_SMELT_02_NPC_C", *s3 = "Chapter1_W2_SMELT_03_S";
    constexpr const char* n3 = "Chapter1_W2_SMELT_03_NPC", *n4 = "Chapter1_W2_SMELT_04_NPC";
    const std::initializer_list<const char*> initial = {s1, h1, s2, h2, s3, n3, smelt4, n4};
    int phase = 0, last = 0, ground = 0;
    std::vector<int> madcaps;
    bool finished = false;
    opt.ticks = 2500;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& world = *f.world;
        auto& k = *world.kismet();
        auto* stream = streaming_instance();
        auto count = [&](const char* p, int id) { return activate_count(f, p, id); };
        auto alive = [&](const char* p, std::initializer_list<int> ids) {
            for (int id : ids) if (!world.is_live(spawned(f, p, id))) return false;
            return true;
        };
        auto defeat = [&](const char* p, std::initializer_list<int> ids) {
            for (int id : ids) kill_factory_pawn(f, p, id);
        };
        auto advance = [&] { last = f.frame; ++phase; };
        auto origin_event = [&](const char* pkg, int id) {
            auto* ev = export_at(f, pkg, id);
            auto* origin = world.get_object(ev, "Originator");
            require(k.activate_event(ev, origin, f.game->pawn), "fixture event refused " + std::to_string(id));
        };
        if (f.frame == 0)
            for (auto* p : initial) require(stream->request(p, true), std::string("streaming request ") + p);
        switch (phase) {
        case 0:
            if (!std::all_of(initial.begin(), initial.end(), [&](const char* p) { return stream->level_visible(p); })) break;
            touch(f, s1, 2514);
            advance();
            break;
        case 1:
            if (!alive(h1, {2614, 2615})) break;
            require(count(s1, 2460) == 1 && count(s1, 2437) == 1 && count(s1, 2438) == 0,
                    "bridge did not drive its Wake_Eyepot key");
            touch(f, h1, 2788);
            advance();
            break;
        case 2:
            if (f.frame - last < 15) break;
            defeat(h1, {2614});
            advance();
            break;
        case 3:
            if (f.frame - last < 60 || !alive(h1, {2615, 2616, 2622, 2626})) break;
            require(count(h1, 2746) == 1 && count(h1, 2689) == 0, "first-death branch or premature round finish");
            defeat(h1, {2615, 2616, 2622, 2626});
            advance();
            break;
        case 4:
            if (count(h1, 2689) != 1) break;
            require(count(h1, 2745) == 5 && count(h1, 2744) == 0, "wrong round 1 count");
            touch(f, h1, 2789);
            advance();
            break;
        case 5:
            if (f.frame - last < 70 || !alive(h1, {2613, 2617})) break;
            defeat(h1, {2613, 2617});
            advance();
            break;
        case 6:
            if (count(h1, 2688) != 1) break;
            require(count(h1, 2744) == 2, "wrong round 2 count");
            touch(f, map, 725);
            advance();
            break;
        case 7:
            if (!alive(h2, {2593, 2594, 2597, 2602}) || f.frame - last < 240) break;
            require(!stream->level_loaded(h1) && count(s2, 3194) == 1, "hot ambush or SMELT_01 cleanup missing");
            defeat(h2, {2593, 2594, 2597, 2602});
            advance();
            break;
        case 8:
            if (count(map, 534) != 1) break;
            require(count(h2, 2694) == 4 && count(h2, 2649) == 1, "wrong hot ambush count");
            origin_event(s2, 3267);
            advance();
            break;
        case 9:
            if (count(map, 629) != 1) break;
            require(count(s2, 3263) == 1, "cooling did not enter the visibility wait");
            // Supply a view-demand lease remotely, where the fixture keeps
            // Alice out of the assembled encounter and its other touch volumes.
            if (!stream->level_visible(c2)) require(stream->request(c2, true), "cold NPC visible demand failed");
            advance();
            break;
        case 10:
            if (!stream->level_visible(c2) ||
                get_int(world, export_at(f, c2, 5220), "TriggerCount") != 1) break;
            require(!stream->level_loaded(h2) && count(s2, 3200) == 1, "cold receiver ran before changeover");
            require(count(c2, 5177) == 0 && count(c2, 5178) == 0, "cold counters were prefilled");
            touch(f, c2, 5257);
            touch(f, c2, 5255);
            touch(f, n4, 3908);
            advance();
            break;
        case 11:
            if (f.frame - last < 140 || !alive(n4, {3528, 3529}) || !alive(c2, {4864})) break;
            require(count(c2, 5070) == 1, "cold ground draw did not start");
            // Supply genuine breakable-event notifications at the hive
            // origins rather than incrementing the arena counters directly.
            for (int id : {5203, 5204}) {
                auto* hive = attached_origin(f, c2, id);
                require(hive && k.notify_destroyed(hive) > 0, "hive breakable has no Destroyed event");
            }
            defeat(c2, {4864});
            defeat(n4, {3528, 3529});
            if (world.is_live(spawned(f, c2, 4859))) defeat(c2, {4859});
            else {
                auto* hive = attached_origin(f, c2, 5205);
                require(hive && k.notify_destroyed(hive) > 0, "alternate ground hive is not bound");
            }
            advance();
            break;
        case 12:
            if (f.frame - last > 70 && ground == 0)
                for (int factory : {4860, 4870}) if (world.is_live(spawned(f, c2, factory))) {
                    defeat(c2, {factory});
                    ground = 1;
                    last = f.frame;
                    break;
                }
            if (f.frame - last > 20 && ground == 1)
                for (int factory : {4857, 4858}) if (world.is_live(spawned(f, c2, factory))) {
                    defeat(c2, {factory});
                    ground = 2;
                    break;
                }
            if (count(n4, 3682) != 1 || count(c2, 5017) != 1 || count(c2, 5016) != 1) break;
            require(count(n4, 3828) == 2 && count(c2, 5177) == 3 && count(c2, 5178) == 3 &&
                    count(c2, 5068) == 1 && count(c2, 5069) == 1, "wrong cold or SMELT_04 counts");
            origin_event(smelt4, 3956);
            advance();
            break;
        case 13:
            if (count(n4, 3683) != 1) break;
            require(count(n4, 3826) == 0 && count(n4, 3714) == 1, "alternate valve fabricated the counter");
            origin_event(s3, 3246);
            advance();
            break;
        case 14:
            if (f.frame - last < 45) break;
            require(count(s3, 3203) == 1 && count(map, 536) == 0, "pad played or saved at the wrong point");
            touch(f, s3, 3253);
            advance();
            break;
        case 15:
            if (count(map, 472) != 1 || f.frame - last < 120) break;
            require(count(map, 536) == 1 && alive(n3, {2523}), "reverse-plus-save did not spawn Teapot EyePot");
            for (auto alternatives : {std::pair{2536, 2538}, std::pair{2544, 2546}, std::pair{2552, 2554}}) {
                int factory = world.is_live(spawned(f, n3, alternatives.first)) ? alternatives.first : alternatives.second;
                require(world.is_live(spawned(f, n3, factory)), "reverse-plus-save did not spawn Madcap");
                madcaps.push_back(factory);
            }
            touch(f, n3, 2799);
            defeat(n3, {madcaps[0]});
            advance();
            break;
        case 16: {
            if (f.frame - last < 60) break;
            const int reinforcement = world.is_live(spawned(f, n3, 2526)) ? 2526 : 2530;
            require(count(n3, 2685) == 1 && alive(n3, {reinforcement}), "first death did not draw one Madcap");
            defeat(n3, {madcaps[1], madcaps[2], 2523, reinforcement});
            advance();
            break;
        }
        case 17:
            if (count(s3, 3208) != 1 || stream->level_loaded(n3)) break;
            require(count(map, 575) == 1, "SMELT_03 did not clean up through the authored receiver");
            // Enable the actual SMELT_04 touch lanes and EyePot intro from
            // separate touch sources, as authored by the four route inputs.
            touch(f, n4, 3907);
            touch(f, n4, 3909);
            touch(f, smelt4, 3999);
            advance();
            break;
        case 18:
            if (f.frame - last < 45 || !alive(n4, {3522, 3523})) break;
            defeat(n4, {3522, 3523});
            advance();
            break;
        case 19:
            if (f.frame - last < 200 || !alive(n4, {3524, 3525, 3534, 3539}) ||
                count(n4, 3621) != 1 || count(n4, 3627) != 1) break;
            require(count(n4, 3827) == 2 && count(n4, 3681) == 0, "waste route finished before reinforcements");
            defeat(n4, {3524, 3525, 3534, 3539});
            require(count(n4, 3758) == 1 && count(n4, 3759) == 1, "lower hives were not turned on");
            for (int id : {3851, 3852}) {
                auto* hive = attached_origin(f, n4, id);
                require(hive && k.notify_destroyed(hive) > 0, "lower hive event binding missing");
            }
            advance();
            break;
        case 20:
            if (count(n4, 3681) != 1 || count(n4, 3680) != 1) break;
            require(count(n4, 3827) == 6 && count(n4, 3829) == 2 && world.chapter_travel().map.empty(),
                    "wrong SMELT_04 waste/lower arena counts");
            touch(f, s2, 3303);
            advance();
            break;
        case 21:
            if (stream->level_loaded(c2) || count(map, 614) != 1) break;
            require(count(map, 573) == 1, "SMELT_02 cold unload did not use the authored cleanup");
            assert_no_errors(f);
            std::cout << "w2final witness smeltery bridge, 5/2 rounds, hot four, cold visibility and quench, cold 3/3 and exit, "
                         "SMELT_03 pad/checkpoint/five/unload, SMELT_04 four routes\n";
            finished = true;
            return false;
        }
        return true;
    };
    ScenarioStats stats;
    require(run_scenario(host, opt, &stats) == 0 && host.zero_reopens && stats.script_error_groups == 0 && finished,
            "Smeltery did not qualify, last phase " + std::to_string(phase));
}

const std::vector<std::string> wing_packages = {
    "SMELT_01_S", "SMELT_01_NPC_H", "SMELT_02_S", "SMELT_02_NPC_H", "SMELT_02_NPC_C",
    "SMELT_03_S", "SMELT_03_NPC", "SMELT_04_S", "SMELT_04_NPC",
    "ASSEM_In_S", "ASSEM_01_S", "ASSEM_NPC", "ASSEM_02_S", "ASSEM_03_S", "Cin_1101", "Cin_1102"
};

void graph(ScenarioOptions& opt, Host& host) {
    bool finished = false;
    opt.ticks = 36;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto* stream = streaming_instance();
        if (f.frame == 0)
            for (const auto& pkg : wing_packages)
                require(stream->request("Chapter1_W2_" + pkg, true), "graph stream request " + pkg);
        if (f.frame != 35) return true;
        auto& world = *f.world;
        for (const auto& pkg : wing_packages)
            require(stream->level_visible("Chapter1_W2_" + pkg), "graph package not visible " + pkg);
        for (const auto& package : f.linker->packages()) {
            if (package->name().rfind("Chapter1_W2_", 0) != 0) continue;
            const std::string pkg = package->name().substr(12);
            if (pkg != "P" && std::find(wing_packages.begin(), wing_packages.end(), pkg) == wing_packages.end()) continue;
            for (size_t export_id = 1; export_id <= package->exports().size(); ++export_id) {
                auto* node = f.linker->resolve(package.get(), int32_t(export_id));
                if (!node || !node->props || !node->cls) continue;
                const auto cls = node->cls->path();
                if (cls.find("Seq") == std::string::npos && cls.find("Interp") == std::string::npos &&
                    cls.find("AimSwitch") == std::string::npos && cls.find("GFx") == std::string::npos) continue;
                const auto row = Row{node->cls, node->props};
                const auto prefix = pkg + ' ' + std::to_string(export_id);
                std::cout << "graph node " << prefix << ' ' << cls << ' '
                          << (node->outer ? node->outer->export_index + 1 : 0) << '\n';
                for (auto out : rows(node->cls, node->props, "OutputLinks")) {
                    std::cout << "graph out " << prefix << ' ' << std::quoted(str_get(out.get<ScriptArray>("LinkDesc")))
                              << ' ' << out.get<float>("ActivateDelay");
                    for (auto link : rows(out.type, out.data, "Links"))
                        if (auto* to = link.get<Object*>("LinkedOp"))
                            std::cout << ' ' << to->export_index + 1 << ' ' << link.get<int32_t>("InputLinkIdx");
                    std::cout << '\n';
                }
                int pin = 0;
                for (auto in : rows(node->cls, node->props, "InputLinks")) {
                    auto* linked = in.get<Object*>("LinkedOp");
                    std::cout << "graph in " << prefix << ' ' << pin++ << ' '
                              << std::quoted(str_get(in.get<ScriptArray>("LinkDesc"))) << ' '
                              << in.get<float>("ActivateDelay") << ' ' << (linked ? linked->export_index + 1 : 0) << '\n';
                }
                for (auto var : rows(node->cls, node->props, "VariableLinks")) {
                    const auto array = var.get<ScriptArray>("LinkedVariables");
                    std::cout << "graph var " << prefix << ' ' << std::quoted(str_get(var.get<ScriptArray>("LinkDesc")));
                    for (int32_t j = 0; j < array.num; ++j)
                        if (auto* object = static_cast<Object* const*>(array.data)[j])
                            std::cout << ' ' << object->export_index + 1;
                    std::cout << '\n';
                }
                for (auto level : rows(node->cls, node->props, "Levels")) {
                    auto name = names().str(level.get<Name>("LevelName"));
                    if (auto* object = level.get<Object*>("Level"); name.empty() && object)
                        name = names().str(world.get_name(object, "PackageName"));
                    std::cout << "graph level " << prefix << ' ' << std::quoted(name) << '\n';
                }
                for (auto* field : {"EventName", "LoadChapterName", "MovieName", "ChapterName", "ValueB", "AutoCloseCount",
                                    "DamageLimit", "HealthStep", "Duration", "PlayRate", "DeathType", "Originator", "ObjValue", "FSCommand", "Movie", "VarName", "Factory"}) {
                    auto* p = node->cls->find_prop(names().make(field));
                    if (!p) continue;
                    std::cout << "graph field " << prefix << ' ' << field << ' ';
                    switch (p->pk) {
                    case PropKind::Name: std::cout << std::quoted(names().str(row.get<Name>(field))); break;
                    case PropKind::Str: std::cout << std::quoted(str_get(row.get<ScriptArray>(field))); break;
                    case PropKind::Int: std::cout << row.get<int32_t>(field); break;
                    case PropKind::Float: std::cout << row.get<float>(field); break;
                    case PropKind::Byte: std::cout << int(row.get<uint8_t>(field)); break;
                    case PropKind::Class: case PropKind::Object: {
                        auto* ref = row.get<Object*>(field);
                        if (std::string(field) == "Movie") std::cout << std::quoted(ref ? ref->path() : "");
                        else std::cout << (ref ? ref->export_index + 1 : 0);
                        break;
                    }
                    default: break;
                    }
                    std::cout << '\n';
                }
            }
        }
        assert_no_errors(f);
        finished = true;
        return false;
    };
    ScenarioStats stats;
    require(run_scenario(host, opt, &stats) == 0 && host.zero_reopens && stats.script_error_groups == 0 && finished,
            "static graph acquisition failed");
}

ScriptArray& array_field(Object* object, const char* field) {
    const auto* p = object->cls->find_prop(names().make(field));
    require(p && p->pk == PropKind::Array, std::string("missing array ") + field);
    return *reinterpret_cast<ScriptArray*>(object->props + p->offset);
}

void material_slots(const ScenarioFrame& f, Object* target) {
    auto& w = *f.world;
    auto* material_class = f.linker->find_class("Engine.MaterialInstanceConstant");
    require(material_class, "missing cooked material instance class");
    auto* m0 = w.new_subobject(material_class, target);
    auto* m2 = w.new_subobject(material_class, target);
    auto* mesh = Row{target->cls, target->props}.get<Object*>("SkeletalMeshComponent");
    require(mesh, "missing AimSwitch skeletal mesh");
    auto& overrides = array_field(mesh, "Materials");
    auto& activation = array_field(target, "ActivateMaterials");
    array_resize(activation, 3, sizeof(Object*));
    auto** authored = static_cast<Object**>(activation.data);
    authored[0] = m0;
    authored[1] = nullptr;
    authored[2] = m2;
    array_resize(overrides, 3, sizeof(Object*));
    static_cast<Object**>(overrides.data)[1] = m0;
    const int health = get_int(w, target, "Health");
    const bool collides = w.get_bool(target, "bCollideActors");
    w.set_bool(target, "bDuplicateMaterials", false);
    require(w.event(target, "PlayDeathEffect"), "PlayDeathEffect native failed");
    auto** actual = static_cast<Object**>(overrides.data);
    require(actual[0] == m0 && actual[1] == m0 && actual[2] == m2, "material slots were packed or ignored");
    w.set_bool(target, "bDuplicateMaterials", true);
    require(w.event(target, "PlayDeathEffect"), "PlayDeathEffect duplicate failed");
    require(actual[0] && actual[0] != m0 && actual[0]->is_a(material_class) && actual[1] == m0 &&
            actual[2] && actual[2] != m2 && actual[2]->is_a(material_class), "material instances were not duplicated");
    require(get_int(w, target, "Health") == health && w.get_bool(target, "bCollideActors") == collides &&
            get_int(w, export_at(f, smelt4, 3960), "TriggerCount") == 0,
            "material native changed gameplay state");
}

void toggle_switch(const ScenarioFrame& f, Object* target, Object* toggle, int inputs) {
    auto pins = rows(toggle->cls, toggle->props, "InputLinks");
    require(pins.size() == 3, "cooked toggle does not have three inputs");
    for (size_t i = 0; i < pins.size(); ++i) {
        auto* p = pins[i].type->find_prop(names().make("bHasImpulse"));
        require(p && p->pk == PropKind::Bool, "toggle impulse property absent");
        bool_set(p, const_cast<uint8_t*>(pins[i].data) + p->offset, (inputs & (1 << i)) != 0);
    }
    require(f.world->call_with_object(target, names().make("OnToggle"), toggle, "OnToggle"),
            "cooked OnToggle did not run");
}

void aim(ScenarioOptions& opt, Host& host) {
    int start = -1;
    int damage_frames = 0, relief_frames = 0;
    bool finished = false;
    opt.ticks = 200;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& world = *f.world;
        if (f.frame == 0) require(streaming_instance()->request(smelt4, true), "SMELT_04_S request failed");
        if (!streaming_instance()->level_visible(smelt4)) return true;
        auto* target = export_at(f, smelt4, 7);
        auto state = [&] {
            const auto* frame = world.script_state(target);
            return frame && frame->state ? names().str(frame->state->name) : std::string{};
        };
        auto hp = [&] { return get_int(world, target, "Health"); };
        auto shot = [&](const char* path, bool miss) {
            auto* cls = f.linker->find_class(path);
            require(cls, std::string("missing projectile ") + path);
            auto* projectile = world.new_subobject(cls, f.game->pawn);
            const auto shape = actor_shape(world, target);
            require(shape.kind == ActorShape::Kind::Cylinder, "expected switch cylinder component");
            auto a = shape.location, b = a;
            a.x -= shape.half_extent.x + 10.f;
            b.x += shape.half_extent.x + 10.f;
            if (miss) a.y = b.y += shape.half_extent.y + 0.1f;
            world.set_vec(projectile, "LastLocation", a);
            world.set_vec(projectile, "Location", b);
            world.set_float(projectile, "Damage", 300.f);
            auto* component = shape.component;
            require(actor_component_line_hit(world, target, component, a, b) != miss, "fixture segment has wrong component admission");
            alice_projectile_aim_switch_contacts(world, projectile);
            require(world.get_bool(projectile, "bAITouch") != miss,
                    "component hit/miss did not produce the expected synthetic Touch: " + std::string(path) +
                    (miss ? " miss" : " hit") + " collide=" + std::to_string(world.get_bool(target, "bCollideActors")));
        };
        constexpr const char* pepper = "AliceGame.PepperGrinderPrimaryProjectile";
        if (start < 0) {
            auto* hatter = f.linker->find_class("AliceGame.AimSwitchActor_Hatter");
            require(hatter && get_int(world, hatter->cdo, "DamageLimit") == 20,
                    "Hatter class DamageLimit default changed");
            require(get_int(world, target, "DamageLimit") == 8 && hp() == 8 && state() == "Idle",
                    "placed AimSwitch 7 did not begin Idle at DamageLimit=8: " + state() + " hp " + std::to_string(hp()));
            material_slots(f, target);
            auto* toggle = world.new_subobject(f.linker->find_class("Engine.SeqAct_Toggle"), target);
            toggle_switch(f, target, toggle, 2);
            require(state() == "Unavailable", "Turn Off did not lock switch");
            toggle_switch(f, target, toggle, 6);
            require(state() == "Unavailable", "Toggle overrode Turn Off");
            shot(pepper, false);
            require(hp() == 8, "Unavailable accepted a shot");
            toggle_switch(f, target, toggle, 7);
            require(state() == "Idle", "Turn On did not take precedence");
            toggle_switch(f, target, toggle, 4);
            require(state() == "Unavailable", "Toggle did not turn an available switch off");
            toggle_switch(f, target, toggle, 4);
            require(state() == "Idle", "Toggle did not turn an unavailable switch on");
            shot(pepper, true);
            require(hp() == 8, "component miss dealt damage");
            shot("AliceGame.AliceProjectile", false);
            require(hp() == 8 && state() == "Idle", "non-PepperGrinder was admitted");
            shot(pepper, false);
            require(hp() == 7 && state() == "Damage", "PepperGrinder did not step once into Damage");
            start = f.frame;
        }
        if (state() == "Damage") ++damage_frames;
        if (state() == "Relief") {
            if (++relief_frames == 1) {
                shot(pepper, false);
                require(hp() == 7, "Relief admitted shot");
            }
        }
        if (f.frame > start && state() == "Idle") {
            require(hp() == 8 && get_int(world, target, "CurrentAnimPosPara") == 0 &&
                    damage_frames >= 89 && damage_frames <= 91 && relief_frames >= 29 && relief_frames <= 31,
                    "incorrect Damage to Relief to Idle timing");
            for (int i = 7; i >= 0; --i) {
                shot(pepper, false);
                require(hp() == i, "real Damage state lost a PepperGrinder shot");
            }
            require(state() == "Activate" && world.is_live(target), "Activate destroyed or did not activate switch");
            shot(pepper, false);
            require(hp() == 0, "Activate admitted a shot");
            require(get_int(world, export_at(f, smelt4, 3960), "TriggerCount") == 1,
                    "Activate did not trigger the cooked SeqEvent_Destroyed");
            assert_no_errors(f);
            std::cout << "w2final witness aim Damage " << damage_frames << " Relief " << relief_frames
                      << " DamageLimit 8 Destroyed 1 live 1 material slots 0/2\n";
            finished = true;
            return false;
        }
        return true;
    };
    ScenarioStats stats;
    require(run_scenario(host, opt, &stats) == 0 && host.zero_reopens && stats.script_error_groups == 0 && finished,
            "AimSwitch scenario failed");
}

void natural(const std::string& mode, ScenarioOptions& opt, Host& host, const std::string& package_dir) {
    const bool handoff = mode == "handoff";
    const std::string docks = "Chapter2_L1_P";
    bool arrived = false;
    Movie movie;
    if (handoff) {
        opt.follow_chapter_travel = true;
        opt.level_collision = 1;
        opt.collision_cache_disabled = true;
    }
    if (mode != "invalid") opt.bink_backend = &movie;
    int pulse = -1, delay_at = -1, travel_at = -1;
    bool acknowledged = false;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& world = *f.world;
        if (world.chapter_arrival() >= 0) {
            require(handoff && world.chapter_arrival() == 13 &&
                    world.world_info() && world.world_info()->package->name() == docks,
                    "LoadChapter did not deliver the chapter-13 latch to Docks");
            if (activate_count(f, "Chapter2_L1_Cin_211", 310) != 1) return true;
            auto* event = export_at(f, docks.c_str(), 126);
            require(event && get_int(world, event, "TriggerCount") == 1 &&
                    activate_count(f, docks.c_str(), 107) == 1,
                    "Docks arrival did not checkpoint before Cin_211");
            arrived = true;
            return false;
        }
        if (f.frame == 0) {
            auto* manager = world.get_object(f.game->game, "MyCheckPointManager");
            require(manager, "checkpoint manager missing");
            require(!world.load_chapter(manager, "Chapter2_L1_P", "LoadLastCheckPoint") &&
                    world.chapter_travel().map.empty() && !world.ui().title_continue(),
                    "sentinel with no written checkpoint selected a chapter");
            require(streaming_instance()->request(cine, true), "Cin_1102 request failed");
        }
        if (pulse == -1 && streaming_instance()->level_visible(cine)) {
            touch(f, cine, 1323);
            pulse = f.frame;
        }
        if (pulse != -1 && movie.starts && !acknowledged) {
            require(movie.name == "C1_1103" && activate_count(f, cine, 1311) == 1 &&
                    activate_count(f, cine, 1312) == 1 && activate_count(f, map, 539) == 0,
                    "Bink did not wait after both Matinees and before the save");
            if (mode == "skipped") world.kismet()->request_bink_skip();
            else if (mode == "stop")
                require(world.kismet()->activate_input(export_at(f, cine, 1313), 1), "Stop not admitted");
            else movie.running = false;
            acknowledged = true;
        }
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        if (delay_at < 0 && activate_count(f, map, 540) != 0) delay_at = f.frame;
        if (!f.world->chapter_travel().map.empty()) {
            travel_at = f.frame;
            assert_no_errors(f);
            const std::string terminal = mode == "skipped" || mode == "stop" ? "Skipped" : "Finished";
            int terminal_edges = 0;
            for (const auto& [frame, line] : f.world->kismet()->trace_lines()) {
                if (line.find(" out Engine.SeqAct_PlayBinkMovie SeqAct_PlayBinkMovie_2 ") == std::string::npos ||
                    line.find(" -> Engine.SeqAct_ActivateRemoteEvent ") == std::string::npos) continue;
                require(line.find('"' + terminal + '"') != std::string::npos, "wrong Bink terminal");
                ++terminal_edges;
            }
            require(terminal_edges == 1, "expected exactly one Bink terminal edge");
            require(get_int(*f.world, f.game->player_controller, "ChapterCompleted") == 1,
                    "cooked OnChapterCompleted did not record Chapter 1");
            for (const int index : {514, 539, 540, 515})
                require(activate_count(f, map, index) == 1, "wrong activation count for " + std::to_string(index));
            require(f.world->get_byte(export_at(f, map, 514), "ChapterName") == 0, "not the cooked ECC_Ch1 default");
            require(activate_count(f, cine, 1308) == 1, "movie terminal did not broadcast exactly once");
        }
        return true;
    };
    ScenarioStats stats;
    require(run_scenario(host, opt, &stats) == 0, "scenario failed");
    require(pulse >= 0 && host.zero_reopens && stats.script_error_groups == 0 && host.wrote_save,
            "finale did not touch, save, or close with zero script errors/reopens");
    require(movie.starts == (mode == "invalid" ? 0 : 1) &&
            movie.stops == (mode == "skipped" || mode == "stop" ? 1 : 0), "wrong backend state");
    require(delay_at >= 0 && travel_at - delay_at >= 30 && travel_at - delay_at <= 32,
            "chapter travel did not wait for the authored one-second delay");
    if (handoff) {
        require(arrived && stats.travel_map.empty(), "Docks handoff never started Cin_211");
        std::cout << "w2final witness handoff cooked LoadChapter(13), Docks chapter event, checkpoint and Cin_211\n";
        return;
    }
    require(stats.travel_map == "Chapter2_L1_P" && stats.travel_chapter == "C2_L_Docks" &&
            stats.travel_chapter_index == 13 && !stats.title_continue && !stats.title_new_game,
            "incorrect chapter travel receipt");
    std::string error;
    const auto package = Package::load_file(package_dir + '/' + stats.travel_map + ".upk",
                                            Package::Mode::kStream, &error);
    require(package && !package->exports().empty(), "destination package smoke: " + error);
    std::cout << "w2final witness " << mode << " touch " << pulse << " delay " << delay_at << " travel "
              << travel_at << " map " << stats.travel_map << " / " << stats.travel_chapter
              << " index " << int(stats.travel_chapter_index) << '\n';
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::string lane = argv[1], mode = argv[2];
    require(mode == "retained" || mode == "nrm1", "unknown package mode");
    const char* packages = std::getenv("AMR_W2_PACKAGES");
    const char* coalesced = std::getenv("AMR_W2_COALESCED");
    const char* manifest = std::getenv("AMR_W2_NATIVE_RETENTION");
    const char* save = std::getenv("AMR_W2_FINAL_SAVE_DIR");
    if (!packages || !coalesced || !save || (mode == "nrm1" && !manifest)) return 77;
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.levels = {map};
    opt.start = "playerstart";
    opt.ticks = 4200;
    opt.kismet_trace = true;
    opt.release_packages = mode == "nrm1";
    opt.level_collision = 2;
    if (const char* cache = std::getenv("AMR_W2_COLLISION")) opt.level_collision_cache_dir = cache;
    if (const char* cook = std::getenv("AMR_W2_FINAL_COOK_COLLISION")) opt.level_collision_cook_dir = cook;
    opt.save_dir = save;
    if (opt.release_packages) opt.native_retention_file = manifest;
    Host host;
    if (lane == "aim") aim(opt, host);
    else if (lane == "assembly") assembly(opt, host);
    else if (lane == "graph") graph(opt, host);
    else if (lane == "smeltery") smeltery(opt, host);
    else natural(lane, opt, host, packages);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "w2final: " << e.what() << '\n';
    return 1;
}
