#include "core/natives_engine.h"
#include "core/particle_source.h"
#include "core/actor_collision.h"
#include "core/checkpoint_store.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/player.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/sphinx/world_service.h"
#include "core/ui_bridge.h"
#include "core/world.h"
#include "sphinx_test_support.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <map>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using namespace amr;
namespace {
const std::string w3 = "Chapter2_W3_", coral = w3 + "P", ride = "Chapter3_L1_P";
const std::vector<std::string> sidecars = {
    "Cin_2101", "Cin_291", "Coral_01_NPC", "Coral_02_NPC", "Coral_03_NPC", "Coral_Hub_S",
    "Crypt_01_NPC", "Crypt_01_S", "Crypt_02_NPC", "Crypt_02_S", "Crypt_03_NPC", "Crypt_03_S",
    "Kelp_01_NPC", "Kelp_01_S", "Kelp_02_NPC", "Kelp_02b_S", "Kelp_04_NPC", "Kelp_Hub_S",
    "Ship_04_NPC", "Ship_04_S", "Ship_06_NPC", "Ship_06_S", "Ship_07_NPC", "Ship_09_S",
};

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

struct Host final : ScenarioHost {
    int reopens = 0, script_groups = 0, retention = 0, writes = 0;
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& row) override {
        if (row == "gameplay package reopens 0") ++reopens;
        if (row == "script error groups 0") ++script_groups;
        if (row.rfind("native retention: ", 0) == 0) ++retention;
        if (row.rfind("checkpoint write OK", 0) == 0) ++writes;
        std::cout << row << '\n';
    }
    void error(const std::string& line) override { std::cerr << line << '\n'; }
};

Object* object(const ScenarioFrame& f, const std::string& pkg, int index) {
    for (const auto& map : f.linker->packages())
        if (map->name() == pkg) return f.linker->resolve(map.get(), index);
    return nullptr;
}

int id(const Object* o) { return o ? o->export_index + 1 : 0; }

struct Value : apt::Value {
    explicit Value(apt::Value p) : apt::Value(p) {}
    Value field(const char* label) const { return Value(apt::Value::field(label)); }
    std::string name() const { return names().str(as<Name>(PropKind::Name)); }
    std::string text() const { return str_get(as<ScriptArray>(PropKind::Str)); }
    int integer() const { return as<int32_t>(PropKind::Int); }
    float real() const { return as<float>(PropKind::Float); }
    template<class F> void each(F fn) const {
        for (int32_t i = 0, n = array().num; i < n; ++i) fn(Value(element(i)));
    }
};

Value prop(const Object* o, const char* field) { return Value(apt::property(o, field)); }
int count(const Object* o) { return prop(o, "ActivateCount").integer(); }
int triggers(const Object* o) { return prop(o, "TriggerCount").integer(); }

void print_value(Value p) {
    switch (p.property->pk) {
    case PropKind::Name: std::cout << std::quoted(p.name()); break;
    case PropKind::Str: std::cout << std::quoted(p.text()); break;
    case PropKind::Object: case PropKind::Component: case PropKind::Class:
        std::cout << id(p.object());
        if (p.object()) std::cout << ' ' << std::quoted(p.object()->path());
        break;
    case PropKind::Int: std::cout << p.integer(); break;
    case PropKind::Bool: std::cout << bool_get(p.property, p.data); break;
    case PropKind::Byte: {
        const auto n = p.as<uint8_t>(PropKind::Byte);
        std::cout << int(n);
        if (p.property->ref && p.property->ref->kind == ObjKind::Enum) {
            const auto& values = static_cast<const Enum*>(p.property->ref)->values;
            if (n < values.size()) std::cout << ' ' << std::quoted(names().str(values[n]));
        }
        break;
    }
    case PropKind::Float: std::cout << p.real(); break;
    default: break;
    }
}

template<class T>
void param(Function* fn, uint8_t* data, const char* name, const T& value) {
    const auto* p = fn->find_prop(names().make(name));
    require(p && (p->prop_flags & CPF_Parm), std::string("missing parameter ") + fn->path() + "." + name);
    std::memcpy(data + p->offset, &value, sizeof value);
}

void native_load_chapter(const ScenarioFrame& f, uint8_t index) {
    auto& w = *f.world;
    Object* manager = w.get_object(f.game->game, "MyCheckPointManager");
    require(manager && w.event_parms(manager, "LoadChapter", [&](Function* fn, uint8_t* data) {
        for (const auto* p : fn->own_props) {
            if (!(p->prop_flags & CPF_Parm) || p->pk != PropKind::Byte) continue;
            std::memcpy(data + p->offset, &index, sizeof index);
            return;
        }
        throw std::runtime_error("missing cooked LoadChapter byte parameter");
    }), "LoadChapter dispatch failed");
}

