#include "core/actor_collision.h"
#include "core/natives_engine.h"
#include "core/game.h"
#include "core/kismet.h"
#include "core/particle_source.h"
#include "core/player.h"
#include "core/scenario.h"
#include "core/sphinx/world_service.h"
#include "core/streaming.h"
#include "core/ui_bridge.h"
#include "core/weapon_contact.h"
#include "core/world.h"
#include "sphinx_test_support.h"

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
const std::string prefix = "Chapter2_W1_";

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

struct Host final : ScenarioHost {
    bool no_reopens = false, clean = true;
    int retention_images = 0, writes = 0;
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
            no_reopens = true;
            clean &= row == "gameplay package reopens 0";
        }
        if (row.rfind("script error groups ", 0) == 0) clean &= row == "script error groups 0";
        if (row.rfind("native retention: ", 0) == 0) ++retention_images;
        if (row.rfind("checkpoint write OK", 0) == 0) ++writes;
        std::cout << row << '\n';
    }
    void error(const std::string& line) override { std::cerr << line << '\n'; }
};

Object* in_package(const ScenarioFrame& f, const std::string& name, int index) {
    for (const auto& p : f.linker->packages())
        if (p->name() == name) return f.linker->resolve(p.get(), index);
    return nullptr;
}

Object* at(const ScenarioFrame& f, const std::string& suffix, int index) {
    return in_package(f, prefix + suffix, index);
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

double brush_distance(const ScenarioFrame& f, int index, Vec3 point) {
    auto* volume = at(f, "P", index);
    const auto origin = f.world->get_vec(volume, "Location");
    const auto r = f.world->get_rot(volume, "Rotation");
    require(!r.yaw && !r.pitch && !r.roll, "static plane probe assumes axis-aligned brushes");
    point = {point.x - origin.x, point.y - origin.y, point.z - origin.z};
    double nearest = std::numeric_limits<double>::infinity();
    const auto hulls = prop(prop(volume, "CollisionComponent").object(), "BrushAggGeom").field("ConvexElems");
    hulls.each([&](auto elem) {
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

void graph(const ScenarioFrame& f, bool completion = false) {
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
    for (const auto& pkg : f.linker->packages()) {
        const auto& name = pkg->name();
        const bool crash = completion && name == "Chapter2_W2_P";
        const bool game = completion && name == "AliceGame" &&
            f.world->world_info()->package->name() != "Chapter2_W2_P";
        if (name.rfind(prefix, 0) != 0 && !crash && !game) continue;
        for (size_t i = 1; i <= pkg->exports().size(); ++i) {
            auto* o = f.linker->resolve(pkg.get(), int32_t(i));
            if (!o || !o->props || !o->cls) continue;
            const auto& cls = o->cls->path();
            if (game && i != 20637 && i != 17780 && i != 15090 &&
                i != 18406 && i != 18407 && i != 18410 && i != 18411) continue;
            if (!game && cls.find("Seq") == std::string::npos && cls.find("Interp") == std::string::npos &&
                cls.find("Volume") == std::string::npos && cls.find("Trigger") == std::string::npos &&
                cls.find("PathNode") == std::string::npos && cls.rfind("GFxUI.", 0) != 0 &&
                cls != "Engine.PlayerStart" && cls != "Engine.WorldInfo" &&
                cls != "Engine.LevelStreamingKismet" && cls != "Engine.StaticMeshComponent" &&
                cls != "AliceGame.AliceGameSkeletalMeshActorMAT" && cls != "Engine.CameraActor" && cls != "Engine.CylinderComponent" &&
                cls != "Engine.PhysicalMaterial" && cls != "AliceGame.AlicePhysicalMaterial" &&
                cls != "AliceGame.ContextActor" && cls != "AliceGame.JumpPadGrowing" &&
                cls != "AliceGame.AliceGameIceSnarkPawn" && cls != "Engine.ActorFactorySphinx" &&
                cls != "Kynapse.ActorFactorySphinx" &&
                !(completion && (cls.find("AnimNotify") != std::string::npos ||
                                 cls.find("Sphinx") != std::string::npos ||
                                 cls == "AliceGame.GameBreakableActor" ||
                                 cls == "AliceGame.RailRideActor"))) continue;
            const auto key = (crash || game ? name : name.substr(prefix.size())) + ' ' + std::to_string(i);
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
            prop(o, "Conditions").each([&](auto row) {
                std::cout << "graph condition " << key << ' ';
                print_value(row.field("CheckCondition"));
                std::cout << ' ' << row.field("AdditionPassParam").template as<int32_t>(PropKind::Int)
                          << ' ' << row.field("CheckParam").template as<int32_t>(PropKind::Int) << '\n';
            });
            prop(o, "Levels").each([&](auto row) {
                auto name = row.field("LevelName").name();
                if (name == "None") name = prop(row.field("Level").object(), "PackageName").name();
                std::cout << "graph level " << key << ' ' << name << '\n';
            });
            prop(o, "PosTrack").field("Points").each([&](auto row) {
                const auto v = row.field("OutVal").template as<Vec3>(PropKind::Struct);
                std::cout << "graph move " << key << ' ' << v.x << ' ' << v.y << ' ' << v.z << '\n';
            });
            prop(o, "Arguments").each([&](auto row) {
                if (auto s = row.field("S"); s.property)
                    std::cout << "graph arg " << key << ' ' << std::quoted(s.text()) << '\n';
            });
            for (const char* field : {"LevelNames", "StreamingLevels", "EditorStreamingVolumes",
                                      "NPCAnimationParaConfigs", "WeaponParas", "EventPackages"})
                prop(o, field).each([&](auto row) {
                    std::cout << "graph array " << key << ' ' << field << ' ';
                    print_value(row);
                    std::cout << '\n';
                });
            if (completion) {
                for (const char* field : {"Indices", "DamageTypes", "ScriptEvents", "RandomJumpIndexList"})
                    prop(o, field).each([&](auto row) {
                        std::cout << "graph array " << key << ' ' << field << ' ';
                        print_value(row);
                        std::cout << '\n';
                    });
                prop(o, "Notifies").each([&](auto row) {
                    if (auto* note = row.field("Notify").object()) {
                        std::cout << "graph notify " << key << ' ' << id(note) << ' '
                                  << row.field("Time").template as<float>(PropKind::Float) << ' '
                                  << note->cls->path();
                        for (const char* field : {"WeaponClass", "Active", "AttackDamage", "RetriggerTime",
                                                  "MaxTriggerCount", "KnockBackParamConfigID", "DmgStrength",
                                                  "DamageForNPCs", "ActivateOnWeaponHit", "bAffectDodge"}) {
                            std::cout << ' ';
                            const auto value = prop(note, field);
                            if (value.property && value.data) print_value(value);
                            else std::cout << '-';
                        }
                        std::cout << '\n';
                    }
                });
                int level = 0;
                prop(o, "WeaponLevelData").each([&](auto row) {
                    ++level;
                    std::cout << "graph horselevel " << key << ' ' << level << ' ';
                    print_value(row.field("WLDP_RunningNoLockMeleeDamage"));
                    std::cout << ' ';
                    print_value(row.field("WLDP_SwitchMeleeDamage"));
                    std::cout << '\n';
                    row.field("ComboArray").each([&](auto combo) {
                        std::cout << "graph combo " << key << ' ' << level;
                        for (const char* field : {"AnimationName", "AnimationTransientName", "CanBreakTransient",
                                                  "PlayRate", "TransientPlayRate", "BlendInTime", "BlendOutTime",
                                                  "WeaponAnimationName", "Damage", "RadiusDamage"}) {
                            std::cout << ' ';
                            print_value(combo.field(field));
                        }
                        std::cout << '\n';
                    });
                });
                int variant = 0;
                prop(o, "m_ConditionArray").each([&](auto row) {
                    std::cout << "graph variant " << key << ' ' << variant << ' ';
                    for (const char* field : {"ConditionNameTag", "MConditionStateAttackDelay", "RConditionStateAttackDelay"}) {
                        print_value(row.field(field));
                        std::cout << ' ';
                    }
                    std::cout << '\n';
                    row.field("SubConditionChance").each([&](auto condition) {
                        std::cout << "graph subcondition " << key << ' ' << variant;
                        for (const char* field : {"ConditionType", "MiscActionChance", "ParamValue1",
                                                  "ParamStr1", "ParmWeaponType", "MiscEventIndex",
                                                  "bActived", "MaxTriggerTimes"}) {
                            std::cout << ' ';
                            print_value(condition.field(field));
                        }
                        std::cout << '\n';
                    });
                    ++variant;
                });
                for (const char* field : {"NewStaticMesh", "CollisionType", "FadeTime", "IncrementAmount",
                                          "LinkCount", "PlayRate", "Variable", "FindVarName", "MaxTriggerCount",
                                          "ReTriggerDelay", "bPlayerOnly", "DefaultValue", "FloatValue",
                                          "AliceDress", "LoadChapterName", "BranchIndex", "AnimNameIndex",
                                          "ConditionIndex", "WaitTime", "PackageNameTag",
                                          "SequenceType", "bKeepFiring", "CurWonderlandDress",
                                          "TimeLimitToCountFreezingHit", "FreezingHitTimesToTriggerFrozenState"})
                    if (const auto p = prop(o, field); p.property && p.data) {
                        std::cout << "graph field " << key << ' ' << field << ' ';
                        print_value(p);
                        std::cout << '\n';
                    }
            }
            for (const char* field : {"EventName", "VarName", "FindVarName", "PackageName", "ObjValue",
                                      "Originator", "CollisionComponent", "PostLoadedChapter", "newPhysics",
                                      "LevelName", "bShouldBlockOnLoad", "bOpen", "AutoCloseCount",
                                      "bHidePlayer", "bLooping", "bValue", "Duration", "InterpLength",
                                      "Location", "Rotation", "CollisionRadius", "AbilityToControl", "Chapter",
                                      "UIText", "Movie", "MethodName", "FSCommand", "MovieName", "bTakeFocus",
                                      "bCaptureInput", "DeathType", "Health", "HealthMax", "bSlide",
                                      "PhysMaterialOverride", "IntValue", "bEnable", "bEnableRadiusCheck",
                                      "ZoneVelocity", "bEnabled", "PawnArchetype", "TagName", "Time",
                                      "bSwitchToWonderland", "ValueA", "ValueB", "bDisabled", "bOpen",
                                      "Factory", "CameraPreset", "MatineePosition", "UIType", "UIID",
                                      "UITextToDisplay", "PawnDamageCollisionMode", "GameDamageCollisionMode",
                                      "ObjectArchetype", "HandlerName"}) {
                const auto p = prop(o, field);
                if (!p.property || !p.data) continue;
                std::cout << "graph field " << key << ' ' << field << ' ';
                print_value(p);
                std::cout << '\n';
            }
        }
    }
    if (completion) return;
    const auto camera = f.world->get_vec(at(f, "Cin_221", 8), "Location");
    std::cout << "graph camera Cin_221 208 " << camera.x << ' ' << camera.y << ' ' << camera.z << '\n';
    const Vec3 probes[] = {{113254.2421875f, -76914.140625f, 311.8563537597656f},
                           {112910.0234375f, -77717.796875f, 262.2712097167969f}};
    for (int i = 0; i < 2; ++i) {
        double margin = std::numeric_limits<double>::infinity();
        std::cout << "graph probe P " << i;
        for (int v = 130; v <= 147; ++v) {
            const auto side = brush_distance(f, v, probes[i]);
            if (side <= 0.) std::cout << ' ' << v;
            margin = std::min(margin, std::abs(side));
        }
        std::cout << ' ' << margin << '\n';
    }
    auto& w = *f.world;
    for (uint8_t n : {15, 16, 17, 18}) {
        require(w.load_chapter(w.get_object(f.game->game, "MyCheckPointManager"), n),
                "chapter config could not resolve index " + std::to_string(n));
        std::cout << "graph chapter P " << int(n) << ' ' << w.chapter_travel().map << ' '
                  << w.chapter_travel().chapter << '\n';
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
    require(actor_checked_far_move(w, pawn, point), "collision refused probe placement");
    std::cout << "probe contact " << suffix << ' ' << index << ' ' << point.x << ' ' << point.y << ' ' << point.z
              << " live " << w.is_live(trigger) << " overlap " << volume_encompasses(w, trigger, pawn) << '\n';
    tick_actor_collision(w, pawn);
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

void damage(const ScenarioFrame& f, Object* enemy) {
    require(attached(f, enemy), "test hit before the cooked death event was attached");
    auto& w = *f.world;
    require(w.get_object(w.get_object(enemy, "Controller"), "Pawn") == enemy,
            "factory did not possess spawned NPC");
    const int32_t hit = 10000;
    auto* instigator = f.player->controller();
    auto* type = f.linker->find_class("AliceGame.DmgType_VorpalBlade_Melee");
    require(w.event_parms(enemy, "TakeDamage", [&](Function* fn, uint8_t* data) {
        auto write = [&](const char* name, const auto& value) {
            if (const auto* p = fn->find_prop(names().make(name)))
                std::memcpy(data + p->offset, &value, sizeof value);
        };
        write("Damage", hit);
        write("DamageAmount", hit);
        write("InstigatedBy", instigator);
        write("EventInstigator", instigator);
        write("HitLocation", w.get_vec(enemy, "Location"));
        write("DamageType", type);
    }), "TakeDamage dispatch failed");
    std::cout << "probe damage " << enemy->path() << ' ' << integer(enemy, "Health") << '\n';
}

void packet(World& world, Object* victim, Object* controller, Object* type, int32_t damage) {
    require(victim && type, "invalid cooked damage fixture");
    require(world.event_parms(victim, "TakeDamage", [&](Function* fn, uint8_t* data) {
        const auto write = [&](const char* name, const auto& value) {
            if (const auto* p = fn->find_prop(names().make(name)))
                std::memcpy(data + p->offset, &value, sizeof value);
        };
        write("Damage", damage);
        write("DamageAmount", damage);
        write("DamageType", type);
        write("EventInstigator", controller);
        write("InstigatedBy", controller);
    }), "cooked damage call failed on " + victim->path());
}

void completion_combat(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto* alice = f.game->pawn;
    auto* player = f.player->controller();
    auto* cold = f.linker->find_class("AliceGame.DmgType_IceSnark");
    auto* sharp = f.linker->find_class("AliceGame.DmgType_General_Melee_Sharp1");
    const int health = integer(alice, "Health");
    struct Input { int count; float last, now; bool frozen; };
    const Input examples[] = {{0, 0, 10, false}, {1, 10, 10.05f, false}, {1, 10, 10.2f, false},
                              {1, 0, .4f, false}, {1, 10, 10.5f, false}, {0, 1, 1.2f, true}};
    for (size_t i = 0; i < std::size(examples); ++i) {
        const auto sample = examples[i];
        require(w.event(alice, "EndFrozen"), "could not reset Frozen state");
        if (sample.frozen) require(w.event(alice, "StartFrozen"), "could not enter Frozen state");
        const auto count = prop(alice, "CurFreezingHitTimes");
        require(count.property && count.data && count.property->pk == PropKind::Int, "missing freeze count");
        std::memcpy(const_cast<uint8_t*>(count.data), &sample.count, sizeof sample.count);
        w.set_float(alice, "LastTimeOfFreezingHit", sample.last);
        w.set_float(w.world_info(), "TimeSeconds", sample.now);
        packet(w, alice, player, cold, 0);
        const bool frozen = w.get_bool(alice, "bIsFrozen");
        require(integer(alice, "Health") == health, "zero Ice Snark packet changed Alice HP");
        std::cout << "witness freezing " << i << ' '
                  << w.get_float(alice, "LastTimeOfFreezingHit") << ' '
                  << integer(alice, "CurFreezingHitTimes") << ' ' << frozen << '\n';
        if (sample.frozen) {
            packet(w, alice, player, sharp, 8);
            require(!w.get_bool(alice, "bIsFrozen"), "positive non-IceSnark hit failed to end Frozen");
            std::cout << "witness freeze-ended 1\n";
        }
    }

    auto* wall = at(f, "Bottle1_01_S", 231);
    auto* horse = f.linker->find_class("AliceGame.DmgType_HobbyHorse_Melee");
    for (int32_t damage : {1, 2, 3, 8}) {
        std::string err;
        auto* placed = w.spawn(wall->cls, nullptr, {}, {0.f, 0.f, 20000.f}, {}, wall, &err);
        require(placed, "could not instance cooked wall " + err);
        packet(w, placed, player, horse, damage);
        const auto row = integer(placed, "CurrentBreakableStep");
        const float residual = prop(placed, "BreakableSteps").element(row).field("DamageThreshold")
            .as<float>(PropKind::Float);
        std::cout << "witness wall " << damage << ' ' << row << ' ' << residual << ' '
                  << !w.get_bool(placed, "bCollideActors") << '\n';
        w.destroy(placed);
    }

    auto* template_horse = in_package(f, "AliceGame", 20637);
    std::string err;
    auto* held = w.spawn(template_horse->cls, alice, {}, {}, {}, template_horse, &err, alice);
    require(held, "could not instance cooked Hobby Horse " + err);
    require(w.event_parms(held, "ChangeLevelData", [](Function* fn, uint8_t* data) {
        const auto* p = fn->find_prop(names().make("Level"));
        const int32_t level = 1;
        if (p) std::memcpy(data + p->offset, &level, sizeof level);
    }), "Hobby Horse cooked ChangeLevelData failed");
    const auto set_int = [](Object* object, const char* field, int32_t value) {
        const auto p = prop(object, field);
        require(p.property && p.property->pk == PropKind::Int, std::string("missing ") + field);
        std::memcpy(const_cast<uint8_t*>(p.data), &value, sizeof value);
    };
    set_int(held, "ComboMaxIndex", 2);
    auto* game = f.game->game;
    const auto difficulty = prop(game, "AliceWeaponDamageMultiplier");
    const int32_t diff_index = int(w.get_float(game, "GameDifficulty"));
    require(difficulty.property && diff_index >= 0 && diff_index < difficulty.property->array_dim,
            "expected cooked difficulty multiplier array");
    auto* diff = const_cast<uint8_t*>(difficulty.data) + diff_index * sizeof(float);
    float original_factor = 1.f;
    std::memcpy(&original_factor, diff, sizeof original_factor);
    int multiplier_sample = 0;
    for (const auto& factors : {std::pair{1.f, 1.f}, std::pair{1.2f, .8f}, std::pair{1.4f, 1.2f}}) {
        w.set_float(alice, "DamageScaling", factors.first);
        std::memcpy(diff, &factors.second, sizeof(float));
        w.set_byte(held, "CurrentComboState", 1);
        int32_t amount = -1;
        require(weapon_melee_damage(w, held, alice, nullptr, false, &amount), "Hobby Horse damage virtual failed");
        std::cout << "witness horse-damage " << multiplier_sample++ << ' ' << amount << '\n';
    }
    w.set_float(alice, "DamageScaling", 1.f);
    std::memcpy(diff, &original_factor, sizeof(float));
    w.set_byte(held, "CurrentComboState", 2);
    int32_t row_two = -1;
    require(weapon_melee_damage(w, held, alice, nullptr, false, &row_two) && row_two == 8,
            "Hobby Horse second cooked combo row did not deliver 8");
    std::cout << "witness horse-row-two " << row_two << '\n';

    auto* inventory = w.get_object(alice, "InvManager");
    auto* original_chain = w.get_object(inventory, "InventoryChain");
    auto* original_selection = w.get_object(alice, "Weapon");
    for (int branch = 0; branch != 3; ++branch) {
        w.set_object(alice, "pHobbyHorse", branch == 0 ? held : nullptr);
        w.set_object(inventory, "InventoryChain", branch == 1 ? held : original_chain);
        Object* result = nullptr;
        require(w.event_parms(alice, "GetHobbyHorse", {}, [&](Function* fn, const uint8_t* data) {
            std::memcpy(&result, data + fn->return_prop->offset, sizeof result);
        }), "GetHobbyHorse native failed");
        require(w.get_object(alice, "Weapon") == original_selection, "getter changed selection");
        std::cout << "witness horse-getter " << branch << ' ' << (result == held) << ' '
                  << (result == nullptr) << '\n';
    }
    w.set_object(inventory, "InventoryChain", original_chain);
    w.set_object(alice, "pHobbyHorse", nullptr);

    // The lab supplies an admitted overlap, not a retail trajectory. Put
    // the victim cylinder on a nonempty cooked breath bone box and let the
    // live weapon sample the geometry and own both repeat admissions.
    auto* template_snark = at(f, "Ice1_NPC_01", 220);
    auto* snark = w.spawn(template_snark->cls, nullptr, {}, {0.f, 0.f, 20000.f}, {},
                          template_snark, &err);
    require(snark, "could not instance cooked Snark " + err);
    auto* snark_inventory = w.get_object(snark, "InvManager");
    if (!snark_inventory) {
        snark_inventory = w.spawn(f.linker->find_class("Engine.InventoryManager"), snark,
                                  {}, {}, {}, nullptr, &err);
        require(snark_inventory, "failed to instance NPC inventory " + err);
        w.set_object(snark, "InvManager", snark_inventory);
    }
    if (!w.get_object(snark, "Controller")) w.set_object(snark, "Controller", player);
    const auto loadout = prop(snark, "WeaponParas").element(1);
    auto* breath_class = static_cast<Class*>(loadout.field("WeaponClass").object());
    auto* breath = w.spawn(breath_class, snark, {}, {}, {}, nullptr, &err, snark);
    require(breath, "could not instance cooked breath weapon " + err);
    w.set_object(snark, "Weapon", breath);
    w.set_object(snark_inventory, "InventoryChain", breath);
    const auto assets = loadout.field("CollisionPhysicsAssets");
    const auto receiver_assets = prop(breath, "SelfCollisionPhysicsAsset");
    require(assets.array().num == 2 && receiver_assets.data, "missing breath collision rows");
    auto& asset_array = *reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(receiver_assets.data));
    array_resize(asset_array, assets.array().num, sizeof(Object*));
    for (int32_t n = 0; n < asset_array.num; ++n)
        static_cast<Object**>(asset_array.data)[n] = assets.element(n).object();
    w.set_float(breath, "WeaponMeleeRange", loadout.field("WeaponMeleeRange").as<float>(PropKind::Float));
    auto* mesh = prop(snark, "Mesh").object();
    std::vector<MeleeBounds> bounds;
    require(weapon_melee_bounds(w, snark, mesh, assets.element(0).object(), bounds) && !bounds.empty(),
            "cooked breath physics asset produced no bone boxes");
    const auto& box = bounds.front();
    w.set_vec(alice, "Location", {(box.min.x + box.max.x) * .5f,
                                (box.min.y + box.max.y) * .5f, (box.min.z + box.max.z) * .5f});
    set_int(alice, "Health", 35);
    set_int(alice, "CurFreezingHitTimes", 0);
    w.set_float(w.world_info(), "TimeSeconds", 10.f);
    const auto raw = prop(breath, "InstantHitDamage").element(1);
    require(raw.data, "breath has no fire-mode 1 damage slot");
    const float prior_damage = 10.f;
    std::memcpy(const_cast<uint8_t*>(raw.data), &prior_damage, sizeof prior_damage);
    require(weapon_melee_notify(w, snark, at(f, "Ice1_NPC_01", 72)), "cooked breath notify not recognized");
    weapon_melee_tick(w, breath, 0.f);
    auto* hit_info = w.get_object(breath, "MeleeAttackActorList");
    const auto tracked = prop(hit_info, "AttackPawnList");
    if (tracked.array().num != 1) {
        const auto location = w.get_vec(alice, "Location");
        const auto origin = w.get_vec(snark, "Location");
        std::cout << "probe breath " << w.get_bool(alice, "bHidden") << ' '
                  << w.get_bool(breath, "bMeleeWeaponAbility") << ' '
                  << w.get_bool(breath, "bMeleeAttackCollisionTestActive") << ' '
                  << w.get_float(breath, "WeaponMeleeRange") << ' '
                  << location.x - origin.x << ' ' << location.y - origin.y << ' ' << location.z - origin.z
                  << " hit count " << tracked.array().num << '\n';
        for (const auto& [frame, line] : w.kismet()->trace_lines())
            if (line.find("melee") != std::string::npos || line.find("breath") != std::string::npos)
                std::cout << "probe breath trace " << frame << ' ' << line << '\n';
    }
    require(tracked.array().num == 1 && tracked.element(0).field("AttackActor").object() == alice,
            "the cooked breath bone box failed to admit exactly Alice");
    const auto remaining = [&] {
        return tracked.element(0).field("LeftTriggerCount").as<int32_t>(PropKind::Int);
    };
    const auto type = prop(breath, "InstantHitDamageTypes").element(1).object();
    std::cout << "witness breath 0 " << raw.as<float>(PropKind::Float) << ' ' << integer(alice, "Health")
              << ' ' << integer(alice, "CurFreezingHitTimes") << ' ' << remaining() << ' '
              << tracked.element(0).field("LeftRetriggerTime").as<float>(PropKind::Float) << ' '
              << type->path() << ' ' << (loadout.field("ProjectileArchetype").object() != nullptr)
              << ' ' << assets.element(0).object()->path() << ' ' << assets.element(1).object()->path() << '\n';
    w.set_float(w.world_info(), "TimeSeconds", 10.2f);
    weapon_melee_tick(w, breath, .099f);
    std::cout << "witness repeat 0 " << remaining() << ' ' << integer(alice, "Health") << '\n';
    weapon_melee_tick(w, breath, .00099f);
    std::cout << "witness repeat 1 " << remaining() << ' ' << integer(alice, "Health") << '\n';
    require(w.get_bool(alice, "bIsFrozen"), "second accepted breath did not enter cooked Frozen state");

    namespace sx = amr::sphinx;
    struct BranchSink final : sx::QueryPort {
        World& world;
        Object* pawn;
        BranchSink(World& w, Object* p) : world(w), pawn(p) {}
        bool action(sx::Handle, const sx::Image&, const sx::Action& action) override {
            if (uint8_t(action.opcode) != 13) return false;
            sx::write_anim_tree_branch(world, pawn, action.argument);
            return true;
        }
    } sink(w, snark);
    sx::Ports ports{sink}; // No animation port is needed for the non-latent write.
    for (const int branch : {1, 0, 99}) {
        const auto opcode = prop(at(f, "Ice1_NPC_01", 1759), "SequenceType").as<uint8_t>(PropKind::Byte);
        const auto image = sx::test::tape({sx::test::op(sx::Opcode(opcode), 0, branch),
                                          sx::test::op(sx::Opcode::Exit)});
        auto brain = sx::Brain::create(image, 0, sx::test::owner);
        require(brain && brain->start(0), "failed to enter anim branch action");
        const auto status = brain->step(0.f, {}, ports);
        const bool advanced = status == sx::Status::Boundary && brain->location().cursor == 3 &&
                              brain->step(0.f, {}, ports) == sx::Status::Complete;
        std::cout << "witness anim-branch " << branch << ' '
                  << integer(snark, "SphinxEventAnimTreeBranchIndex") << ' '
                  << advanced << '\n';
    }

    auto* toggle = at(f, "Ride_01_S", 2101);
    auto* rail = at(f, "Ride_01_S", 1859);
    for (int branch = 0; branch != 4; ++branch) {
        const int input = branch == 3 ? 0 : branch;
        w.set_bool(rail, "bActived", branch == 1);
        if (branch == 3) {
            for (int index : {1, 2}) {
                const auto impulse = prop(toggle, "InputLinks").element(index).field("bHasImpulse");
                bool_set(impulse.property, const_cast<uint8_t*>(impulse.data), true);
            }
        }
        require(w.kismet()->activate_input(toggle, input), "rail input invalid");
        std::cout << "witness rail " << branch << ' ' << w.get_bool(rail, "bActived") << ' '
                  << w.get_bool(player, "bInRailRideMode") << '\n';
    }
    auto* fire = at(f, "Ride_01_S", 1988);
    auto* target = at(f, "Ride_01_S", 2237);
    auto* turret = at(f, "Ride_01_S", 25);
    w.set_object(target, "ObjValue", turret);
    const auto actors = w.actors().size();
    require(w.kismet()->activate_input(fire, 0), "turret input invalid");
    const auto state = w.turret_fire_state(turret);
    std::cout << "witness turret 0 " << state.shooting << ' ' << state.keep_firing << ' '
              << (w.actors().size() != actors) << '\n';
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

int32_t int_row(const Object* obj, const char* field, int row, const int32_t* new_value);
int inventory_level(const ScenarioFrame& f, const char* weapon);

void routes(ScenarioOptions& opt, bool handoff, bool completion = false) {
    constexpr auto tun = "Tundra_01_NPC";
    constexpr auto slide = "Slide_01_NPC";
    constexpr auto ice = "Ice1_NPC_01";
    constexpr auto tundra_side = "Tundra_01_S";
    constexpr auto ice_side = "Ice1_01_S";
    Movie movie;
    opt.bink_backend = &movie;
    int stage = 0, last = 0, starting_health = 0, crash_save_frame = -1;
    std::set<Object*> hit;
    opt.chapter_arrival = handoff ? 13 : 15;
    opt.follow_chapter_travel = handoff || completion;
    if (handoff) {
        opt.levels = {"Chapter2_L1_P"};
        opt.native_retention_file.clear();
    }
    opt.ticks = completion ? 14500 : handoff ? 10000 : 6000;
    opt.frames.ui_input = [&](const ScenarioFrame& f) {
        f.world->ui().set_buttons(stage == 16 || stage == 18 || (completion && stage == 37)
                                  ? ui_button(UiButton::Accept) : 0);
        return true;
    };
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& w = *f.world;
        auto& stream = *streaming_instance();
        const auto level = [&](const std::string& suffix) { return stream.level_visible(prefix + suffix); };
        const auto n = [&](const std::string& suffix, int index) { return count(f, suffix, index); };
        const auto advance = [&](const char* label) {
            std::cout << "witness route " << stage << ' ' << f.frame << ' ' << label << '\n';
            ++stage;
            last = f.frame;
        };
        const auto level_enemies = [&](const char* suffix, const char* type = nullptr) {
            std::vector<Object*> result;
            auto* wanted = type ? f.linker->find_class(type) : w.pawn_class();
            for (auto* ev : w.kismet()->events()) {
                if (!ev->outer || !ev->outer->package || ev->outer->package->name() != prefix + suffix || !ev->cls ||
                    ev->cls->path() != "Engine.SeqEvent_Death") continue;
                auto* pawn = w.get_object(ev, "Originator");
                if (!pawn || pawn->export_index >= 0 || !pawn->is_a(wanted) ||
                    !w.is_live(pawn) || integer(pawn, "Health") <= 0 ||
                    std::find(result.begin(), result.end(), pawn) != result.end()) continue;
                result.push_back(pawn);
            }
            return result;
        };
        if (w.world_info()->package->name() == "Chapter2_W2_P") {
            require(completion && stage == 43 && w.chapter_arrival() == 18, "unexpected Crash arrival");
            const auto o = [&](int export_id) { return in_package(f, "Chapter2_W2_P", export_id); };
            const auto activated = [&](int export_id) { return integer(o(export_id), "ActivateCount"); };
            if (!activated(416)) return true;
            if (w.get_byte(f.game->pawn, "CurWonderlandDress") != 2 && f.frame < 120) return true;
            for (const auto& [frame, line] : w.kismet()->trace_lines())
                if (line.find("Dress") != std::string::npos || line.find("OnSwitchLand") != std::string::npos)
                    std::cout << "probe crash " << frame << ' ' << line << '\n';
            require(integer(o(517), "TriggerCount") == 1 && activated(487) == 1 &&
                    activated(483) == 1 && activated(440) == 1 && activated(503) == 1 &&
                    activated(444) == 1 && activated(480) == 1 &&
                    w.get_byte(f.game->pawn, "CurWonderlandDress") == 2,
                    "Chapter_18 teleport/dress/wait/save mismatch, dress " +
                    std::to_string(w.get_byte(f.game->pawn, "CurWonderlandDress")) + " story " +
                    std::to_string(w.get_byte(f.player->controller(), "StoryModeSaveDressID")) +
                    " dress action " + std::to_string(activated(440)) + " archetype " +
                    std::to_string(w.get_byte(f.game->pawn, "ArcheTypeID")));
            for (const char* name : {"Chapter2_W2_Crash_01", "Chapter2_W2_Crash_01_AL", "Chapter2_W2_Cin_232"})
                require(stream.level_visible(name), std::string("Crash wait omitted ") + name);
            advance("Chapter_18 WaterDress and three visible levels before Save and PlayCin232");
            return false;
        }
        if (w.world_info()->package->name() == "Chapter2_L1_P") {
            if (f.frame == 0) stream.set_view_location({-41575.8f, -9525.95f, 1478.7f});
            if (f.frame == 850) {
                // A fixture profile with independent permissions and a
                // distinct weapon level makes story persistence observable.
                require(w.get_bool(f.game->pawn, "bInLondon"), "Docks did not select London pawn");
                w.set_bool(f.game->pawn, "bCanShrinkBackupWonderLand", true);
                w.set_bool(f.game->pawn, "bCanEnableSonarBackupWonderLand", false);
                const int32_t rank = 2;
                int_row(f.player->controller(), "WeaponLevel", 0, &rank);
                Object* trigger = nullptr;
                for (const auto& p : f.linker->packages())
                    if (p->name() == "Chapter2_L1_Cin_214") trigger = f.linker->resolve(p.get(), 626);
                require(trigger && actor_checked_far_move(w, f.game->pawn, w.get_vec(trigger, "Location")),
                        "Docks outro could not be contacted");
                tick_actor_collision(w, f.game->pawn);
            }
            return true;
        }
        switch (stage) {
        case 0:
            if (!n("P", 265)) break;
            require(n("P", 271) && n("P", 266) && n("P", 288) && n("P", 238) &&
                    triggers(f, "P", 298) == 1 && level("Tundra_01") && level("Cin_221") &&
                    !w.get_bool(f.game->pawn, "bInLondon"), "entry did not pass cooked wait and switch");
            if (handoff)
                require(w.get_bool(f.game->pawn, "bCanShrink") &&
                        !w.get_bool(f.game->pawn, "bCanEnableSonar") &&
                        int_row(f.player->controller(), "WeaponLevel", 0, nullptr) == 2 &&
                        inventory_level(f, "AliceGame.VorpalBlade") == 2,
                        "story travel lost the Docks profile");
            starting_health = integer(f.game->pawn, "HealthMax");
            advance("entry wait and walking");
            break;
        case 1:
            if (!n("P", 241)) break;
            require(n("P", 224) == 1 && n("P", 287) == 1 && n("P", 264) == 1 &&
                    !stream.level_loaded(prefix + "Cin_221"), "intro did not complete and unload");
            require(integer(f.game->pawn, "HealthMax") == starting_health + 8,
                    "cooked chapter health upgrade did not add eight");
            require(level(tun), "Tundra combat not visible");
            stream.set_view_location(actor_shape(w, at(f, tun, 4340)).location);
            contact(f, tun, 4340);
            advance("post-cinematic checkpoint and Tundra trigger contact");
            break;
        case 2: {
            auto* shield = spawned(f, tun, 2986);
            if (f.frame - last < 55) break;
            require(attached(f, shield), std::string("shield death event missing for ") +
                    (shield ? shield->path() : "null Spawned variable"));
            require(triggers(f, tun, 3101) == 1, "Tundra trigger did not receive player contact");
            damage(f, shield);
            advance("shield death submitted through cooked damage");
            break;
        }
        case 3:
            if (integer(at(f, tun, 3070), "ValueA") != 1) break;
            require(integer(at(f, tun, 3069), "ValueA") == 0 && !spawned(f, tun, 2991),
                    "Shield death selected the Mini reinforcement");
            if (auto* mini = spawned(f, tun, 2989); attached(f, mini)) damage(f, mini);
            else break;
            advance("first Mini death submitted");
            break;
        case 4:
            if (!attached(f, spawned(f, tun, 2991))) break;
            require(integer(at(f, tun, 3069), "ValueA") == 1 && !n("P", 242),
                    "first Mini did not spawn exactly one reinforcement");
            for (int factory : {2988, 2990, 2991}) damage(f, spawned(f, tun, factory));
            advance("reinforcement spawned and remaining Tundra deaths submitted");
            break;
        case 5:
            if (!n("P", 242)) break;
            require(integer(at(f, tun, 3070), "ValueA") == 5 && !n("P", 259),
                    "Tundra checkpoint did not precede the five-death unload");
            advance("five deaths made Tundra checkpoint");
            break;
        case 6:
            if (stream.level_loaded(prefix + tun) || !n(tundra_side, 2817)) break;
            require(w.get_bool(at(f, tundra_side, 549), "bEnable") &&
                    !w.get_bool(at(f, tundra_side, 549), "bEnableRadiusCheck"),
                    "PopMushroom did not enable the placed pad");
            advance("Tundra NPC unloaded and Matinee grew the mushroom");
            break;
        case 7:
            if (n(tundra_side, 2841) < 2) break;
            stream.set_view_location(location(f, "P", 142));
            advance("exit cinematic finished");
            break;
        case 8:
            if (!level(slide)) break;
            contact(f, slide, 3772);
            advance("Slide wandering trigger contact");
            break;
        case 9:
            if (f.frame - last < 65) break;
            require(triggers(f, slide, 2733) == 1 && triggers(f, slide, 2734) == 0,
                    "Slide wandering and fighting triggers crossed");
            contact(f, slide, 3771);
            advance("Slide fight trigger contact");
            break;
        case 10:
        case 11:
            if (f.frame - last < 65) break;
            require(triggers(f, slide, 2734) == 1, "Slide fight event missing");
            for (auto* ev : w.kismet()->events()) {
                if (!ev->outer || ev->outer->package != at(f, slide, 2680)->package ||
                    !ev->cls || ev->cls->path() != "Engine.SeqEvent_Death") continue;
                auto* pawn = w.get_object(ev, "Originator");
                if (!pawn || !w.is_live(pawn) || integer(pawn, "Health") <= 0 ||
                    pawn->export_index >= 0 || !hit.insert(pawn).second) continue;
                if (stage == 10 && pawn->cls->path() != "AliceGame.AliceGameDoomGeneralPawn") {
                    hit.erase(pawn);
                    continue;
                }
                damage(f, pawn);
            }
            require(hit.size() == (stage == 10 ? 2 : 6), "wrong number of Slide spawn/death bindings: " +
                    std::to_string(hit.size()));
            advance(stage == 10 ? "two Slide contributions" : "six Slide death bindings");
            break;
        case 12:
            if (!n("P", 257)) break;
            require(w.get_bool(at(f, "P", 142), "bDisabled"), "Slide volume not disabled");
            stream.set_view_location(location(f, "P", 136));
            advance("Slide Matinee terminal and explicit NPC unload");
            break;
        case 13:
            if (!level(ice) || !level(ice_side)) break;
            require(!inventory_level(f, "AliceGame.HobbyHorse") && !w.get_bool(at(f, ice_side, 10), "bEnabled"), "premature pickup");
            contact(f, ice, 1934);
            advance("Ice1 touch reveals Hobby Horse only");
            break;
        case 14:
            if (!w.get_bool(at(f, ice_side, 10), "bEnabled")) break;
            require(!inventory_level(f, "AliceGame.HobbyHorse") && !triggers(f, ice_side, 658) && !spawned(f, ice, 1121),
                    "touch or Matinee auto-granted weapon or spawned Snark");
            contact(f, ice_side, 10);
            actor_set_physics(w, f.game->pawn, 1);
            require(f.player->set_context_button(true).script_ok, "cooked context input failed");
            f.player->set_context_button(false);
            advance("Hobby Horse context pressed");
            break;
        case 15:
        case 17: {
            auto* movie = w.ui().focused();
            if (!movie || !w.ui().runtime().listening(w.ui().runtime().focused())) break;
            const auto expected = stage == 15 ? UiAsset::WeaponFound : UiAsset::HobbyHorse;
            require(ui_movie_asset(w, movie) == expected && w.ui().runtime().captures() && !spawned(f, ice, 1121),
                    "wrong focused popup or pickup state " + movie->path());
            require(inventory_level(f, "AliceGame.HobbyHorse") == 1, "Hobby Horse was not present at live inventory level 1");
            advance("accepted focused GFx movie");
            break;
        }
        case 16:
        case 18:
            advance("released Accept to dispatch real GFx onClose");
            break;
        case 19:
            if (!attached(f, spawned(f, ice, 1121))) break;
            require(triggers(f, ice_side, 66) == 1 && triggers(f, ice_side, 67) == 1 &&
                    !spawned(f, ice, 1109) && !spawned(f, ice, 1103) && !spawned(f, ice, 1118),
                    "intro was not isolated from regular wave");
            damage(f, spawned(f, ice, 1121));
            advance("IceSnark Intro killed through TakeDamage");
            break;
        case 20:
            for (int factory : {1109, 1103, 1118})
                if (!attached(f, spawned(f, ice, factory))) return true;
            require(integer(at(f, ice, 1245), "ValueA") == 0, "Intro counted towards regular Snark gate");
            for (int factory : {1109, 1103, 1118}) damage(f, spawned(f, ice, factory));
            advance("three regular Ice Snark kills submitted");
            break;
        case 21:
            if (!n("P", 243)) break;
            require(n("P", 260) == 1 && !stream.level_loaded(prefix + ice),
                    "icicle Matinee did not unload Ice1 NPC sidecar");
            stream.set_view_location(location(f, "P", 444));
            advance("three-count icicles finished and Ice1 checkpoint saved");
            break;
        case 22:
            if (!level("Bottle2_NPC_01")) break;
            contact(f, "P", 444);
            advance("Bottle2 trigger contact");
            break;
        case 23:
            if (!n("P", 225)) break;
            require(n("P", 245) == 1 && triggers(f, "Bottle2_NPC_01", 3822) == 1,
                    "Bottle2 did not broadcast from Save to its NPC sidecar");
            if (!completion) stream.set_view_location(location(f, "P", 133));
            advance("Bottle2 save and encounter broadcast");
            break;
        case 24:
            if (completion) {
                constexpr auto snark = "AliceGame.AliceGameIceSnarkPawn";
                const auto enemies = level_enemies("Bottle2_NPC_01", snark);
                if (enemies.size() != 2 || f.frame - last < 80) break;
                require(!triggers(f, "Bottle2_NPC_01", 3867) &&
                        level_enemies("Bottle2_NPC_01").size() == 2,
                        "Bottle2 checkpoint admitted the combat lane");
                contact(f, "Bottle2_NPC_01", 5600);
                advance("Bottle2 checkpoint spawned only two wandering Snarks, then touched combat trigger");
                break;
            }
            if (!level("Cin_223")) break;
            contact(f, "Cin_223", 302);
            advance("Cin_223 trigger contact");
            break;
        case 25:
            if (completion) {
                const auto enemies = level_enemies("Bottle2_NPC_01");
                if (enemies.size() != 3 || f.frame - last < 65) break;
                require(triggers(f, "Bottle2_NPC_01", 3867) == 1, "Bottle2 physical fight event missing");
                damage(f, enemies[0]);
                damage(f, enemies[1]);
                advance("Bottle2 fight admitted shield and retained both Snark spawns");
                break;
            }
            if (!movie.running) break;
            require(movie.starts == 1 && movie.name == "C2_223", "wrong Bink request");
            movie.running = false;
            advance("C2_223 backend playback finished");
            break;
        case 26:
            if (completion) {
                const auto enemies = level_enemies("Bottle2_NPC_01");
                if (enemies.size() != 2 || f.frame - last < 65) break;
                require(integer(at(f, "Bottle2_NPC_01", 3810), "ValueA") == 2 &&
                        integer(at(f, "Bottle2_NPC_01", 3811), "ValueA") == 2,
                        "Bottle2 Mini reinforcement was not the second-death continuation");
                for (auto* enemy : enemies) damage(f, enemy);
                advance("Bottle2 Mini admitted at two deaths, remaining two NPCs submitted");
                break;
            }
            if (!n("P", 226)) break;
            require(n("P", 273) == 1 && n("P", 293) == 1 && n("P", 240) == 1 &&
                    level("Ride_01") && level("Ride_01_S"), "Ride entered without authored wait and save");
            advance("Ride boundary and StartBoatRide");
            return false;
        case 27:
            if (integer(at(f, "Bottle2_NPC_01", 3811), "ValueA") != 4) break;
            require(!n("P", 258) && !n("P", 239) && !n("Bottle2_01_S", 985),
                    "fourth death bypassed Bottle2 delay or Matinee");
            advance("fourth Bottle2 death scheduled delayed gate opening");
            break;
        case 28:
            if (!n("P", 239)) break;
            require(n("Bottle2_01_S", 984) == 1 && n("P", 258) == 1 &&
                    !stream.level_loaded(prefix + "Bottle2_NPC_01"),
                    "Bottle2 checkpoint preceded gate collision change or NPC unload");
            require(stream.request(prefix + "Ship_NPC", true), "Ship NPC stream missing");
            advance("Bottle2 gate Matinee completed before collision off, unload and Save");
            break;
        case 29:
            if (!level("Ship_NPC")) break;
            contact(f, "Ship_NPC", 1523);
            advance("touched Ship Dynamic Snark lane");
            break;
        case 30: {
            const auto enemies = level_enemies("Ship_NPC");
            if (enemies.size() != 1 || f.frame - last < 90) break;
            damage(f, enemies.front());
            advance("first Ship Snark died through cooked TakeDamage");
            break;
        }
        case 31:
            if (!n("Ship_NPC", 954)) break;
            require(!n("P", 261) && level("Ship_NPC"), "first Ship completion unloaded the sidecar");
            contact(f, "Ship_NPC", 1522);
            advance("first completion kept Ship loaded, then touched Distance-Based lane");
            break;
        case 32: {
            const auto enemies = level_enemies("Ship_NPC");
            if (enemies.size() != 1 || f.frame - last < 90) break;
            damage(f, enemies.front());
            advance("second Ship Snark died through cooked TakeDamage");
            break;
        }
        case 33:
            if (!n("P", 261) || stream.level_loaded(prefix + "Ship_NPC")) break;
            require(!n("P", 273) && !n("P", 226), "Ship completion substituted for Cin_223");
            stream.set_view_location(location(f, "P", 133));
            advance("second completion unloaded Ship NPC without travel");
            break;
        case 34:
            if (!level("Cin_223")) break;
            contact(f, "Cin_223", 302);
            advance("touched Cin_223 entrance");
            break;
        case 35:
            if (!movie.running) break;
            require(movie.starts == 1 && movie.name == "C2_223", "wrong Bink request");
            movie.running = false;
            advance("C2_223 backend playback finished");
            break;
        case 36: {
            if (!n("P", 226)) break;
            auto* focused = w.ui().focused();
            if (!focused || !w.ui().runtime().listening(w.ui().runtime().focused())) break;
            require(n("P", 273) == 1 && n("P", 293) == 1 && n("P", 240) == 1 &&
                    level("Ride_01") && level("Ride_01_S") &&
                    ui_movie_asset(w, focused) == UiAsset::Gryphon && !n("Ride_01_S", 2011) &&
                    !w.get_bool(f.player->controller(), "bInRailRideMode"),
                    "Ride intro started rail without Gryphon onClose");
            advance("Ride save and focused Gryphon instruction, no rail yet");
            break;
        }
        case 37:
            advance("released Gryphon Accept to send onClose from the movie");
            break;
        case 38:
            if (!n("Ride_01_S", 2011) || !w.get_bool(f.player->controller(), "bInRailRideMode")) break;
            require(n("Ride_01_S", 2101) == 1 &&
                    w.get_bool(at(f, "Ride_01_S", 1859), "bActived") && !n("Ride_01_S", 2012),
                    "Gryphon closure did not start live rail");
            advance("Gryphon onClose started playable Matinee, rail and controller mirror");
            break;
        case 39:
            if (!n("Ride_01_S", 442)) break;
            advance("Ride HUD Update received following initial open and delay");
            break;
        case 40:
            if (!n("Ride_01_S", 2012)) break;
            require(!w.get_bool(f.player->controller(), "bInRailRideMode") &&
                    !n("P", 247) && w.chapter_travel().map.empty(),
                    "playable rail completion bypassed Crash Matinee");
            advance("playable rail end disabled rail and started Crash Matinee");
            break;
        case 41:
            if (!n("P", 248)) break;
            require(n("P", 247) == 1 && !n("P", 236) && w.chapter_travel().map.empty(),
                    "Crash Matinee did not finish in Save followed by delay");
            crash_save_frame = f.frame;
            advance("Crash Matinee Completed reached Save and armed one-second delay");
            break;
        case 42:
            break;
        }
        return true;
    };
    if (completion) opt.frames.end = [&](const ScenarioFrame& f, double) {
        const auto& travel = f.world->chapter_travel();
        if (travel.map.empty()) return true;
        require(stage == 42 && f.frame - crash_save_frame >= 29 &&
                count(f, "P", 236) == 1 && travel.index == 18 &&
                travel.map == "Chapter2_W2_P" && travel.chapter == "C2_W_Crash",
                "unexpected Chapterpoint travel before Crash delay completed");
        std::cout << "witness route " << stage++ << ' ' << f.frame
                  << " native LoadChapter(18) requested Chapter2_W2_P / C2_W_Crash\n";
        return true;
    };
    Host host;
    ScenarioStats stats;
    const auto status = run_scenario(host, opt, &stats);
    require(!status && host.clean && host.no_reopens && stage == (completion ? 44 : 27) &&
            host.retention_images == (opt.release_packages ? (handoff || completion ? 2 : 1) : 0),
            "Tundra route failed at stage " + std::to_string(stage));
    if (!opt.save_dir.empty()) require(host.writes >= 5, "Tundra checkpoint writes not observed");
}

int32_t int_row(const Object* obj, const char* field, int row, const int32_t* new_value = nullptr) {
    auto p = prop(obj, field);
    require(p.property && p.property->pk == PropKind::Int && p.property->array_dim > row,
            std::string("missing integer row ") + field);
    auto* address = const_cast<uint8_t*>(p.data) + row * p.property->elem_size;
    int32_t value{};
    std::memcpy(&value, address, sizeof value);
    if (new_value) std::memcpy(address, new_value, sizeof value);
    return value;
}

int inventory_level(const ScenarioFrame& f, const char* weapon) {
    auto& w = *f.world;
    const auto* type = f.linker->find_class(weapon);
    auto* inventory = w.get_object(f.game->pawn, "InvManager");
    for (auto* item = w.get_object(inventory, "InventoryChain"); item; item = w.get_object(item, "Inventory"))
        if (item->is_a(type)) return integer(item, "WeaponLevel");
    return 0;
}

void contracts(ScenarioOptions opt) {
    opt.ticks = 18;
    bool complete = false;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        auto& w = *f.world;
        auto& stream = *streaming_instance();
        if (f.frame == 0) require(stream.request(prefix + "Ice1_01_S", true), "need pickup sidecar");
        if (f.frame != 10) return true;
        auto& k = *w.kismet();
        auto* pawn = f.game->pawn;
        auto* controller = f.player->controller();
        require(!triggers(f, "P", 298) && count(f, "P", 268) == 1, "ordinary boot admitted Chapter_15");
        std::cout << "witness contract ordinary " << triggers(f, "P", 298) << '\n';
        const int archetype = w.get_byte(f.game->game, "AliceArcheTypeID");
        require(archetype == 1, "ordinary SwitchLand selected the wrong archetype");
        std::cout << "witness contract archetype " << archetype << '\n';
        if (auto* hud = w.get_object(f.game->game, "GFxHUDMenu"))
            std::cout << "probe HUD " << hud->cls->path() << ' ' << hud->path() << '\n';
        const auto* function = w.vm().find_function(controller, names().make("OnUpgradeHealth"));
        require(function && function->script.size() > 57, "missing health upgrade bytecode");
        const auto& code = function->script;
        require(code[55] == 7, "unexpected health bytecode branch");
        std::cout << "witness contract health_branch " << (code[56] | code[57] << 8) << '\n';
        auto* upgrade = at(f, "P", 287);
        const auto chapter = w.get_byte(upgrade, "Chapter");
        for (const int32_t before : {0, 1}) {
            const int32_t hp = 22, max = 40;
            int_row(pawn, "Health", 0, &hp);
            int_row(pawn, "HealthMax", 0, &max);
            int_row(controller, "UpgradeHealth", chapter, &before);
            require(integer(pawn, "Health") == hp && integer(pawn, "HealthMax") == max,
                    "health fixture did not establish its input state");
            const auto updates = w.ui().runtime().event_count();
            require(k.activate_input(upgrade, 0), "health action failed");
            const auto gained = int_row(controller, "UpgradeHealth", chapter) != before;
            const auto notified = w.ui().runtime().event_count() != updates;
            std::cout << "witness contract health_" << before << ' ' << integer(pawn, "Health") << ' '
                      << integer(pawn, "HealthMax") << ' ' << gained << ' ' << notified << '\n';
        }
        auto* pad = at(f, "Tundra_01_S", 549);
        const Vec3 velocity = w.get_vec(pawn, "Velocity");
        require(k.activate_input(at(f, "Tundra_01_S", 2817), 0), "grow action failed");
        const auto after = w.get_vec(pawn, "Velocity");
        std::cout << "witness contract mushroom " << w.get_bool(pad, "bEnable") << ' '
                  << w.get_bool(pad, "bEnableRadiusCheck") << ' ' << w.get_bool(pad, "bCollideActors") << ' '
                  << (velocity.x != after.x || velocity.y != after.y || velocity.z != after.z) << '\n';
        // Bind the context by physical proximity with its bEnabled still off.
        // OnToggle then invokes the cooked interactive hint without pressing Use.
        auto* context = at(f, "Ice1_01_S", 10);
        contact(f, "Ice1_01_S", 10);
        actor_set_physics(w, pawn, 1);
        const auto trigger_before = triggers(f, "Ice1_01_S", 658);
        const auto horse_before = inventory_level(f, "AliceGame.HobbyHorse");
        require(k.activate_input(at(f, "Ice1_01_S", 654), 0), "context enable failed");
        std::cout << "witness contract context_enabled " << w.get_bool(context, "bEnabled") << ' '
                  << (w.get_object(pawn, "CurrentContextActor") == context) << ' '
                  << (triggers(f, "Ice1_01_S", 658) != trigger_before) << ' '
                  << (inventory_level(f, "AliceGame.HobbyHorse") != horse_before) << '\n';
        for (const int32_t before : {3, 1, 0}) {
            int_row(controller, "WeaponLevel", 1, &before);
            require(k.activate_input(at(f, "Ice1_01_S", 630), 0), "ability action failed");
            const auto level = inventory_level(f, "AliceGame.HobbyHorse");
            require(level == (before == 0 ? 1 : 0), "Hobby Horse zero-level guard or grant failed");
            std::cout << "witness contract horse_" << before << ' ' << level << '\n';
        }
        complete = true;
        return false;
    };
    {
        Host host;
        ScenarioStats stats;
        require(!run_scenario(host, opt, &stats) && host.clean && host.no_reopens && complete,
                "cooked action contracts failed");
    }

    for (const std::string state : {"11", "10", "01"}) {
        opt.ticks = 14;
        complete = false;
        int activation_frame = -1;
        opt.frames.begin = [&](const ScenarioFrame& f, float*) {
            auto& w = *f.world;
            auto& stream = *streaming_instance();
            auto* wait = at(f, "P", 288);
            if (f.frame == 0) {
                stream.set_view_location(w.get_vec(at(f, "P", 186), "Location"));
                for (const std::string suffix : {"Tundra_01", "Cin_221"})
                    require(stream.request(prefix + suffix, true), "visibility fixture initial levels");
            }
            if (f.frame == 1) {
                const std::string names[] = {prefix + "Tundra_01", prefix + "Cin_221"};
                for (unsigned i = 0; i < 2; ++i) {
                    if (state[i] == '1') continue;
                    require(stream.request(names[i], false), "could not hold cooked level resident");
                    auto* level = f.linker->find(names[i] + ".TheWorld.PersistentLevel");
                    require(level, "visibility fixture missing level");
                    w.set_streamed_level_visible(level, false);
                    require(stream.visibility_row(names[i]) == Streaming::VisibilityRow::NotAssociated,
                            "unassociated cooked level appeared ready");
                }
                actor_set_physics(w, f.game->pawn, 1);
                require(w.kismet()->activate_input(wait, 0), "P:288 not admitted");
                activation_frame = f.frame;
            }
            if (f.frame == activation_frame + 4 && activation_frame >= 0) {
                const bool finished = !w.get_bool(wait, "bActive");
                if (finished != (state == "11"))
                    for (const auto& line : w.kismet()->log())
                        if (line.find("visibility wait") != std::string::npos ||
                            line.find("WaitForLevelsVisible") != std::string::npos)
                            std::cerr << line << '\n';
                require(finished == (state == "11"), "visibility wait result disagrees with " + state);
                std::cout << "witness contract wait_" << state << ' ' << finished << '\n';
                complete = true;
                return false;
            }
            return true;
        };
        Host host;
        ScenarioStats stats;
        require(!run_scenario(host, opt, &stats) && host.clean && host.no_reopens && complete,
                "visibility fixture failed for " + state);
    }
}

} // namespace

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::string lane = argv[1], mode = argv[2];
    const char* packages = std::getenv("AMR_CH2_TUNDRA_PACKAGES");
    const char* coalesced = std::getenv("AMR_CH2_COALESCED");
    const char* retention = std::getenv("AMR_CH2_TUNDRA_NATIVE_RETENTION");
    if (!packages || !coalesced || (mode == "nrm1" && !retention)) return 77;
    require(mode == "retained" || mode == "nrm1", "unknown package mode");
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.levels = {prefix + "P"};
    opt.start = "playerstart";
    opt.kismet_trace = true;
    opt.retail_extent = true;
    opt.stock_streaming_kismet = true;
    opt.collision_cache_disabled = true;
    opt.release_packages = mode == "nrm1";
    if (opt.release_packages) opt.native_retention_file = retention;
    if (lane == "route" || lane == "handoff" || lane == "completion") {
        if (const char* save = std::getenv("AMR_CH2_TUNDRA_SAVE")) opt.save_dir = save;
        routes(opt, lane == "handoff", lane == "completion");
        return 0;
    }
    if (lane == "contracts") {
        contracts(opt);
        return 0;
    }
    const bool completion_graph = lane == "completion-graph" || lane == "crash-graph";
    const bool crash = lane == "crash-graph";
    require(lane == "graph" || completion_graph, "unknown fixture lane");
    std::vector<std::string> extra = {"Ice1_01", "Ice1_01_S", "Ice1_NPC_01", "Ice3_01_S",
        "Bottle1_01_S", "Bottle2_NPC_01", "Bottle2_01_S", "Ship_NPC", "Ship_S", "Cin_223", "Ride_01_S"};
    if (completion_graph) extra.insert(extra.end(), {"Bottle2_01", "Ship"});
    if (crash) {
        opt.levels = {"Chapter2_W2_P"};
        opt.native_retention_file.clear();
        extra.clear();
    }
    bool complete = false;
    opt.ticks = 36;
    opt.frames.begin = [&](const ScenarioFrame& f, float*) {
        if (f.frame == 0)
            for (const auto& suffix : extra)
                require(streaming_instance()->request(prefix + suffix, false), "graph stream request " + suffix);
        if (f.frame != 20) return true;
        graph(f, completion_graph);
        if (lane == "completion-graph") completion_combat(f);
        complete = true;
        return false;
    };
    Host host;
    ScenarioStats stats;
    require(!run_scenario(host, opt, &stats) && host.clean && host.no_reopens && complete, "graph scenario failed");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "ch2-tundra: " << e.what() << '\n';
    return 1;
}
