#include "core/actor_collision.h"
#include "core/natives_engine.h"
#include "core/npc_notifies.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "core/scenario.h"
#include "core/streaming.h"
#include "core/ui_bridge.h"
#include "core/world.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <algorithm>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>

using namespace amr;
namespace {
const std::string prefix = "Chapter2_W2_";

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

struct Host final : ScenarioHost {
    int reports = 0, script_reports = 0;
    bool clean = true;
    int retention_images = 0, writes = 0;
    int64_t checkpoint_utc_seconds() override { return 1796414400; }
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& row) override {
        if (row.rfind("gameplay package reopens ", 0) == 0) {
            ++reports;
            clean &= row == "gameplay package reopens 0";
        }
        if (row.rfind("script error groups ", 0) == 0) {
            ++script_reports;
            clean &= row == "script error groups 0";
        }
        if (row.rfind("native retention: ", 0) == 0) ++retention_images;
        if (row.rfind("checkpoint write OK", 0) == 0) ++writes;
        std::cout << row << '\n';
    }
    void error(const std::string& line) override { std::cerr << line << '\n'; }
};

Object* lookup(const ScenarioFrame& f, const std::string& name, int index) {
    for (const auto& p : f.linker->packages())
        if (p->name() == name) return f.linker->resolve(p.get(), index);
    return nullptr;
}

Object* at(const ScenarioFrame& f, const std::string& suffix, int index) {
    return lookup(f, prefix + suffix, index);
}

int id(Object* o) { return o ? o->export_index + 1 : 0; }

struct Value : apt::Value {
    explicit Value(apt::Value p) : apt::Value(p) {}
    Value field(const char* label) const { return Value(apt::Value::field(label)); }
    std::string name() const { return names().str(as<Name>(PropKind::Name)); }
    std::string text() const { return str_get(as<ScriptArray>(PropKind::Str)); }
    template<class F> void each(F&& f) const {
        for (int32_t i = 0, n = array().num; i < n; ++i) f(Value(element(i)));
    }
};

Value prop(const Object* o, const char* field) { return Value(apt::property(o, field)); }

void print_value(Value p) {
    switch (p.property->pk) {
    case PropKind::Name: std::cout << std::quoted(p.name()); break;
    case PropKind::Str: std::cout << std::quoted(p.text()); break;
    case PropKind::Object: case PropKind::Component: case PropKind::Class:
        std::cout << id(p.object());
        if (p.object()) std::cout << ' ' << std::quoted(p.object()->path());
        break;
    case PropKind::Int: std::cout << p.as<int32_t>(PropKind::Int); break;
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
    case PropKind::Float: std::cout << p.as<float>(PropKind::Float); break;
    case PropKind::Struct:
        if (names().str(p.property->name) == "Rotation") {
            const auto v = p.as<Rot3>(PropKind::Struct);
            std::cout << v.pitch << ' ' << v.yaw << ' ' << v.roll;
        } else if (names().str(p.property->name) == "Location" ||
                   names().str(p.property->name) == "ZoneVelocity") {
            const auto v = p.as<Vec3>(PropKind::Struct);
            std::cout << v.x << ' ' << v.y << ' ' << v.z;
        }
        break;
    default: break;
    }
}

int count(const ScenarioFrame& f, const std::string& suffix, int index) {
    auto* o = at(f, suffix, index);
    return prop(o, "ActivateCount").as<int32_t>(PropKind::Int);
}

int triggers(const ScenarioFrame& f, const std::string& suffix, int index) {
    return prop(at(f, suffix, index), "TriggerCount").as<int32_t>(PropKind::Int);
}

Vec3 location(const ScenarioFrame& f, const std::string& suffix, int index) {
    auto* o = at(f, suffix, index);
    require(o != nullptr, "missing " + suffix + ' ' + std::to_string(index));
    return f.world->get_vec(o, "Location");
}