void graph(const ScenarioFrame& f, bool last) {
    std::cout << std::setprecision(std::numeric_limits<float>::max_digits10);
    for (const auto& pkg : f.linker->packages()) {
        const auto& name = pkg->name();
        const bool game = name == "AliceGame" && !last;
        const bool engine = name == "Engine" && !last;
        if (last ? name != ride : !(game || engine || name == coral ||
                (name.rfind(w3, 0) == 0 &&
                 std::find(sidecars.begin(), sidecars.end(), name.substr(w3.size())) != sidecars.end()))) continue;
        for (size_t i = 1; i <= pkg->exports().size(); ++i) {
            if (game && i != 604 && i != 600 && i != 636 && i != 6691) {
                auto* candidate = f.linker->resolve(pkg.get(), int32_t(i));
                if (!candidate) continue;
                const auto& path = candidate->path();
                if (candidate->kind != ObjKind::Function ||
                    (path.find("AliceBlock") == std::string::npos && path.find("PlayerBlockPuzzle") == std::string::npos &&
                     path.find("DoomTank") == std::string::npos)) continue;
            }
            if (engine && i != 24952) continue;
            auto* o = f.linker->resolve(pkg.get(), int32_t(i));
            if (!o) continue;
            const auto cls = o->cls ? o->cls->path() : "";
            if (!game && !engine && cls.find("Seq") == std::string::npos &&
                cls.find("Interp") == std::string::npos && cls.find("Puzzle") == std::string::npos &&
                cls.find("Trigger") == std::string::npos && cls.find("Volume") == std::string::npos &&
                cls.find("DoomTankPawn") == std::string::npos && cls.find("ActorFactory") == std::string::npos &&
                cls != "Engine.WorldInfo" && cls != "Engine.LevelStreamingKismet" &&
                cls.rfind("GFxUI.", 0) != 0) continue;
            const auto key = name + ' ' + std::to_string(i);
            std::cout << "graph node " << key << ' ' << std::quoted(cls) << ' ' << std::quoted(o->path()) << '\n';
            if (!o->props) continue;
            prop(o, "OutputLinks").each([&](auto out) {
                std::cout << "graph out " << key << ' ' << std::quoted(out.field("LinkDesc").text())
                          << ' ' << out.field("ActivateDelay").real();
                out.field("Links").each([&](auto link) {
                    const auto* to = link.field("LinkedOp").object();
                    if (to) std::cout << ' ' << id(to) << ' ' << link.field("InputLinkIdx").integer();
                });
                std::cout << '\n';
                if (auto* link = out.field("LinkedOp").object())
                    std::cout << "graph finish " << key << ' ' << std::quoted(out.field("LinkDesc").text()) << ' ' << id(link) << '\n';
            });
            prop(o, "InputLinks").each([&](auto in) {
                std::cout << "graph in " << key << ' ' << std::quoted(in.field("LinkDesc").text())
                          << ' ' << in.field("ActivateDelay").real() << '\n';
            });
            prop(o, "VariableLinks").each([&](auto var) {
                std::cout << "graph var " << key << ' ' << std::quoted(var.field("LinkDesc").text());
                var.field("LinkedVariables").each([&](auto ref) { std::cout << ' ' << id(ref.object()); });
                std::cout << '\n';
            });
            prop(o, "LevelNames").each([&](auto row) {
                std::cout << "graph level " << key << ' ' << std::quoted(row.name()) << '\n';
            });
            prop(o, "Levels").each([&](auto row) {
                auto level = row.field("LevelName").name();
                if (level == "None") level = prop(row.field("Level").object(), "PackageName").name();
                std::cout << "graph level " << key << ' ' << std::quoted(level) << '\n';
            });
            for (const char* field : {"StreamingLevels", "ScriptEvents", "EventPackages", "HealthEventPackages", "EventLinks", "Targets"}) {
                prop(o, field).each([&](auto ref) {
                    if (auto* linked = ref.object()) {
                        std::cout << "graph array " << key << ' ' << field << ' ' << id(linked);
                        if (std::string_view(field) == "StreamingLevels")
                            std::cout << ' ' << std::quoted(prop(linked, "PackageName").name()) << ' '
                                      << std::quoted(names().str(linked->cls->name));
                        std::cout << '\n';
                    }
                });
            }
            if (name == w3 + "Ship_07_NPC" && i == 4390) {
                for (auto* type = static_cast<Struct*>(o->cls); type; type = type->super)
                    for (auto* field : type->own_props) {
                        auto v = prop(o, names().str(field->name).c_str());
                        if (!v.data) continue;
                        std::cout << "graph operand " << key << ' ' << names().str(field->name) << ' ';
                        print_value(v);
                        std::cout << '\n';
                    }
            }
            if (name == w3 + "Ship_07_NPC") {
                prop(o, "Conditions").each([&](auto condition) {
                    std::cout << "graph condition " << key << ' ';
                    print_value(condition.field("CheckCondition"));
                    std::cout << ' ' << condition.field("ExpressionType").integer()
                              << ' ' << condition.field("AdditionPassParam").integer()
                              << ' ' << condition.field("CheckParam").integer() << '\n';
                });
            }
            for (const char* field : {"PostLoadedChapter", "AliceDress", "ValueA", "ValueB", "IntValue",
                  "FindVarName", "VarName", "EventName", "RemoteEventName", "MethodName", "Movie", "MovieName",
                  "FSCommand", "Originator", "Duration", "MaxStep", "AutoCloseCount", "CollisionType",
                  "LoadChapterName", "Health", "HealthMax", "WarningPackagePrimary", "Factory",
                  "ArchetypePawn", "EventPackageNameTag", "ActiveEventName", "SequenceType", "ActorID", "bActive", "HP", "RemoteEvent", "RemoteEventToTrigger", "SpawnArchetype", "PawnArchetype", "ActorArchetype", "AttachedActorIndex", "AttachedActorHP",
                  "AttachedActorHealth", "Activate", "HealthPoint", "PackageName", "HandlerName", "RemoteName", "EventToTrigger", "RemoteEventTag",
                  "bCallHandler", "ObjValue", "bValue", "bEnabled", "ObjectArchetype", "Archetype",
                  "SelectedCursor", "EmptyIndex", "UsedStep", "CurLayOut", "TargetLayOut", "Pieces",
                  "InterpLength", "Data", "bStatusIsOk", "IncrementAmount"}) {
                const auto p = prop(o, field);
                if (!p.property || !p.data) continue;
                std::cout << "graph field " << key << ' ' << field << ' ';
                print_value(p);
                std::cout << '\n';
            }
        }
    }
    if (last) return;
    for (uint8_t index : {22, 23, 24, 25, 26, 27}) {
        native_load_chapter(f, index);
        const auto& travel = f.world->chapter_travel();
        require(travel.index == index, "chapter config could not resolve index " + std::to_string(index));
        std::cout << "graph chapter " << coral << ' ' << int(index) << ' ' << travel.map << ' '
                  << travel.chapter << '\n';
    }
}

void run_graph(ScenarioOptions opt, bool last) {
    opt.levels = {last ? ride : coral};
    opt.ticks = 60;
    bool complete = false;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        if (!last && f.frame == 0)
            for (const auto& name : sidecars)
                require(streaming_instance()->request(w3 + name, false), "graph stream request " + name);
        if (f.frame != 40) return true;
        if (!last)
            for (const auto& name : sidecars)
                require(object(f, w3 + name, 1), "graph package missing " + name);
        graph(f, last);
        complete = true;
        return false;
    };
    Host host;
    ScenarioStats stats;
    require(!run_scenario(host, opt, &stats) && complete && host.reopens == 1 && host.script_groups == 1 &&
            host.retention == int(opt.release_packages), "graph scenario failed");
}
struct Movie final : BinkMovieBackend {
    bool running = false;
    std::vector<std::string> starts;
    bool start(const std::string& movie) override {
        starts.push_back(movie);
        return running = true;
    }
    bool playing() override { return running; }
    void stop() override { running = false; }
};

bool contact(const ScenarioFrame& f, Object* trigger) {
    auto& w = *f.world;
    require(trigger && w.is_live(trigger), "touch origin is not live");
    const auto shape = actor_shape(w, trigger);
    auto point = shape.valid() ? shape.location : w.get_vec(trigger, "Location");
    require(actor_checked_far_move(w, f.game->pawn, point), "collision refused foot placement");
    tick_actor_collision(w, f.game->pawn);
    return volume_encompasses(w, trigger, f.game->pawn);
}

std::vector<Object*> enemies(const ScenarioFrame& f, const std::string& package) {
    auto& w = *f.world;
    std::vector<Object*> result;
    for (auto* ev : w.kismet()->events()) {
        if (!ev->outer || !ev->outer->package || ev->outer->package->name() != package ||
            !ev->cls || ev->cls->path() != "Engine.SeqEvent_Death") continue;
        auto* npc = w.get_object(ev, "Originator");
        if (!npc || !w.is_live(npc) || npc->export_index >= 0 || !npc->is_a(w.pawn_class()) ||
            npc == f.game->pawn || w.get_bool(npc, "bHidden") || prop(npc, "Health").integer() <= 0 ||
            std::find(result.begin(), result.end(), npc) != result.end()) continue;
        result.push_back(npc);
    }
    return result;
}

void damage(const ScenarioFrame& f, Object* enemy) {
    auto& w = *f.world;
    auto* controller = f.player->controller();
    Object* type = f.linker->find_class("AliceGame.DmgType_VorpalBlade_Melee");
    if (!enemy->is_a(w.pawn_class())) {
        prop(enemy, "DamageTypes").each([&](auto v) {
            if (v.object()) type = v.object();
        });
        std::cout << "probe barrier " << w.get_bool(enemy, "bBreakable") << ' '
                  << w.get_bool(enemy, "bHidden") << ' ' << type->path() << std::endl;
    }
    auto* npc_controller = w.get_object(enemy, "Controller");
    require(!enemy->is_a(w.pawn_class()) || (npc_controller && w.get_object(npc_controller, "Pawn") == enemy),
            "factory did not possess spawned NPC");
    const int32_t hit = 10000;
    require(w.event_parms(enemy, "TakeDamage", [&](Function* fn, uint8_t* data) {
        const auto write = [&](const char* name, const auto& value) {
            if (const auto* p = fn->find_prop(names().make(name)))
                std::memcpy(data + p->offset, &value, sizeof value);
        };
        write("Damage", hit);
        write("DamageAmount", hit);
        write("InstigatedBy", controller);
        write("EventInstigator", controller);
        write("HitLocation", w.get_vec(enemy, "Location"));
        write("DamageType", type);
    }), "TakeDamage dispatch failed for " + enemy->path());
    std::cout << "probe combat " << f.frame << ' ' << enemy->path() << ' '
              << prop(enemy, "Health").integer() << '\n';
}

template<class T>
T slot(Object* obj, const char* field, int index, const T* value = nullptr) {
    auto p = prop(obj, field);
    require(p.property && p.data && index < p.property->array_dim && p.property->elem_size == sizeof(T),
            std::string("missing fixed layout ") + field);
    auto* address = const_cast<uint8_t*>(p.data) + index * p.property->elem_size;
    T result;
    std::memcpy(&result, address, sizeof result);
    if (value) std::memcpy(address, value, sizeof result);
    return result;
}

bool script_bool(World& w, Object* receiver, const char* fn) {
    bool result = false;
    require(w.event_parms(receiver, fn, {}, [&](Function* f, const uint8_t* result_data) {
        require(f->return_prop, "expected cooked boolean result");
        result = bool_get(f->return_prop, result_data + f->return_prop->offset);
    }), std::string("missing or failed cooked call ") + fn);
    return result;
}