void contact(const ScenarioFrame& f, const std::string& suffix, int index) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    auto* trigger = at(f, suffix, index);
    auto point = location(f, suffix, index);
    const auto shape = actor_shape(w, trigger);
    if (shape.valid()) point = shape.location;
    require(w.is_live(trigger) && shape.valid(), "contact target is not a live collision primitive");
    // Authored centers can be in floor or prop geometry. Try short vertical
    // offsets and require a physical overlap at the accepted destination.
    for (const Vec3 offset : {Vec3{0,0,0}, Vec3{0,0,48}, Vec3{0,0,-48}, Vec3{0,0,96},
                               Vec3{0,64,48}, Vec3{0,-64,48}, Vec3{64,0,48}, Vec3{-64,0,48},
                               Vec3{0,128,48}, Vec3{0,-128,48}, Vec3{128,0,48}, Vec3{-128,0,48},
                               Vec3{64,64,72}, Vec3{-64,64,72}, Vec3{64,-64,72}, Vec3{-64,-64,72}}) {
        if (!actor_checked_far_move(w, pawn, {point.x + offset.x, point.y + offset.y, point.z + offset.z})) continue;
        if (!volume_encompasses(w, trigger, pawn)) continue;
        tick_actor_collision(w, pawn);
        return;
    }
    throw std::runtime_error("no collision-checked overlap for " + suffix + ":" + std::to_string(index));
}

int integer(const Object* obj, const char* field) {
    return prop(obj, field).as<int32_t>(PropKind::Int);
}

Object* spawned(const ScenarioFrame& f, const std::string& suffix, int factory) {
    auto* op = at(f, suffix, factory);
    if (!op) return nullptr;
    for (auto* variable : f.world->kismet()->variables_matching(op, nullptr, "Spawned"))
        if (auto* value = f.world->get_object(variable, "ObjValue")) return value;
    // Some prefab factories write through a SeqVar_External. The runtime
    // death duplicate records the resulting pawn on the same prefab instance.
    for (auto* ev : f.world->kismet()->events())
        if (ev->outer == op->outer && ev->cls && ev->cls->path() == "Engine.SeqEvent_Death")
            if (auto* originator = f.world->get_object(ev, "Originator");
                originator && originator->export_index < 0 && originator->is_a(f.world->pawn_class()))
                return originator;
    return nullptr;
}

bool attached(const ScenarioFrame& f, Object* pawn) {
    if (!pawn || !f.world->is_live(pawn)) return false;
    for (auto* ev : f.world->kismet()->events())
        if (ev->cls && ev->cls->path() == "Engine.SeqEvent_Death" &&
            f.world->get_object(ev, "Originator") == pawn) return true;
    return false;
}

void damage(const ScenarioFrame& f, Object* enemy, const char* damage_class = "AliceGame.DmgType_VorpalBlade_Melee") {
    auto& w = *f.world;
    require(w.is_live(enemy), "damage target is not live");
    if (enemy->is_a(w.pawn_class()))
        require(attached(f, enemy) && w.get_object(w.get_object(enemy, "Controller"), "Pawn") == enemy,
                "NPC is not possessed or lacks its cooked death listener");
    const int32_t hit = 10000;
    auto* instigator = f.player->controller();
    auto* type = f.linker->find_class(damage_class);
    require(w.event_parms(enemy, "TakeDamage", [&](Function* fn, uint8_t* data) {
        auto write = [&](const char* name, const auto& value) {
            if (const auto* p = fn->find_prop(names().make(name)))
                std::memcpy(data + p->offset, &value, sizeof value);
        };
        write("Damage", hit);
        write("DamageAmount", hit);
        write("DamageValue", hit);
        write("InstigatedBy", instigator);
        write("EventInstigator", instigator);
        write("HitLocation", w.get_vec(enemy, "Location"));
        write("DamageType", type);
    }), "TakeDamage dispatch failed");
    std::cout << "probe damage " << enemy->path() << ' ' << integer(enemy, "Health") << '\n';
}

void require_clean(const Host& host, bool nrm1, int worlds) {
    require(host.clean && host.reports == worlds && host.script_reports == worlds &&
            host.retention_images == (nrm1 ? worlds : 0), "incomplete or dirty world teardown");
}

int local_ref(const ScenarioFrame& f, const Package* pkg, Object* object) {
    if (!object) return 0;
    if (object->package == pkg) return id(object);
    for (size_t j = 0; j < pkg->imports().size(); ++j)
        if (f.linker->resolve(pkg, -int32_t(j + 1)) == object) return -int32_t(j + 1);
    return 0;
}