void run_board_contracts(ScenarioOptions opt) {
    opt.levels = {coral};
    opt.ticks = 60;
    bool complete = false;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        constexpr const char* hub = "Chapter2_W3_Kelp_Hub_S";
        auto& stream = *streaming_instance();
        auto& w = *f.world;
        if (f.frame == 0) require(stream.request(hub, true), "could not stage the cooked Kelp board");
        if (f.frame < 7 || !stream.level_visible(hub)) return true;

        auto* board = object(f, hub, 29);
        auto* controller = f.player->controller();
        require(board && w.is_live(board) && prop(board, "MaxStep").integer() == 24,
                "missing placed 24-step board");
        auto* scratch = w.new_subobject(board->cls, board->outer, nullptr, names().make("BoardRuleFixture"));
        require(scratch, "could not allocate scratch board of cooked type");
        Object* populated = w.get_object(object(f, hub, 2568), "ObjValue");
        require(populated && prop(populated, "Id").property, "no cooked block piece");
        for (const auto& test : {std::pair{1, 2}, {3, 4}, {4, 3}, {3, 6}, {6, 3}, {1, 5}, {1, 1}}) {
            for (int j = 1; j <= 9; ++j) {
                Object* tile = j == test.second ? nullptr : populated;
                slot<Object*>(scratch, "CurLayOut", j, &tile);
            }
            slot<int>(scratch, "SelectedCursor", 0, &test.first);
            std::cout << "witness can-move " << test.first << '/' << test.second << ' '
                      << script_bool(w, scratch, "CanMove") << '\n';
        }

        // Register the placed board's own cooked event bindings. The budget
        // samples provide initial state, then run PostMove through the VM.
        require(w.kismet()->activate_input(object(f, hub, 2382), 0), "board event attach did not activate");
        const auto attached_triggers = [&](const char* short_class) {
            int total = 0;
            for (auto* ev : w.kismet()->events())
                if (w.get_object(ev, "Originator") == board && names().str(ev->cls->name) == short_class)
                    total += triggers(ev);
            return total;
        };
        w.set_object(board, "APC", controller);
        const int cursor = 1;
        slot<int>(board, "SelectedCursor", 0, &cursor);
        for (const auto test : {std::pair{22, false}, {23, false}, {23, true}, {24, true}}) {
            for (int j = 1; j <= 9; ++j) {
                Object* tile = j == 9 ? nullptr : populated;
                const int target = j == 9 ? int(!test.second) : prop(populated, "Id").integer();
                slot<Object*>(board, "CurLayOut", j, &tile);
                slot<int>(board, "TargetLayOut", j, &target);
            }
            slot<int>(board, "UsedStep", 0, &test.first);
            w.set_bool(board, "bIsBlockMoving", true);
            const int prior_fail = attached_triggers("SeqEvent_BlockPuzzleFail");
            const int prior_complete = attached_triggers("SeqEvent_BlockPuzzleComplete");
            const auto& warnings = const_cast<Vm&>(w.vm()).log();
            const auto prior_warnings = warnings.size();
            require(w.event(board, "PostMove"), "cooked PostMove failed");
            const bool checked = std::any_of(warnings.begin() + prior_warnings, warnings.end(), [](const auto& msg) {
                return msg.find("AliceBlockPuzzleBoard.CheckPuzzleComplete: Accessed None") != std::string::npos;
            });
            const auto result = attached_triggers("SeqEvent_BlockPuzzleComplete") > prior_complete ? "complete" :
                attached_triggers("SeqEvent_BlockPuzzleFail") > prior_fail ? "fail" : "continue";
            int remaining = std::numeric_limits<int>::min();
            for (const auto& view : w.ui().runtime().views())
                if (view.asset == UiAsset::Hud) remaining = view.hud.block_puzzle_steps;
            require(!w.get_bool(board, "bIsBlockMoving"), "PostMove did not clear moving state");
            std::cout << "witness budget " << test.first << '/' << test.second << ' '
                      << prop(board, "UsedStep").integer() << ' ' << remaining << ' ' << result << ' '
                      << checked << '\n';
        }
        complete = true;
        return false;
    };
    Host host;
    ScenarioStats stats;
    require(!run_scenario(host, opt, &stats) && complete && host.reopens == 1 && host.script_groups == 1 &&
            host.retention == int(opt.release_packages), "board contract scenario failed");
}

using Layout = std::array<int, 9>;
Layout tiles(Object* board) {
    Layout result{};
    for (unsigned j = 0; j < result.size(); ++j)
        result[j] = prop(slot<Object*>(board, "CurLayOut", j + 1), "Id").integer();
    return result;
}

Layout target_tiles(Object* board) {
    Layout result{};
    for (unsigned j = 0; j < result.size(); ++j)
        result[j] = slot<int>(board, "TargetLayOut", j + 1);
    return result;
}

// The planner only chooses inputs. The cooked controller/board admits,
// animates, updates the move budget and decides if a layout has won.
std::vector<int> plan_moves(const Layout& begin, const Layout& target, int budget) {
    const auto neighbors = [](const Layout& row) {
        const auto at = std::find(row.begin(), row.end(), 0);
        require(at != row.end(), "board layout has no empty slot");
        const int n = int(at - row.begin());
        std::vector<int> moves;
        if (n % 3 != 0) moves.push_back(n - 1);
        if (n % 3 != 2) moves.push_back(n + 1);
        if (n >= 3) moves.push_back(n - 3);
        if (n <= 5) moves.push_back(n + 3);
        return std::pair{n, std::move(moves)};
    };
    struct Path { Layout parent; int move; };
    std::map<Layout, Path> paths;
    std::deque<Layout> pending{begin};
    paths.emplace(begin, Path{begin, -1});
    while (!pending.empty() && !paths.count(target)) {
        const auto current = pending.front();
        pending.pop_front();
        const auto [empty, moves] = neighbors(current);
        for (const int m : moves) {
            auto next = current;
            std::swap(next[m], next[empty]);
            if (paths.emplace(next, Path{current, m + 1}).second) pending.push_back(next);
        }
    }
    require(paths.count(target) != 0, "authored puzzle setup cannot be solved");
    std::vector<int> moves;
    for (auto current = target; current != begin; current = paths.at(current).parent)
        moves.push_back(paths.at(current).move);
    std::reverse(moves.begin(), moves.end());
    require(!moves.empty() && int(moves.size()) <= budget, "authored setup cannot be solved within its budget");
    const auto adjacent = neighbors(begin);
    const int empty = adjacent.first;
    const auto& choices = adjacent.second;
    const auto safe = std::find_if(choices.begin(), choices.end(), [&](int move) {
        auto after = begin;
        std::swap(after[empty], after[move]);
        return after != target;
    });
    require(safe != choices.end(), "no reversible non-solving move");
    while (int(moves.size()) + 2 <= budget) moves.insert(moves.begin(), {*safe + 1, empty + 1});
    return moves;
}

void run_route(ScenarioOptions opt) {
    opt.levels = {"AliceEntry"};
    opt.follow_chapter_travel = true;
    opt.ticks = 24000;
    Movie movie;
    opt.bink_backend = &movie;
    if (const auto* save = std::getenv("AMR_CH2_W3_SAVE")) opt.save_dir = save;
    int stage = 0, stage_start = 0, finale_save = -1;
    unsigned submitted = 0;
    bool arrived = false, finished = false;
    std::vector<int> puzzle_moves;
    opt.frames.ui_input = [&](const ScenarioFrame& f) {
        f.world->ui().set_buttons(stage == 14 && f.frame % 2 == 0 ? ui_button(UiButton::Accept) : 0);
        return true;
    };
    Host host;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& w = *f.world;
        auto& stream = *streaming_instance();
        const auto map = w.world_info()->package->name();
        const auto at = [&](const std::string& s, int index) { return object(f, w3 + s, index); };
        const auto n = [&](const std::string& s, int index) { return count(at(s, index)); };
        const auto level = [&](const std::string& s) { return stream.level_visible(w3 + s); };
        const auto p = [&](int index) { return n("P", index); };
        const auto advance = [&](const std::string& note) {
            std::cout << "witness route " << stage++ << ' ' << f.frame << ' ' << note << std::endl;
            stage_start = f.frame;
            submitted = 0;
        };
        const auto request = [&](std::initializer_list<std::string> levels) {
            for (const auto& s : levels)
                require(stream.request(w3 + s, true), "could not stage route level " + s);
        };
        const auto interact = [&](const std::string& s, int ev) {
            auto* event = at(s, ev);
            auto* trigger = w.get_object(event, "Originator");
            require(event && trigger, "no cooked trigger for " + s + ':' + std::to_string(ev));
            if (!w.is_live(trigger)) return false;
            if (triggers(event)) return true;
            const auto admitted = contact(f, trigger);
            if (triggers(event)) return true;
            if (++submitted < 5) return false;
            throw std::runtime_error("physical trigger did not fire " + event->path() +
                                     " overlapped=" + std::to_string(admitted));
        };
        const auto kill_one = [&](const std::string& s) {
            auto active = enemies(f, w3 + s);
            if (active.empty()) return;
            damage(f, active.front());
        };

        if (map == "AliceEntry") {
            if (f.frame == 0) {
                native_load_chapter(f, 22);
                const auto& travel = w.chapter_travel();
                require(travel.index == 22 && travel.map == coral && travel.chapter == "C2_W_Coral",
                        "entry native did not resolve Coral");
                advance("native LoadChapter(22) requested Chapter2_W3_P / C2_W_Coral");
            }
            return true;
        }
        if (map == ride) {
            require(arrived && w.chapter_arrival() == 27, "unexpected Ride arrival");
            if (f.frame == 0 && !opt.save_dir.empty()) {
                CheckpointSnapshot snapshot;
                std::string why;
                require(read_checkpoint(opt.save_dir, snapshot, why) && snapshot.map == coral,
                        "W3 finale slot was not published before handoff " + why);
                std::cout << "witness slot 0 W3 save published before changing the live world\n";
            }
            auto* save = object(f, ride, 527);
            if (!count(save) || w.get_bool(save, "bActive")) return true;
            require(triggers(object(f, ride, 603)) == 1 && count(object(f, ride, 568)) == 1 &&
                    count(object(f, ride, 564)) == 1 && count(object(f, ride, 591)) == 1 &&
                    stream.level_visible("Chapter3_L1_MM_01") && stream.level_visible("Chapter3_L1_Ride_01") &&
                    stream.level_visible("Chapter3_L1_Cin_Ride"), "Ride checkpoint preceded receiving path");
            advance("Chapter_27 teleported, switched land, waited MM_01, Ride_01, Cin_Ride and saved");
            finished = true;
            return false;
        }
        require(map == coral && w.chapter_arrival() == 22, "unexpected world " + map);
        const int timeout = stage == 18 || stage == 20 || stage == 29 || stage == 33 ? 3600 : 1600;
        if (stage > 1 && f.frame - stage_start > timeout) {
            const auto trace = w.kismet()->trace_lines();
            for (const auto& [frame, row] : trace)
                if (frame >= stage_start - 6 && row.find("SeqAct_PlaySound") == std::string::npos)
                    std::cerr << "stall " << row << '\n';
            throw std::runtime_error("route stalled at stage " + std::to_string(stage));
        }
        switch (stage) {
        case 1:
            if (!p(615)) break;
            require(triggers(at("P", 747)) == 1 && !triggers(at("P", 745)) &&
                    p(688) == 1 && p(682) == 1 && p(608) == 1 && p(720) == 1 &&
                    level("Coral_Hub") && level("Coral_Hub_S") &&
                    w.get_byte(f.game->pawn, "CurWonderlandDress") == 2,
                    "Chapter_22 missed typed admission, dress, visibility or Save");
            require(prop(at("P", 878), "IntValue").integer() == -1 &&
                    prop(at("P", 879), "IntValue").integer() == -1, "Crypt counters did not start separately at -1");
            // The camera is normally kept within these rooms by continuous
            // traversal. Keep the hub resident across fixture placements.
            request({"Coral_Hub", "Coral_Hub_S"});
            advance("Chapter_22 WaterDress and both Coral levels before Save");
            break;
        case 2: case 4: case 6: {
            const int num = stage / 2;
            const std::string base = "Coral_0" + std::to_string(num);
            const auto npc = base + "_NPC";
            if (!submitted) {
                request({base, npc});
                submitted = 1;
            }
            if (!level(npc)) break;
            const int touch[] = {3978, 3115, 2710};
            require(interact(npc, touch[num - 1]) || submitted < 5, "Coral contact");
            if (!triggers(at(npc, touch[num - 1]))) break;
            advance("physical fight trigger " + base);
            break;
        }
        case 3: case 5: case 7: {
            const int num = (stage - 1) / 2;
            const auto npc = "Coral_0" + std::to_string(num) + "_NPC";
            const std::string remote = "UnlockCoral" + std::to_string(num) + "WayBack";
            if (f.frame % 8 == 0 && level(npc)) kill_one(npc);
            Object* recv = nullptr;
            for (auto* ev : w.kismet()->events())
                if (ev->package && ev->package->name() == w3 + "Coral_Hub_S" &&
                    prop(ev, "EventName").name() == remote) recv = ev;
            if (!recv || !triggers(recv)) break;
            require(!stream.level_loaded(w3 + npc), "Coral return preceded its NPC sidecar unload");
            const int enable[] = {2663, 2664, 2662};
            const int destroyed[] = {2693, 2694, 2695};
            if (!submitted) {
                auto* barrier = w.get_object(at("Coral_Hub_S", destroyed[num - 1]), "Originator");
                if (!n("Coral_Hub_S", enable[num - 1]) || !w.get_bool(barrier, "bBreakable")) break;
                damage(f, barrier);
                submitted = 1;
            }
            if (n("Coral_Hub_S", 2675) < num) break;
            require(triggers(at("Coral_Hub_S", destroyed[num - 1])) != 0,
                    "return did not use the authored destructible");
            if (num < 3) require(!n("Coral_Hub_S", 2600), "music started before all three returns");
            advance(remote + " and destructible return after fight, delay, unload and checkpoint");
            break;
        }
        case 8:
            if (!n("Coral_Hub_S", 301)) break;
            require(n("Coral_Hub_S", 2675) && n("Coral_Hub_S", 2676) && n("Coral_Hub_S", 2674),
                    "music skipped one of the returned corridor bools");
            require(!p(617) && w.ui().movie_command(at("Coral_Hub_S", 46), "Pass1Success"),
                    "music StartPuzzle or Pass1Success not admitted");
            advance("music movie opened and invoked StartPuzzle, then received Pass1Success");
            break;
        case 9:
            if (f.frame - stage_start < 8) break;
            require(!p(617) && !n("Coral_Hub_S", 2598) &&
                    w.ui().movie_command(at("Coral_Hub_S", 46), "Pass2Success"),
                    "Pass1 advanced success or Pass2 not admitted");
            advance("movie Pass2Success entered its authored outro");
            break;
        case 10:
            if (!p(617)) break;
            require(n("Coral_Hub_S", 2626) == 1 && n("Coral_Hub_S", 2598) == 1,
                    "music checkpoint preceded authored camera restore");
            advance("music outro completed and restored camera before SaveCP_CoralDone");
            break;
        case 11:
            request({"Kelp_Hub", "Kelp_Hub_S"});
            advance("staged the Kelp puzzle hub after the Coral completion checkpoint");
            break;
        case 12:
            if (!level("Kelp_Hub") || !level("Kelp_Hub_S")) break;
            require(!p(621) && !p(706), "association alone solved the puzzle or teleported");
            advance("Kelp puzzle hub geometry and sidecar visible before its intro touch");
            break;
        case 13:
            if (!interact("Kelp_Hub_S", 2491)) break;
            advance("physical block puzzle intro started");
            break;
        case 14: {
            auto* board = at("Kelp_Hub_S", 29);
            auto* controller = f.player->controller();
            if (!n("Kelp_Hub_S", 260)) break;
            if (w.ui().focused() == at("Kelp_Hub_S", 45)) break;
            if (w.get_object(controller, "BlockPuzzleActor") != board) break;
            // Put Alice within collection range, then use the same controller
            // command that runs when the player accepts the collection prompt.
            const auto group = prop(board, "Pieces");
            if (w.get_bool(board, "bGameStarted")) {
                auto* state = w.vm().current_state_frame(controller);
                require(state && state->state && names().str(state->state->name) == "PlayerBlockPuzzle" &&
                        n("Kelp_Hub_S", 2409) == 1, "board started outside the cooked typed controller state");
                puzzle_moves = plan_moves(tiles(board), target_tiles(board), prop(board, "MaxStep").integer());
                advance("Kelp authored tutorial, real pieces, all-pieces cinematic and PlayerBlockPuzzle");
                break;
            }
            if (f.frame % 4) break;
            Object* next = nullptr;
            group.each([&](auto v) {
                auto* piece = v.object();
                if (piece && !next && w.get_bool(piece, "bNeedCollect") &&
                    !w.get_bool(piece, "bIsReady") && !w.get_bool(piece, "bAfterPress"))
                    next = piece;
            });
            if (next) {
                if (w.get_object(board, "CollectPiece") != next) {
                    const auto loc = w.get_vec(next, "Location");
                    const float radius = w.get_float(next, "TouchRadius");
                    bool placed = false;
                    for (const Vec3 offset : {Vec3{0, 0, 0}, Vec3{0, 0, .45f}, Vec3{.55f, 0, .4f},
                            Vec3{-.55f, 0, .4f}, Vec3{0, .55f, .4f}, Vec3{0, -.55f, .4f}, Vec3{0, 0, .9f}}) {
                        if (actor_checked_far_move(w, f.game->pawn, {loc.x + offset.x * radius,
                                loc.y + offset.y * radius, loc.z + offset.z * radius})) {
                            placed = true;
                            break;
                        }
                    }
                    require(placed, "could not approach block piece " + std::to_string(prop(next, "Id").integer()) +
                            " with collection radius " + std::to_string(radius));
                    actor_set_physics(w, f.game->pawn, 0);
                } else {
                    require(w.event(controller, "CollectBlockPiece"), "controller declined a ready block piece");
                    std::cout << "probe collected piece " << prop(next, "Id").integer() << '\n';
                }
            }
            break;
        }
        case 15: {
            auto* board = at("Kelp_Hub_S", 29);
            const int used = prop(board, "UsedStep").integer();
            if (n("Kelp_Hub_S", 2403)) {
                require(used == 24 && used == int(puzzle_moves.size()) &&
                        tiles(board) == target_tiles(board) && !p(621),
                        "Kelp opened the door without the planned cooked solution or skipped the outro");
                advance("Kelp solved with " + std::to_string(used) + " real tile moves at max-step 24");
                break;
            }
            if (w.get_bool(board, "bIsBlockMoving")) break;
            require(used >= 0 && size_t(used) <= puzzle_moves.size(), "invalid cooked move budget");
            if (size_t(used) == puzzle_moves.size()) {
                require(tiles(board) == target_tiles(board), "cooked move did not reach solved layout");
                break; // PostMove occurs after Kismet; Completed is delivered next tick.
            }
            slot<int>(board, "SelectedCursor", 0, &puzzle_moves[used]);
            require(script_bool(w, board, "CanMove") && w.event(f.player->controller(), "MoveBlockPieceA") &&
                    w.get_bool(board, "bIsBlockMoving"), "cooked board rejected an adjacent tile");
            require(prop(board, "UsedStep").integer() == used, "cursor or move input spent a step early");
            break;
        }
        case 16:
            if (!p(621)) break;
            require(n("Kelp_Hub_S", 2446) && !p(706), "Kelp completion warped to Ship or skipped camera restore");
            advance("Kelp outro completed, camera restored and 0.5 s checkpoint saved without travel");
            break;
        case 17:
            if (!submitted) {
                request({"Ship_04", "Ship_04_S", "Ship_04_NPC", "Cin_291", "World_02"});
                submitted = 1;
            }
            if (!level("Ship_04_S") || !level("Ship_04_NPC") || !level("Cin_291")) break;
            if (!interact("Kelp_Hub_S", 2492)) break;
            advance("separate shipwreck touch sent the Ship warp lane");
            break;
        case 18:
            if (!p(626)) {
                if (f.frame % 8 == 0 && level("Ship_04_NPC")) kill_one("Ship_04_NPC");
                break;
            }
            require(p(706) == 1 && p(734) == 1 && p(591) == 1 &&
                    !stream.level_loaded(w3 + "Ship_04_NPC") && !stream.level_loaded(w3 + "Cin_291") &&
                    n("Ship_04_S", 846) == 1, "Ship4 Save skipped the warp/intro or NPC unload/gate outro");
            advance("Ship4 Lost Souls intro, matching cinematic/NPC unloads and checkpoint");
            break;
        case 19:
            if (!submitted) {
                request({"Ship_06", "Ship_06_S", "Ship_06_NPC"});
                submitted = 1;
            }
            if (!level("Ship_06_S") || !level("Ship_06_NPC")) break;
            if (!interact("Ship_06_NPC", 2477)) break;
            advance("physical Ship06 fight entry");
            break;
        case 20:
            if (!p(627)) {
                if (f.frame % 8 == 0 && level("Ship_06_NPC")) kill_one("Ship_06_NPC");
                break;
            }
            if (!p(567)) break;
            require(!stream.level_loaded(w3 + "Ship_06_NPC") && p(627) == 1, "Ship6 Save skipped unload or done broadcast");
            advance("Ship6 four deaths, gate outro, NPC unload, Save and CP_Ship6_Done");
            break;
        case 21: case 23: case 25: {
            const int num = (stage - 19) / 2;
            const auto crypt = "Crypt_0" + std::to_string(num);
            if (!submitted) {
                request({crypt, crypt + "_S", crypt + "_NPC"});
                submitted = 1;
            }
            if (!level(crypt + "_S") || !level(crypt + "_NPC")) break;
            if ((num == 2 && !n("Ship_06_S", 2184)) || (num == 3 && !n("Ship_06_S", 2185))) break;
            const int touch[] = {2214, 2215, 2206};
            if (!interact("Ship_06_S", touch[num - 1])) break;
            advance("physical crypt approach " + std::to_string(num));
            break;
        }
        case 22: case 24: case 26: {
            const int num = (stage - 20) / 2;
            const auto crypt = "Crypt_0" + std::to_string(num);
            const auto npc = crypt + "_NPC";
            const int entry = prop(at("P", 878), "IntValue").integer();
            const int completion = prop(at("P", 879), "IntValue").integer();
            const int destination[] = {695, 693, 692};
            const int completion_outputs[] = {579, 580, 674};
            const char* pins[] = {"A < B", "A == B", "A > B"};
            if (entry == num - 1 && completion == num - 2 && !submitted && p(destination[num - 1])) {
                require(num == 1 || p(destination[num - 2]), "visit count selected the wrong teleport");
                submitted = 1;
            }
            if (completion == num - 1 && p(completion_outputs[num - 1])) {
                require(submitted == 2 && p(726) == num && p(593) == num,
                        "completion count bypassed Ship6 visible return or selected the wrong door");
                std::vector<int> destinations;
                prop(at("P", 738), "OutputLinks").each([&](auto out) {
                    if (out.field("LinkDesc").text() != pins[num - 1]) return;
                    out.field("Links").each([&](auto row) {
                        const int linked = id(row.field("LinkedOp").object());
                        require(p(linked) == 1, "crypt completion did not activate an authored destination");
                        destinations.push_back(linked);
                    });
                });
                require(!destinations.empty(), "missing crypt completion output");
                std::cout << "witness crypt " << num - 2 << ' ' << completion << ' '
                          << std::quoted(pins[num - 1]) << ' ' << destination[num - 1];
                for (int linked : destinations) std::cout << ' ' << linked;
                std::cout << '\n';
                require(!stream.level_loaded(w3 + npc), "crypt combat sidecar still loaded at return");
                advance("crypt " + std::to_string(num) +
                        " intro, fight, exit barrier, outro, visible return and separate counter");
                break;
            }
            if (submitted == 1) {
                const auto side = crypt + "_S";
                const int reveal[] = {1591, 2129, 2481};
                const int finish[] = {1631, 2186, 2561};
                if (n(side, reveal[num - 1]) &&
                    !w.get_bool(at(side, reveal[num - 1]), "bActive")) {
                    require(completion == num - 2, "combat alone incremented the completion counter");
                    auto* barrier = w.get_object(at(side, finish[num - 1]), "Originator");
                    require(w.is_live(barrier), "crypt exit destructible is not live");
                    damage(f, barrier);
                    submitted = 2;
                } else if (f.frame % 8 == 0 && level(npc)) {
                    kill_one(npc);
                }
            }
            break;
        }
        case 27:
            if (!submitted) {
                request({"Ship_07", "Ship_07_S", "Ship_07_NPC", "Ship_09", "Ship_09_S"});
                submitted = 1;
            }
            if (!level("Ship_07_S") || !level("Ship_07_NPC") || !level("Ship_09_S") || !n("Ship_06_S", 2111)) break;
            if (!interact("Ship_06_S", 2213)) break;
            advance("separate skull-door exit touch set physics and warped toward Ship7");
            break;
        case 28:
            if (!p(605)) break;
            if (!interact("P", 800)) break;
            advance("physical Ship7 checkpoint trigger saved before Start_Ship7_TankCombat");
            break;
        case 29: {
            constexpr auto tank_npc = "Ship_07_NPC";
            // Both the Matinee's Completed lane and the warning package's
            // own HideHeads_Finished remote must have run before selection.
            if (!n(tank_npc, 3174) || !n(tank_npc, 3137) || !triggers(at(tank_npc, 3211))) break;
            auto* spawned = prop(at(tank_npc, 3333), "ObjValue").object();
            require(w.is_live(spawned) && names().str(spawned->cls->name) == "AliceGameDoomTankPawn" &&
                    !prop(at(tank_npc, 3342), "ObjValue").object(),
                    "Tank is not the bound factory output");
            require(p(633) == 1 && n(tank_npc, 3131) == 1 &&
                    !n(tank_npc, 3164) && !n(tank_npc, 3160), "Tank did not come from the single Matinee factory");
            auto* service = w.sphinx_service();
            const auto tag = prop(at(tank_npc, 3861), "EventPackageNameTag").text();
            require(tag == "SwitchToStage2", "wrong exported Tank transition package");
            if (!service || !service->start_named_package(spawned, tag)) break;
            advance("DoomTank entered its authored SwitchToStage2 package at the selector boundary");
            break;
        }
        case 30:
            if (!n("Ship_07_NPC", 3172)) break;
            require(n("Ship_07_NPC", 3160) == 1 && n("Ship_07_NPC", 3172) == 1 && !n("Ship_07_NPC", 3164) &&
                    !n("Ship_07_NPC", 3129), "Tank defeat bypassed stage2-remote flee lane");
            advance("Tank_SwitchToStage2 destroyed the bound actor and started the flee Matinee");
            break;
        case 31:
            if (!p(618)) break;
            require(triggers(at("P", 782)) && !stream.level_loaded(w3 + "Ship_07_NPC") &&
                    n("Ship_09_S", 1497) == 1, "Ship7 save preceded the Ship09 outro and unload");
            advance("Tank fled, two delayed senders advanced Ship09, unloaded NPC and saved");
            break;
        case 32:
            if (!submitted) {
                request({"Town3_01", "Town3_01_S", "Cin_2101"});
                submitted = 1;
            }
            if (!level("Cin_2101")) break;
            if (!interact("Cin_2101", 495)) break;
            advance("physical finale touch started Cin2101 Matinee without the console event");
            break;
        case 33:
            if (movie.starts.empty()) break;
            require(movie.starts == std::vector<std::string>{"C2_2101"} && !triggers(at("P", 789)),
                    "first movie start ordering");
            movie.running = false;
            advance("Matinee Completed started C2_2101, backend reported its natural end");
            break;
        case 34:
            if (movie.starts.size() < 2) break;
            require(movie.starts == std::vector<std::string>{"C2_2101", "C2_2102"} && !triggers(at("P", 789)),
                    "second movie start ordering");
            movie.running = false;
            advance("C2_2101 Finished started C2_2102, backend reported its natural end");
            break;
        case 35:
            if (!p(639)) break;
            require(triggers(at("P", 789)) == 1 && p(611) == 1 && p(636) == 1 &&
                    !p(612) && w.chapter_travel().map.empty(),
                    "finale did not wait for ChapterCompleted and Save");
            finale_save = f.frame;
            advance("EndOfChapter, ChapterCompleted and Save armed the cooked one-second delay");
            break;
        case 36:
            break;
        }
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        const auto& travel = f.world->chapter_travel();
        if (travel.index == 27 && travel.map == ride && !arrived) {
            require(finale_save >= 0 && f.frame - finale_save >= 29 &&
                    travel.chapter == "C3_L_Ride", "Chapter 27 preceded finale Save delay");
            std::cout << "witness route " << stage++ << ' ' << f.frame
                      << " native LoadChapter(27) requested Chapter3_L1_P / C3_L_Ride\n";
            arrived = true;
        }
        return true;
    };
    ScenarioStats stats;
    const auto status = run_scenario(host, opt, &stats);
    require(!status && finished && host.reopens == 3 && host.script_groups == 3 &&
            host.retention == (opt.release_packages ? 2 : 0), "route failed at stage " + std::to_string(stage));
    if (!opt.save_dir.empty()) {
        CheckpointSnapshot snapshot;
        std::string why;
        require(host.writes >= 11 && read_checkpoint(opt.save_dir, snapshot, why) && snapshot.map == ride,
                "checkpoint writer did not publish the Ride arrival slot " + why);
        std::cout << "witness slot 1 Ride arrival save published in the receiving world\n";
    }
}

} // namespace

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::string lane = argv[1], mode = argv[2];
    const char* packages = std::getenv("AMR_CH2_W3_PACKAGES");
    const char* coalesced = std::getenv("AMR_CH2_COALESCED");
    if (!packages || !coalesced) return 77;
    require(mode == "retained" || mode == "nrm1", "unknown package mode");
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.start = "playerstart";
    opt.kismet_trace = true;
    opt.retail_extent = true;
    opt.stock_streaming_kismet = true;
    opt.collision_cache_disabled = true;
    opt.release_packages = mode == "nrm1";
    if (lane == "board-contracts") {
        run_board_contracts(opt);
        return 0;
    }
    if (lane == "route") {
        run_route(opt);
        return 0;
    }
    require(lane == "graph" || lane == "ride-graph", "unknown fixture lane");
    run_graph(opt, lane == "ride-graph");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ch2-w3: " << e.what() << '\n';
    return 1;
}