void fields(const Property* p, const uint8_t* data, const std::string& key, const std::string& label) {
    const auto& stem = label.empty() ? names().str(p->name) : label + "." + names().str(p->name);
    for (int i = 0; i < p->array_dim; ++i) {
        const auto row = p->array_dim > 1 ? stem + "[" + std::to_string(i) + "]" : stem;
        const Value value({p, data + p->offset + i * p->elem_size});
        if (p->pk == PropKind::Array) {
            std::cout << "graph detail " << key << ' ' << row << ".size " << value.array().num << '\n';
            for (int j = 0; j < value.array().num; ++j) {
                const Value item(value.element(j));
                const auto item_label = row + "[" + std::to_string(j) + "]";
                if (const auto* type = prop_struct_type(item.property)) {
                    for (auto* sub : type->own_props) fields(sub, item.data, key, item_label);
                } else {
                    std::cout << "graph detail " << key << ' ' << item_label << ' ';
                    print_value(item);
                    std::cout << '\n';
                }
            }
        } else if (p->pk != PropKind::Struct && p->pk != PropKind::Delegate) {
            std::cout << "graph detail " << key << ' ' << row << ' ';
            print_value(value);
            std::cout << '\n';
        }
    }
}

void graph(const ScenarioFrame& f, const std::set<std::string>& packages, bool chapters) {
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
    for (const auto& pkg : f.linker->packages()) {
        const auto& name = pkg->name();
        if (!packages.count(name)) continue;
        for (size_t i = 1; i <= pkg->exports().size(); ++i) {
            const bool enemy = (name == prefix + "Town_01_NPC" && (i == 164 || i == 295 || i == 296 || i == 298 || i == 73 || i == 74 || i == 114 || i == 115)) ||
                               (name == prefix + "Town_04_NPC" && (i == 91 || i == 324 || i == 28)) ||
                               (name == "AliceGame" && (i == 13018 || i == 14911 || i == 15040 || i == 15094 || i == 15096)) ||
                               (name == "Engine" && i == 24952);
            if ((name == "AliceGame" || name == "Engine") && !enemy) continue;
            auto* o = f.linker->resolve(pkg.get(), int32_t(i));
            if (!o || !o->props || !o->cls) continue;
            const auto cls = o->cls->path();
            const auto key = name + ' ' + std::to_string(i);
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
            prop(o, "InputLinks").each([&](auto row) {
                std::cout << "graph in " << key << ' ' << std::quoted(row.field("LinkDesc").text()) << ' '
                          << row.field("ActivateDelay").template as<float>(PropKind::Float) << '\n';
            });
            prop(o, "VariableLinks").each([&](auto row) {
                std::cout << "graph var " << key << ' ' << std::quoted(row.field("LinkDesc").text());
                row.field("LinkedVariables").each([&](auto ref) { std::cout << ' ' << id(ref.object()); });
                std::cout << '\n';
            });
            prop(o, "Levels").each([&](auto row) {
                auto name = row.field("LevelName").name();
                if (name == "None") name = prop(row.field("Level").object(), "PackageName").name();
                std::cout << "graph level " << key << ' ' << name << '\n';
            });
            for (const char* field : {"LevelNames", "StreamingLevels", "EditorStreamingVolumes"})
                prop(o, field).each([&](auto row) {
                    std::cout << "graph array " << key << ' ' << field << ' ';
                    print_value(row);
                    std::cout << '\n';
                });
            for (const char* field : {"ActivateDelay", "AliceDress", "AutoCloseCount", "BoneName",
                    "CollisionType", "Damage", "DamageForNPCs", "DamageRadius", "Duration", "EventName",
                    "FindVarName", "LifeSpan", "LoadChapterName", "Location", "MaxSpeed", "MovieName",
                    "ObjValue", "Originator", "PackageName", "PostLoadedChapter", "RandSocketIndexEnd",
                    "RandSocketIndexStart", "RangeAttackSocketIndex", "Speed", "StrValue", "UIText",
                    "ValueB", "VarName", "VariableLabel", "WeaponClass", "bNPCProjectileHitNPC",
                    "bReboundableNPCProjectile", "bUseRandomSocket", "bUseRelativeOffset",
                    "bUseRelativeRotation", "bValue", "Health", "HealthMax", "bPersistentProjectile",
                    "RadiusDamageTime", "bOpen", "InterpLength", "MaxTriggerCount", "bEnabled"}) {
                const auto p = prop(o, field);
                if (!p.property || !p.data) continue;
                std::cout << "graph field " << key << ' ' << field << ' ';
                print_value(p);
                std::cout << '\n';
            }
            if (const auto* factory = prop(o, "Factory").object())
                if (const auto* pawn = prop(factory, "ArchetypePawn").object())
                    std::cout << "graph factory " << key << ' ' << pawn->path() << ' ' << pawn->cls->path() << '\n';
            if (enemy) {
                if (auto* weapon = prop(o, "WeaponClass").object())
                    std::cout << "graph ref " << key << ' ' << local_ref(f, pkg.get(), weapon) << ' ' << weapon->path() << '\n';
                for (auto* type = o->cls; type; type = type->super_class())
                    for (const auto* p : type->own_props) {
                        auto label = names().str(p->name);
                        if (label.find("Projectil") != std::string::npos || label.find("Socket") != std::string::npos ||
                            label.find("Notify") != std::string::npos || label == "Notifies" ||
                            label == "WeaponParas" || label.find("Damage") != std::string::npos ||
                            (cls == "AliceGame.AliceAnimNotify_ToggleMeleeAttackCollision" && p->pk == PropKind::Bool))
                            fields(p, o->props, key, {});
                    }
            }
            if (cls == "Engine.SeqAct_Delay")
                std::cout << "graph delay " << key << ' ' << f.world->get_float(o, "Duration")
                          << ' ' << id(o->cls->cdo) << '\n';
        }
    }
    if (chapters) {
        auto& w = *f.world;
        for (uint8_t n : {18, 19, 20, 21, 22, 27}) {
            require(w.load_chapter(w.get_object(f.game->game, "MyCheckPointManager"), n),
                    "chapter config could not resolve index " + std::to_string(n));
            std::cout << "graph chapter config " << int(n) << ' ' << w.chapter_travel().map << ' '
                      << w.chapter_travel().chapter << '\n';
        }
    }
}

void static_graph(ScenarioOptions opt) {
    for (const std::string root : {"Chapter2_W2_P", "Chapter2_W3_P", "Chapter3_L1_P"}) {
        std::set<std::string> selected{root};
        std::vector<std::string> extra;
        if (root == prefix + "P") {
            selected.insert("AliceGame");
            selected.insert("Engine");
            for (const std::string& suffix : {"Cin_232", "Crash_01_AL_NPC", "Crash_01_AL_S", "Town_01_NPC",
                     "Town_01_S", "Town_02_NPC", "Town_02_S", "Town_03_S", "Town_04_NPC", "Town_04_S",
                     "Cin_242", "Oct_01_S", "Oct_02_S", "Oct_03_NPC", "Oct_03_S",
                     "TOut_01_NPC", "TOut_01_S", "TUnder_01_S", "Town_Exit_NPC"})
                extra.push_back(prefix + suffix);
        } else if (root == "Chapter2_W3_P") extra.push_back("Chapter2_W3_Cin_2101");
        selected.insert(extra.begin(), extra.end());
        opt.levels = {root};
        opt.ticks = 36;
        bool complete = false;
        opt.frames.begin = [&](const ScenarioFrame& f, float*) {
            if (f.frame == 0)
                for (const auto& name : extra)
                    require(streaming_instance()->request(name, false), "graph stream request " + name);
            if (f.frame != 20) return true;
            graph(f, selected, root == prefix + "P");
            complete = true;
            return false;
        };
        Host host;
        require(!run_scenario(host, opt, nullptr) && complete, "graph scenario failed " + root);
        require_clean(host, opt.release_packages, 1);
    }
}
Object* inventory_weapon(World& w, Object* pawn, const char* weapon_class) {
    auto* cls = w.linker().find_class(weapon_class);
    auto* inv = w.get_object(pawn, "InvManager");
    for (auto* item = w.get_object(inv, "InventoryChain"); item; item = w.get_object(item, "Inventory"))
        if (item->cls == cls && w.is_live(item)) return item;
    return nullptr;
}

void fire_notify(const ScenarioFrame& f, Object* pawn, const char* package, int notify) {
    auto* action = at(f, package, notify);
    require(action && npc_native_notify(*f.world, pawn, action), "cooked ranged notify did not dispatch");
}

bool fired(World& w, Object* pawn, const char* weapon_class, const char* projectile_class,
           const std::vector<std::string>& expected_sockets) {
    auto* weapon = inventory_weapon(w, pawn, weapon_class);
    require(weapon, std::string("missing exact inventory class ") + weapon_class);
    auto* cls = w.linker().find_class(projectile_class);
    for (auto* p : w.actors()) {
        if (!w.is_live(p) || p->cls != cls || w.get_object(p, "WeaponOwner") != weapon) continue;
        const int index = integer(weapon, "CurrentRangeAttackSocketIndex");
        const auto sockets = prop(weapon, "RangeAttackSocketArray");
        require(index >= 0 && index < sockets.array().num, "fire socket index outside live array");
        const auto socket = Value(sockets.element(index)).name();
        require(std::find(expected_sockets.begin(), expected_sockets.end(), socket) != expected_sockets.end(),
                "unexpected fire socket " + socket);
        std::cout << "witness fire " << w.frame() << ' ' << weapon_class << ' ' << projectile_class << ' '
                  << index << ' ' << socket << '\n';
        return true;
    }
    return false;
}

struct Movie final : BinkMovieBackend {
    bool running = false;
    int starts = 0;
    std::string name;
    bool start(const std::string& movie) override {
        name = movie;
        ++starts;
        return running = true;
    }
    bool playing() override { return running; }
    void stop() override { running = false; }
};

void route(ScenarioOptions opt) {
    Movie movie;
    opt.bink_backend = &movie;
    opt.levels = {"Chapter2_W1_P"};
    opt.follow_chapter_travel = true;
    opt.ticks = 22000;
    int stage = 0, last = 0;
    bool entered = false;
    int attacks = 0;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& w = *f.world;
        auto& stream = *streaming_instance();
        const auto root = w.world_info()->package->name();
        const auto n = [&](int export_id) { return count(f, "P", export_id); };
        const auto level = [&](const std::string& suffix) { return stream.level_visible(prefix + suffix); };
        const auto advance = [&](const char* label) {
            std::cout << "witness route " << stage << ' ' << root << ' ' << f.frame << ' ' << label << '\n';
            ++stage;
            last = f.frame;
            entered = false;
            attacks = 0;
        };
        if (root == "Chapter2_W1_P") {
            if (stage == 0) {
                // Inbound boundary: exercise the authored Chapterpoint input,
                // not a hard-wired world load or a synthetic chapter latch.
                auto* load = lookup(f, root, 236);
                require(w.kismet()->activate_input(load, 0), "upstream Chapterpoint rejected");
                advance("W1 cooked LoadChapter input");
            }
            return true;
        }
        const auto place = [&](const std::string& suffix, int actor, Vec3 view) {
            stream.set_view_location(view);
            if (suffix != "P" && !level(suffix)) return false;
            contact(f, suffix, actor);
            return true;
        };
        const auto live = [&](const char* suffix, int actor) {
            return w.is_live(at(f, suffix, actor));
        };
        const auto act = [&](const char* suffix, int op) { return count(f, suffix, op); };
        const auto kill = [&](const char* suffix, int factory) {
            auto* enemy = spawned(f, suffix, factory);
            if (!attached(f, enemy)) return false;
            damage(f, enemy);
            return true;
        };
        const auto break_actor = [&](const char* suffix, int actor) {
            auto* target = at(f, suffix, actor);
            require(w.is_live(target), "breakable not in world");
            damage(f, target);
        };
        const auto destroy_actor = [&](const char* suffix, int actor) {
            auto* target = at(f, suffix, actor);
            require(w.is_live(target) && w.destroy(target), "switch destruction failed");
        };
        const auto follow_teleport = [&](int op, int anchor) {
            if (n(op) && !entered) {
                stream.set_view_location(location(f, "P", anchor));
                entered = true;
            }
        };
        if (root == "Chapter2_W3_P") {
            require(stage == 35 && w.chapter_arrival() == 22, "unexpected Coral arrival");
            if (!integer(lookup(f, root, 615), "ActivateCount")) return true;
            require(integer(lookup(f, root, 747), "TriggerCount") == 1 &&
                    integer(lookup(f, root, 688), "ActivateCount") == 1 &&
                    integer(lookup(f, root, 682), "ActivateCount") == 1 &&
                    integer(lookup(f, root, 608), "ActivateCount") == 1 &&
                    integer(lookup(f, root, 720), "ActivateCount") == 1 &&
                    stream.level_visible("Chapter2_W3_Coral_Hub") &&
                    stream.level_visible("Chapter2_W3_Coral_Hub_S"), "Coral boot smoke failed");
            advance("Coral checkpoint");
            return false;
        }
        require(root == prefix + "P", "unexpected route world " + root);
        if (movie.playing() && f.frame > last) movie.running = false;
        switch (stage) {
        case 1:
            if (!n(416)) break;
            require(n(487) && n(483) && n(440) && n(503) && n(444) && n(480) &&
                    triggers(f, "P", 517) == 1 && level("Crash_01") && level("Crash_01_AL") && level("Cin_232") &&
                    w.get_byte(f.game->game, "AliceArcheTypeID") == 1 &&
                    !w.get_bool(f.game->pawn, "bInLondon"), "cooked entry barrier failed");
            advance("Chapter_18 switched to Wonderland and started Cin_232");
            break;
        case 2:
            if (!n(447) || !n(502)) break;
            require(movie.starts == 1 && movie.name == "C2_233" &&
                    w.get_byte(f.game->pawn, "CurWonderlandDress") == 2 &&
                    w.get_byte(f.player->controller(), "StoryModeSaveDressID") == 2, "intro or water dress failed");
            advance("C2_233 returned, WaterDress applied, crash checkpoint and title");
            break;
        case 3:
            if (place("Crash_01_AL_NPC", 1410, {-104236.6f, 139415.7f, 13277.f}))
                advance("Crash Snark touch");
            break;
        case 4:
            if (kill("Crash_01_AL_NPC", 842)) advance("Crash Snark damage");
            break;
        case 5:
            if (!n(469) || stream.level_loaded(prefix + "Crash_01_AL_NPC")) break;
            require(level("Crash_01_AL") && level("Crash_01_AL_S"), "Crash unload removed siblings");
            if (place("Crash_01_AL_S", 112, {-92116.9f, 149637.4f, 11396.f}))
                advance("reached Big Memory ContextActor");
            break;
        case 6:
            if (f.frame == last + 1) {
                actor_set_physics(w, f.game->pawn, 1);
                auto* context = at(f, "Crash_01_AL_S", 112);
                require(w.get_object(f.game->pawn, "CurrentContextActor") == context, "memory context not selected");
                const auto used = f.player->set_context_button(true);
                require(used.dispatched && used.script_ok, "memory Use input did not dispatch");
                f.player->set_context_button(false);
            }
            follow_teleport(491, 356);
            if (!n(430)) break;
            require(n(491) && n(509) && n(427) && level("Town_01") &&
                    movie.starts == 2 && movie.name == "C2_BM", "Big Memory did not finish through cooked transfer");
            advance("Big Memory teleported and admitted Town_01");
            break;
        case 7:
            if (!act("Town_01_S", 3706)) break;
            if (w.get_bool(at(f, "Town_01_S", 3706), "bActive")) break;
            destroy_actor("Town_01_S", 7);
            advance("Town_01 scene and switch");
            break;
        case 8:
            if (!act("Town_01_S", 3678)) break;
            if (place("Town_01_NPC", 2517, {17215.56f, 179495.14f, 42573.2f}))
                advance("Town_01 Lost Soul touch");
            break;
        case 9: {
            auto* soul = spawned(f, "Town_01_NPC", 1530);
            if (!attached(f, soul)) break;
            if (attacks == 0) {
                fire_notify(f, soul, "Town_01_NPC", 73);
                ++attacks;
            } else if (attacks == 1 && fired(w, soul, "AliceGame.NPCWeapon_LostSoul_Range",
                       "AliceGame.LostSoulProjectile", {"LeftRange1", "LeftRange2", "LeftRange3"})) {
                fire_notify(f, soul, "Town_01_NPC", 74);
                ++attacks;
            } else if (attacks == 2 && fired(w, soul, "AliceGame.NPCWeapon_LostSoul_Range_2",
                       "AliceGame.LostSoulProjectile", {"RightRange1", "RightRange2", "RightRange3"})) {
                damage(f, soul);
                advance("Town_01 Lost Soul fired both cooked notifies and died");
            }
            break;
        }
        case 10:
            if (!entered && !act("Town_01_NPC", 1562)) break;
            entered = true;
            if (place("Town_02_NPC", 2513, {28588.f, 168928.f, 41325.f}))
                advance("Town_02 Lost Soul touch");
            break;
        case 11:
            if (kill("Town_02_NPC", 1525)) advance("Town_02 Lost Soul death");
            break;
        case 12:
            if (!n(471) || stream.level_loaded(prefix + "Town_02_NPC")) break;
            if (place("P", 751, {34936.f, 172930.f, 41604.f}))
                advance("TUnder cave approach touch");
            break;
        case 13:
            if (!n(420)) break;
            require(n(448) && level("TUnder_01"), "TUnder did not save at cave approach");
            if (place("Town_Exit_NPC", 1600, {30944.f, 165072.f, 41392.f}))
                advance("TUnder checkpoint and Town Exit encounter");
            break;
        case 14: {
            // The prefab's first Matinee pawn is not one of the three gate inputs.
            const int factories[] = {855, 850, 845, 860};
            std::vector<Object*> enemies;
            for (int factory : factories) {
                auto* enemy = spawned(f, "Town_Exit_NPC", factory);
                if (!attached(f, enemy)) break;
                enemies.push_back(enemy);
            }
            if (enemies.size() != std::size(factories)) break;
            for (auto* enemy : enemies) damage(f, enemy);
            advance("Town Exit authored pawns took lethal damage");
            break;
        }
        case 15:
            if (!n(418)) break;
            require(n(474) && n(453) && !stream.level_loaded(prefix + "Town_Exit_NPC"),
                    "Town Exit did not unload and save");
            if (place("TOut_01_NPC", 2508, {42253.29f, 160397.08f, 41152.f}))
                advance("Town Exit completion then TOut Lost Soul touch");
            break;
        case 16:
            if (kill("TOut_01_NPC", 1523)) advance("TOut Lost Soul death");
            break;
        case 17:
            if (!n(475) || stream.level_loaded(prefix + "TOut_01_NPC")) break;
            if (place("P", 746, {50772.06f, 157795.64f, 42107.65f}))
                advance("TOut unload and Theatre transfer touch");
            break;
        case 18:
            follow_teleport(490, 346);
            if (!n(454)) break;
            require(n(508) && level("Town_03") && level("Town_03_S") && level("Cin_242"),
                    "Theatre wait did not finish with authored levels");
            if (place("Cin_242", 423, {-29030.f, 102206.f, -958.f}))
                advance("Theatre checkpoint and Cin_242 touch");
            break;
        case 19:
            if (!n(451) || !n(479) || !act("Town_03_S", 1494)) break;
            require(movie.starts == 3 && movie.name == "C2_243" && w.chapter_travel().map.empty(),
                    "Theatre return is not chapter travel");
            break_actor("Town_03_S", 188);
            advance("Theatre movie returned, Town_03 star damaged");
            break;
        case 20:
            if (!entered && !act("Town_03_S", 1479)) break;
            entered = true;
            if (place("Town_04_NPC", 2652, {-30080.54f, 94975.38f, -1556.77f}))
                advance("Town_03 spawn and Town_04 Crab touch");
            break;
        case 21:
            if (integer(at(f, "Town_04_NPC", 1750), "ValueA") != 0)
                throw std::runtime_error("Town_04 counter changed before regular deaths");
            if (kill("Town_04_NPC", 1646)) advance("intro Cannon Crab death");
            break;
        case 22: {
            if (!attached(f, spawned(f, "Town_04_NPC", 1643)) ||
                !attached(f, spawned(f, "Town_04_NPC", 1655))) break;
            require(integer(at(f, "Town_04_NPC", 1750), "ValueA") == 0 &&
                    !act("Town_04_NPC", 1637), "intro death incorrectly counted");
            auto* crab = spawned(f, "Town_04_NPC", 1643);
            if (attacks == 0) {
                fire_notify(f, crab, "Town_04_NPC", 28);
                ++attacks;
                break;
            }
            if (!fired(w, crab, "AliceGame.NPCWeapon_CannonCrab_Range", "AliceGame.CannonCrabProjectile", {"Bullet1"}))
                break;
            require(kill("Town_04_NPC", 1643), "missing first regular crab");
            advance("intro death spawned exactly two regular Cannon Crabs");
            break;
        }
        case 23:
            if (integer(at(f, "Town_04_NPC", 1750), "ValueA") != 1) break;
            require(!act("Town_04_NPC", 1637) && !act("Town_04_S", 1121),
                    "one regular Crab erroneously cleared the encounter");
            require(kill("Town_04_NPC", 1655), "missing second regular crab");
            advance("one regular Crab insufficient, second regular Crab killed");
            break;
        case 24:
            if (!n(470) || !act("Town_04_S", 1121) ||
                w.get_bool(at(f, "Town_04_S", 1114), "bActive")) break;
            require(!n(492) && !stream.level_loaded(prefix + "Town_04_NPC"),
                    "clearing Crabs must unload only NPCs without teleporting");
            if (place("Town_04_S", 1407, {-30750.9f, 89559.4f, 1607.85f}))
                advance("Town_04 jump pad key and physical Octopus entrance");
            break;
        case 25:
            follow_teleport(492, 357);
            if (!n(450)) break;
            if (place("Oct_01_S", 2025, {81155.67f, -169523.94f, 1504.f}))
                advance("Octopus transfer checkpoint and intro contact");
            break;
        case 26:
            if (!act("Oct_01_S", 1618)) break;
            advance("Octopus chase on intro completion");
            break;
        case 27:
            stream.set_view_location({72265.39f, -178869.4f, 2088.38f});
            if (!level("Oct_02_S") || !live("Oct_02_S", 273)) break;
            break_actor("Oct_02_S", 273);
            advance("Oct_02 first find hit");
            break;
        case 28:
            if (!act("Oct_02_S", 2148)) break;
            require(!act("Oct_02_S", 2147), "first Oct_02 key emitted both finds");
            stream.set_view_location({91042.58f, -175304.03f, 3140.f});
            break_actor("Oct_02_S", 272);
            advance("Oct_02 first RaiseJellyPlats key, then second hit");
            break;
        case 29:
            if (!entered && !act("Oct_02_S", 2147)) break;
            entered = true;
            stream.set_view_location({99584.f, -175440.f, 4800.f});
            if (!level("Oct_03_S") || !act("Oct_03_S", 1932)) break;
            if (f.frame - last < 190) break;
            if (place("Oct_03_S", 2437, {99584.f, -175440.f, 4800.f}))
                advance("Oct_02 second RaiseJellyPlats key and Oct_03 door touch");
            break;
        case 30:
            if (!n(419) || !act("Oct_03_NPC", 1589)) break;
            require(n(452), "Octopus combat armed before checkpoint");
            if (place("Oct_03_NPC", 319, {101296.f, -174448.f, 4080.f}))
                advance("Oct_03 reverse saved before arming fight, then touched local spawn");
            break;
        case 31:
            if (kill("Oct_03_NPC", 1534)) advance("Oct_03 single Lost Soul death");
            break;
        case 32:
            if (!n(472) || stream.level_loaded(prefix + "Oct_03_NPC")) break;
            stream.set_view_location({112312.3f, -171571.34f, 4986.f});
            require(level("Oct_03_S"), "Oct_03 NPC unload removed library sidecar");
            break_actor("Oct_03_S", 210);
            advance("Oct_03 NPC-only unload and library actor damage");
            break;
        case 33:
            if (!act("Oct_03_S", 1923)) break;
            require(!n(456) && !n(442) && w.chapter_travel().map.empty(), "library open travelled without the exit touch");
            if (place("Oct_03_S", 2432, {117123.74f, -174940.6f, 5434.65f}))
                advance("library opened, then separate exit touch");
            break;
        case 34:
            if (!n(457)) break;
            require(n(456) && n(425) && !n(442), "exit must save and delay before travel");
            advance("exit save activated its inherited delay");
            break;
        case 35:
            break; // Let the authored delay invoke LoadChapter(22).

        }
        if (f.frame - last > 3400) {
            std::cerr << "route stalled at stage " << stage << " movies " << movie.starts << ' ' << movie.name
                      << " saves " << n(447) << " title " << n(502) << '\n';
            return false;
        }
        return true;
    };
    Host host;
    require(!run_scenario(host, opt, nullptr), "route scenario failed");
    require_clean(host, opt.release_packages, 3);
    require(stage == 36, "incomplete route stage " + std::to_string(stage));
    if (!opt.save_dir.empty()) require(host.writes == 10, "missing authored checkpoint writes, observed " +
                                       std::to_string(host.writes));
}

} // namespace

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::string lane = argv[1], mode = argv[2];
    const auto* packages = std::getenv("AMR_CH2_DEPTHS_PACKAGES");
    const auto* coalesced = std::getenv("AMR_CH2_COALESCED");
    if (!packages || !coalesced) return 77;
    require(mode == "retained" || mode == "nrm1", "unknown package mode");
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.start = "playerstart";
    opt.kismet_trace = lane == "route";
    opt.vm_log_distinct = true;
    opt.retail_extent = true;
    opt.stock_streaming_kismet = true;
    opt.collision_cache_disabled = true;
    opt.release_packages = mode == "nrm1";
    if (lane == "graph") static_graph(opt);
    else if (lane == "route") {
        if (const auto* save = std::getenv("AMR_CH2_DEPTHS_SAVE")) opt.save_dir = save;
        route(opt);
    } else require(false, "unknown fixture lane");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ch2-depths: " << e.what() << '\n';
    return 1;
}
