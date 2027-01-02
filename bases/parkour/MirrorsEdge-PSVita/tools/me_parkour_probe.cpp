// Host-only input replay. Positions and state numbers are observations, not inputs.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/actor_collision.h"
#include "core/kismet.h"
#include "core/me_parkour.h"
#include "core/me_runtime.h"
#include "core/me_world.h"
#include "core/movement.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/ue_math.h"

namespace {
using namespace amr;

std::string label(Object* obj) {
    return obj ? names().str(obj->name) : "-";
}

Object* brush_component(World& w, Object* volume) {
    Object* comp = nullptr;
    auto* p = w.prop_of(volume, "BrushComponent");
    if (p && p->pk == PropKind::Component) std::memcpy(&comp, volume->props + p->offset, sizeof comp);
    return comp;
}

std::string text(World& w, Object* o, const char* key) {
    auto* p = w.prop_of(o, key);
    if (!o->props || !p || p->pk != PropKind::Str) return {};
    ScriptArray s;
    std::memcpy(&s, o->props + p->offset, sizeof s);
    return str_get(s);
}

void fields(World& w, Object* o) {
    std::printf("fields %s", label(o).c_str());
    for (auto* p : o->cls->all_props) {
        if (label(p->outer).compare(0, 2, "Td") && label(p->outer).find("_Td") == std::string::npos) continue;
        const auto key = label(p);
        const auto* v = o->props + p->offset;
        std::printf(" %s=", key.c_str());
        switch (p->pk) {
        case PropKind::Float: std::printf("%g", w.get_float(o, key.c_str())); break;
        case PropKind::Bool: std::printf("%d", w.get_bool(o, key.c_str())); break;
        case PropKind::Byte: std::printf("%u", unsigned(*v)); break;
        case PropKind::Int: {
            int n;
            std::memcpy(&n, v, sizeof n);
            std::printf("%d", n);
            break;
        }
        case PropKind::Struct:
            if (label(prop_struct_type(p)) == "Vector") {
                auto a = w.get_vec(o, key.c_str());
                std::printf("%g,%g,%g", a.x, a.y, a.z);
            } else std::printf("%s", label(prop_struct_type(p)).c_str());
            break;
        case PropKind::Name: std::printf("%s", names().str(w.get_name(o, key.c_str())).c_str()); break;
        case PropKind::Object: std::printf("%s", label(w.get_object(o, key.c_str())).c_str()); break;
        case PropKind::Array: {
            ScriptArray a;
            std::memcpy(&a, v, sizeof a);
            auto* inner = prop_inner(p);
            std::printf("%d", a.num);
            if (key == "SplineLocations" && inner->pk == PropKind::Struct &&
                prop_element_stride(inner) == sizeof(Vec3)) {
                for (int i = 0; i < a.num; ++i) {
                    const auto pt = static_cast<const Vec3*>(a.data)[i];
                    std::printf(" [%.2f,%.2f,%.2f]", pt.x, pt.y, pt.z);
                }
            }
            if (key != "BelongToTracks" && key != "BelongToChallenge") break;
            for (int i = 0; i < a.num; ++i) {
                const auto* row = static_cast<uint8_t*>(a.data) + i * prop_element_stride(inner);
                if (inner->pk == PropKind::Byte) std::printf(":%u", unsigned(*row));
                if (inner->pk != PropKind::Struct) continue;
                std::printf(" [");
                for (auto* member : prop_struct_type(inner)->all_props) {
                    const auto* data = row + member->offset;
                    if (member->pk == PropKind::Byte) std::printf("%s:%u ", label(member).c_str(), unsigned(*data));
                    if (member->pk == PropKind::Int) {
                        int n;
                        std::memcpy(&n, data, sizeof n);
                        std::printf("%s:%d ", label(member).c_str(), n);
                    }
                    if (member->pk == PropKind::Array) {
                        ScriptArray values;
                        std::memcpy(&values, data, sizeof values);
                        const auto* element = prop_inner(member);
                        std::printf("%s:%d", label(member).c_str(), values.num);
                        if (element && element->pk == PropKind::Struct) {
                            for (int j = 0; j < values.num; ++j) {
                                const auto* criteria = static_cast<const uint8_t*>(values.data) +
                                                       j * prop_element_stride(element);
                                for (auto* field : prop_struct_type(element)->all_props)
                                    if (field->pk == PropKind::Byte)
                                        std::printf(":%s=%u", label(field).c_str(), unsigned(criteria[field->offset]));
                            }
                        }
                        std::printf(" ");
                    }
                }
                std::printf("]");
            }
            break;
        }
        default: break;
        }
    }
    std::puts("");
}

void survey(MeWorld& session, Object* start) {
    auto& w = session.world;
    const auto pos = w.get_vec(start, "Location");
    const int yaw = w.get_rot(start, "Rotation").yaw;
    const auto& math = UeMath::get();
    if (label(start) == "TdTutorialStart_7" || label(start) == "TdTutorialStart_11" ||
        label(start) == "TdTutorialStart_22") {
        for (int d = 0; d < 2400; d += 100) {
            Vec3 at{pos.x + d * math.cos_u(yaw), pos.y + d * math.sin_u(yaw), pos.z + 100};
            std::printf("lane %s %d %.0f %.0f", label(start).c_str(), d, at.x, at.y);
            for (int sign : {-1, 1}) {
                auto h = session.collision.trace(at, {at.x, at.y + sign * 520, at.z});
                Vec3 above{at.x, h.location.y + sign * 4, pos.z + 920};
                auto cap = session.collision.trace(above, {above.x, above.y, pos.z - 120});
                std::printf(" %s:%.0f/%.0f", label(h.actor).c_str(), h.location.y, cap.location.z);
            }
            std::puts("");
        }
    }
    Object* last = nullptr;
    for (int i = 0; i <= 1600; i += 8) {
        Vec3 a{pos.x + i * math.cos_u(yaw), pos.y + i * math.sin_u(yaw), pos.z + 256};
        Vec3 b{a.x, a.y, pos.z - 240};
        const auto hit = session.collision.trace(a, b);
        if (hit.actor == last && i != 0) continue;
        last = hit.actor;
        const auto under = session.collision.trace({a.x, a.y, pos.z - 72}, a);
        std::printf("survey %s d=%d xy=%.0f,%.0f top=%.1f under=%.1f %s %s\n",
                    label(start).c_str(), i, a.x, a.y, hit.hit ? hit.location.z : 0.f,
                    under.hit ? under.location.z : 0.f, label(hit.actor).c_str(), label(hit.component).c_str());
    }
}

ScriptArray pawn_moves(World& w, Object* pawn) {
    auto* p = w.prop_of(pawn, "Moves");
    auto* inner = p && p->pk == PropKind::Array ? prop_inner(p) : nullptr;
    if (!inner || inner->pk != PropKind::Object || prop_element_stride(inner) != sizeof(Object*))
        throw std::runtime_error("invalid Moves");
    ScriptArray moves;
    std::memcpy(&moves, pawn->props + p->offset, sizeof moves);
    if (!moves.data || moves.num != 94) throw std::runtime_error("missing move slots");
    return moves;
}

void audit(MeWorld& session, Object* pawn) {
    auto& w = session.world;
    auto* k = w.kismet();
    auto* game = w.get_object(w.world_info(), "Game");
    const auto* state = w.script_state(game);
    std::printf("game %s state=%s\n", label(game->cls).c_str(), label(state ? state->state : nullptr).c_str());
    fields(w, game);
    for (auto* seq : k->sequences()) {
        std::printf("sequence %s %s\n", seq->path().c_str(), text(w, seq, "ObjName").c_str());
        for (auto* node : k->sequence_objects(seq)) {
            if (!node || !node->props) continue;
            std::printf("  %s %s %s %s %s\n", label(node).c_str(), label(node->cls).c_str(),
                        label(w.get_object(node, "Originator")).c_str(),
                        names().str(w.get_name(node, "EventName")).c_str(),
                        text(w, node, "ObjComment").c_str());
            if (label(node->cls).find("Td") != std::string::npos) fields(w, node);
            // Print authored edges, not an assumed ordering of the EMC enum.
            // The spelling MovementChallege is the action's v536 property.
            const bool completed = label(node->cls) == "SeqEvt_TdMovementChallengeCompleted";
            for (auto* next : k->linked_ops(node, nullptr, false)) {
                const bool starts = label(next->cls) == "SeqAct_TdStartMovementChallenge";
                if (!completed && !starts) continue;
                std::printf("link %s(%d) -> %s(%d)\n", label(node).c_str(),
                            completed ? w.get_byte(node, "MovementChallenge") : -1,
                            label(next).c_str(), starts ? w.get_byte(next, "MovementChallege") : -1);
            }
        }
    }
    for (auto* a : w.actors()) {
        if (!a || !a->props) continue;
        const auto name = label(a->cls);
        if (name.find("Volume") == std::string::npos && name.find("Trigger") == std::string::npos &&
            name.find("Checkpoint") == std::string::npos && name.find("Start") == std::string::npos) continue;
        const auto v = w.get_vec(a, "Location");
        std::printf("actor %s %s %.1f %.1f %.1f %d %s\n", label(a).c_str(), name.c_str(),
                    v.x, v.y, v.z, w.get_rot(a, "Rotation").yaw, names().str(w.get_name(a, "Tag")).c_str());
        if (name.compare(0, 2, "Td") == 0) fields(w, a);
        if (name == "TdTutorialStart") survey(session, a);
        if (name == "TdBalanceWalkVolume" || name == "TdZiplineVolume") {
            const auto from = w.get_vec(a, "Start"), to = w.get_vec(a, "End");
            const auto mid = w.get_vec(a, "Middle");
            auto* comp = brush_component(w, a);
            if (!comp) throw std::runtime_error("missing spline brush");
            for (int j = -3; j <= 103; ++j) {
                const float t = j * .01f, u = 1 - t;
                const Vec3 p{u*u*from.x + 2*u*t*mid.x + t*t*to.x, u*u*from.y + 2*u*t*mid.y + t*t*to.y,
                             u*u*from.z + 2*u*t*mid.z + t*t*to.z};
                const auto floor = session.collision.trace({p.x,p.y,p.z+(name == "TdBalanceWalkVolume" ? 100 : -20)},
                                                           {p.x,p.y,p.z-2600});
                const auto vol = session.volumes.trace({p.x,p.y,p.z+500}, {p.x,p.y,p.z-500}, {}, comp);
                std::printf("line %s %d %.0f,%.0f,%.0f floor=%s:%.1f brush=%s:%.1f\n", name.c_str(), j,
                            p.x,p.y,p.z,label(floor.actor).c_str(),floor.location.z,label(vol.actor).c_str(),vol.location.z);
            }
        }
    }
    fields(w, pawn);
    auto* pc = w.get_object(pawn, "Controller");
    auto* effects = w.get_object(w.get_object(pc, "myHUD"), "EffectManager");
    if (auto* effect = w.get_object(effects, "ReactionTimeEffect")) fields(w, effect);
    const auto moves = pawn_moves(w, pawn);
    for (int i = 0; i < moves.num; ++i) {
        auto* move = static_cast<Object**>(moves.data)[i];
        if (move) std::printf("slot %d %s\n", i, label(move->cls).c_str());
        if (move) fields(w, move);
    }
    auto* manager = w.get_object(pawn, "MoveManager");
    if (!manager) throw std::runtime_error("no move manager");
    std::printf("manager %s\n", label(manager->cls).c_str());
    for (auto* obj : w.linker().objects()) {
        if (!obj || !obj->outer) continue;
        if (obj->kind == ObjKind::Enum) {
            const auto& values = static_cast<Enum*>(obj)->values;
            if (!values.empty() && names().str(values.front()).compare(0, 5, "MOVE_") == 0)
                for (size_t i = 0; i < values.size(); ++i)
                    std::printf("state %zu %s\n", i, names().str(values[i]).c_str());
            if (!values.empty() && names().str(values.front()).compare(0, 4, "EMC_") == 0)
                for (size_t i = 0; i < values.size(); ++i)
                    std::printf("challenge %zu %s\n", i, names().str(values[i]).c_str());
        }
        if (obj->kind != ObjKind::Function) continue;
        const auto cls = label(obj->outer);
        if (cls.compare(0, 6, "TdMove") && cls.compare(0, 10, "TdTutorial") &&
            cls.compare(0, 21, "TdPlaceableCheckpoint") && cls != "TdCheckpointVolume" &&
            cls != "TdPhysicsMove" && cls != "TdPlayerController" && cls != "TdPlayerPawn" && cls != "TdPlayerInput" &&
            label(obj) != "CanHeaveOverLedgeFullyExtented" && label(obj) != "FindFloorOverLedge" &&
            cls != "TdSPTutorialGame" && cls != "TdPawn" && cls != "TdPlayerMoveManager" &&
            label(obj->outer->outer) != "TdSPTutorialGame") continue;
        const auto* fn = static_cast<Function*>(obj);
        std::printf("script %s", fn->path().c_str());
        ScriptVisitor visit;
        visit.on_token = [&](int32_t at, uint8_t token) {
            if (token == EX_ByteConst || token == EX_IntConstByte)
                std::printf(" %d:%u", at, unsigned(fn->script.at(at + 1)));
            if (token == EX_FloatConst && at + 5 <= int(fn->script.size())) {
                float value;
                std::memcpy(&value, &fn->script[at + 1], sizeof value);
                std::printf(" %d:%gf", at, value);
            }
        };
        visit.on_virtual_call = [&](int32_t at, Name n) { std::printf(" %d:%s", at, names().str(n).c_str()); };
        visit.on_name_ref = [&](int32_t at, Name n) {
            if (cls == "TdMove_GrabPullUp" || cls == "TdMove_SkillRoll")
                std::printf(" %d:'%s'", at, names().str(n).c_str());
        };
        visit.on_object_ref = [&](int32_t at, uint32_t id) {
            const auto name = label(w.linker().object(id));
            if (name == "RollTriggerTime" || name == "RollTriggerPressed" || name == "ReactionTimeEnergy" ||
                label(obj) == "IsTouchingCheckpoint" || label(obj) == "CanCompleteCheckpoint" ||
                label(obj) == "OnTouchedVolume")
                std::printf(" %d:%s", at, name.c_str());
        };
        visit.on_function_ref = [&](int32_t at, uint32_t id) {
            std::printf(" %d:%s", at, label(w.linker().object(id)).c_str());
        };
        if (!fn->script.empty() && !walk_script(*fn, visit, nullptr))
            throw std::runtime_error("invalid script " + fn->path());
        std::puts("");
    }
}

struct Case {
    const char* name;
    uint32_t button;
    int run, hold, expected;
    const char* start = nullptr;
    uint8_t challenge = 0;
    uint8_t next_challenge = 0;
};

constexpr Case cases[] = {
    {"jump", MeL1, 0, 5, 11}, {"runjump", MeL1, 35, 5, 11}, {"slide", MeL2, 45, 45, 16},
    {"crouch", MeL2, 0, 30, 15}, {"reaction", MeR2, 0, 1, 1},
    {"turn", MeR1, 0, 1, 24, "TdTutorialStart_10", 15},
    {"vent", MeL2, 84, 50, 16, "TdTutorialStart_3", 2, 3},
    {"vault", MeL1, 84, 15, 9, "TdTutorialStart_8", 4, 9},
    {"fence", MeL1, 101, 25, 9, "TdTutorialStart_0", 6, 8},
    {"wall", MeL1, 103, 32, 40, "TdTutorialStart_11", 17},
    {"gap", MeL1, 130, 22, 40, "TdTutorialStart_7", 8, 4},
    {"grab", MeL1, 32, 3, 3, "TdTutorialStart_22", 11},
    {"vertical", MeL1, 35, 10, 6, "TdTutorialStart_22", 11},
    {"climb", MeL1, 32, 3, 10, "TdTutorialStart_22", 11},
    {"roll", MeL2, 85, 3, 91, "TdTutorialStart_22", 11},
    {"spring", MeL1, 60, 20, 7, "TdTutorialStart_16", 21},
    {"beam", 0, 395, 0, 29, "TdTutorialStart_9", 10, 11},
    {"zip", MeL1, 12, 14, 28, "TdTutorialStart_12", 18, 19},
    {"challenge", MeL1, 44, 10, 11, "TdTutorialStart_1", 1}
};

bool begin_case(MeWorld& session, Object* pawn, const Case& test) {
    auto& w = session.world;
    if (test.button == MeR2)
        return w.event(w.get_object(pawn, "Controller"), "ForceFullReactionTimeEnergy");
    if (test.start) {
        auto* start = w.linker().find(std::string("Tutorial_p.TheWorld.PersistentLevel.") + test.start);
        if (!start || !w.is_live(start)) throw std::runtime_error("missing tutorial start");
        auto rot = w.get_rot(start, "Rotation");
        auto location = w.get_vec(start, "Location");
        // Keep the cylinder between the duct support and the next roof fitting.
        if (test.challenge == 2) location.y -= 14;
        if (test.expected == 7) {
            auto* cp = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_30");
            if (!cp || !w.is_live(cp)) throw std::runtime_error("missing springboard checkpoint");
            location.y = w.get_vec(cp, "Location").y;
            rot.yaw = 0;
        }
        if (test.expected == 29 || test.expected == 28) {
            const bool beam = test.expected == 29;
            auto* volume = w.linker().find(beam ?
                "Tutorial_p.TheWorld.PersistentLevel.TdBalanceWalkVolume_0" :
                "Tutorial_p.TheWorld.PersistentLevel.TdZiplineVolume_0");
            if (!volume) throw std::runtime_error("missing spline");
            const auto a = w.get_vec(volume, "Start"), b = w.get_vec(volume, "End");
            if (beam) {
                // Start_9 already overlaps checkpoint 10. Enter it from
                // outside after the track has been activated.
                auto* gate = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_10");
                if (!gate || !w.is_live(gate)) throw std::runtime_error("missing beam approach");
                const auto shape = actor_shape(w, gate);
                location.x = shape.location.x + shape.half_extent.x + 2 * actor_shape(w, pawn).half_extent.x;
                location.y = shape.location.y;
                // Aim slightly into the beam while Balance turns onto its tangent.
                const float dir = detmath::atan2(b.y + .03f * (a.y - b.y) - location.y,
                                                 b.x + .03f * (a.x - b.x) - location.x);
                rot.yaw = ue_round(dir * (32768.f / 3.14159265f));
            } else {
                rot.yaw = ue_round(detmath::atan2(b.y - a.y, b.x - a.x) * (32768.f / 3.14159265f));
                location = a;
                location.x += 125.f * UeMath::get().cos_u(rot.yaw);
                location.y += 125.f * UeMath::get().sin_u(rot.yaw);
                const auto support = session.collision.trace({location.x, location.y, location.z - 20.f},
                    {location.x, location.y, location.z - 700});
                if (!support.hit) throw std::runtime_error("missing approach floor");
                location.z = support.location.z + actor_shape(w, pawn).half_extent.z + 4;
            }
        }
        if (test.challenge == 6 || test.challenge == 8) {
            auto* cp = w.linker().find(test.challenge == 6 ?
                "Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_77" :
                "Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_98");
            if (!cp || !w.is_live(cp)) throw std::runtime_error("missing approach checkpoint");
            location.y = w.get_vec(cp, "Location").y;
            if (test.challenge == 8) rot.yaw -= 1110;
        }
        if (test.challenge == 11) {
            auto* cp = w.linker().find("Tutorial_p.TheWorld.PersistentLevel.TdTutorialCheckpoint_20");
            if (!cp || !w.is_live(cp)) throw std::runtime_error("missing wall checkpoint");
            location.x = w.get_vec(cp, "Location").x;
            location.y -= 350;
            rot.yaw = 16384;
            if (test.expected == 91) {
                location = w.get_vec(cp, "Location");
                location.z += 12;
                rot.yaw = -16384;
            }
        }
        w.set_vec(pawn, "Location", location);
        w.set_rot(pawn, "Rotation", rot);
        w.set_rot(pawn, "DesiredRotation", rot);
        w.set_rot(w.get_object(pawn, "Controller"), "Rotation", rot);
        if (!place_pawn_on_floor(w, pawn)) throw std::runtime_error("no walkable start");
        for (int i = 0; i < 3; ++i)
            if (!session.tick_pad({1.f / 60})) return false;
    }
    if (test.challenge) {
        auto* game = w.get_object(w.world_info(), "Game");
        const bool ok = w.event_parms(game, "StartMovementChallenge", [&](Function* fn, uint8_t* args) {
            auto* index = fn->find_prop(names().make("Index"));
            if (!index || index->pk != PropKind::Int) throw std::runtime_error("challenge ABI");
            const int32_t value = test.challenge;
            std::memcpy(args + index->offset, &value, sizeof value);
        }, {});
        const auto* state = w.script_state(game);
        std::printf("challenge started=%d state=%s active=%d\n", ok,
                    label(state ? state->state : nullptr).c_str(), w.get_byte(game, "ActiveMovementChallenge"));
        return ok && state && label(state->state) == "WalkThrough" &&
               w.get_byte(game, "ActiveMovementChallenge") == test.challenge;
    }
    return true;
}

bool check_challenge(World& w, const Case& test, size_t baseline) {
    const auto& lines = w.kismet()->trace_lines();
    auto find = [&](const std::string& token, size_t from) {
        for (size_t i = from; i < lines.size(); ++i)
            if (lines[i].second.find(token) != std::string::npos) return i;
        return lines.size();
    };
    // Node suffixes are not challenge IDs. Never count a wildcard start or
    // a checkpoint belonging to a different track as progress.
    auto event = [&](const std::string& cls, int index, size_t from) {
        size_t first = lines.size();
        for (auto* e : w.kismet()->events()) {
            if (!e || !e->props || label(e->cls) != cls) continue;
            if (cls == "SeqEvt_TdTutorialCheckpointCompleted") {
                if (label(w.get_object(e, "Originator")) != "TdTutorialCheckpoint_" + std::to_string(index)) continue;
            } else if (w.get_byte(e, "MovementChallenge") != index) continue;
            first = std::min(first, find(" event TdGame." + cls + " " + label(e) + " ", from));
        }
        return first;
    };
    const auto started = event("SeqEvt_TdMovementChallengeStarted", test.challenge, baseline);
    if (started == lines.size()) return false;
    auto cursor = started + 1;
    if (test.next_challenge) {
        const auto done = event("SeqEvt_TdMovementChallengeCompleted", test.challenge, cursor);
        const auto next = event("SeqEvt_TdMovementChallengeStarted", test.next_challenge, done + 1);
        const auto active = w.get_byte(w.get_object(w.world_info(), "Game"), "ActiveMovementChallenge");
        std::printf("challenge %d completed=%d next=%d\n", test.challenge, done < lines.size(), active);
        if (next == lines.size() || active != test.next_challenge) return false;
        cursor = next + 1;
    }
    auto checkpoint = [&](int origin, int message) {
        const auto cp = event("SeqEvt_TdTutorialCheckpointCompleted", origin, cursor);
        const auto action = find(" activate TdGame.SeqAct_TdTutorialMessage SeqAct_TdTutorialMessage_" +
                                 std::to_string(message) + " ", cp + 1);
        std::printf("checkpoint=%d message=%d fired=%d\n", origin, message, action < lines.size());
        cursor = action + 1;
        return action < lines.size();
    };
    if (test.challenge == 1) return checkpoint(106, 68);
    if (test.challenge == 11 && test.expected != 91) return checkpoint(24, 3);
    if (test.challenge == 18) return checkpoint(64, 16) && checkpoint(43, 56);
    if (test.challenge == 21) return checkpoint(85, 20) && checkpoint(78, 23);
    if (!test.next_challenge) std::printf("challenge %d started\n", test.challenge);
    return true;
}

bool replay(MeWorld& session, Object* pawn, const Case& test) {
    auto& w = session.world;
    const size_t baseline = w.kismet()->trace_lines().size();
    if (!begin_case(session, pawn, test)) return false;
    const auto start = w.get_vec(pawn, "Location");
    const auto shape = actor_shape(w, pawn);
    if (!shape.valid()) throw std::runtime_error("missing player collision");
    const auto yaw = w.get_rot(pawn, "Rotation").yaw;
    auto prev = w.get_byte(pawn, "MovementState");
    const auto initial = prev;
    float peak = 0;
    float drop = 0;
    bool observed = false;
    bool over = false;
    bool cleared = false;
    bool into_grab = false, pulled_up = false, planted = false;
    bool jumped_off = false;
    float roll_distance = 0;
    float min_game_speed = 1;
    int hang_frames = 0, wall_frames = 0;
    float along_wall = 0;
    float up_wall = 0;
    int spline_frames = 0;
    int beam_entries = 0;
    bool crossed_beam = false;
    float spline_distance = 0;
    bool mounted = false, dismounted = false;
    bool soft = false, launched = false;
    auto** slots = static_cast<Object**>(pawn_moves(w, pawn).data);
    Vec3 previous = start;
    auto* game = w.get_object(w.world_info(), "Game");
    auto* last_checkpoint = w.get_object(game, "LastCheckPoint");
    Object* obstacle = nullptr;
    const float forward_x = UeMath::get().cos_u(yaw), forward_y = UeMath::get().sin_u(yaw);
    Vec3 edge{};
    bool passed_under = false;
    float obstruction_end = 0;
    float compression = 0;
    const bool long_recovery = test.expected == 3 || test.expected == 6 || test.expected == 40 || test.expected == 7 ||
                               test.expected == 10 || test.expected == 91;
    const int end = test.expected == 28 ? 460 : test.run + test.hold + (long_recovery ? 180 : 110);
    for (int i = 0; i < end; ++i) {
        PadSample sample;
        sample.dt = 1.f / 60;
        if (test.run && i < test.run + test.hold) sample.ly = 0;
        if (i >= test.run && i < test.run + test.hold) sample.buttons = test.button;
        // A small fixed countersteer on the beam, independent of the simulated pose.
        if (test.expected == 29 && i >= 150 && i < 375) sample.lx = 134;
        if (test.expected == 91 && i >= 27) sample.ly = 128;
        if (test.challenge == 8 && i >= 165 && i < 172) sample.buttons = MeL1;
        if (test.expected == 28 && i >= 195 && i < 201) sample.buttons = MeL2;
        if (test.expected == 7 && i >= 182 && i < 199) sample.ly = 255;
        if (test.expected == 10 || test.expected == 6) {
            if (i >= test.run + 70 && i < test.run + 105) sample.ly = 0;
            if (i >= test.run + 80 && i < test.run + 86) sample.buttons = MeL1;
        }
        if (test.expected == 3 && i >= test.run + 80 && i < test.run + 86) sample.buttons = MeL2;
        if (test.expected == 3 || test.challenge == 17) {
            const int back = i - test.run - (test.expected == 3 ? 118 : 75);
            if (back >= 0 && back < 16) sample.ly = 255;
        }
        if (!session.tick_pad(sample)) return false;
        const auto pos = w.get_vec(pawn, "Location");
        const auto vel = w.get_vec(pawn, "Velocity");
        const auto move = w.get_byte(pawn, "MovementState");
        if (test.challenge && last_checkpoint != w.get_object(game, "LastCheckPoint")) {
            last_checkpoint = w.get_object(game, "LastCheckPoint");
            std::printf("progress %d checkpoint=%s state=%d\n", i, label(last_checkpoint).c_str(), move);
        }
        if (move == 7 && !launched && w.get_byte(pawn, "Physics") == PHYS_Falling &&
            vel.z > w.get_float(slots[7], "SpringBoardJumpZ") * .95f) {
            const auto first = w.get_vec(slots[7], "IntermediateFootPlantLedgeLocation");
            const auto last = w.get_vec(slots[7], "SpringBoardFootPlantLedgeLocation");
            std::printf("spring plants=%.2f,%.2f launch=%.2f\n", first.z, last.z, vel.z);
            launched = first.z < last.z && last.x > first.x && pos.x >= last.x - 1;
        }
        if (dismounted && !soft && move == 20) {
            const auto floor = session.collision.trace(pos, {pos.x, pos.y, pos.z - shape.half_extent.z - 10});
            auto* mesh = w.get_object(floor.component, "StaticMesh");
            auto* body = mesh ? w.linker().find_export_child(mesh, names().make("RB_BodySetup")) : nullptr;
            auto* material = w.get_object(body, "PhysMaterial");
            auto* node = w.get_object(slots[20], "CurrentCustomAnimNode");
            soft = floor.hit && floor.actor && w.get_bool(w.get_object(material, "PhysicalMaterialProperty"),
                                                           "bEnableSoftLanding") &&
                   w.get_name(node, "AnimSeqName") == names().make("fallinglandsoftlanding");
            if (move != prev)
                std::printf("landing %s z=%.2f material=%s soft=%d clip=%s\n", label(floor.actor).c_str(),
                            floor.location.z, label(material).c_str(), soft,
                            names().str(w.get_name(node, "AnimSeqName")).c_str());
        }
        if (move == 91) roll_distance += (pos.x - previous.x) * forward_x + (pos.y - previous.y) * forward_y;
        if (move == 12 && (prev == 4 || prev == 5)) jumped_off = true;
        if (test.button == MeR2 && (i < 2 || i % 25 == 0)) {
            auto* pc = w.get_object(pawn, "Controller");
            min_game_speed = std::min(min_game_speed, w.get_float(w.get_object(w.world_info(), "Game"), "GameSpeed"));
            std::printf("reaction %d energy=%.2f active=%d speed=%.2f\n", i,
                        w.get_float(pc, "ReactionTimeEnergy"), w.get_bool(pc, "bReactionTime"),
                        w.get_float(w.get_object(w.world_info(), "Game"), "GameSpeed"));
        }
        if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
            !std::isfinite(vel.x) || !std::isfinite(vel.y) || !std::isfinite(vel.z))
            throw std::runtime_error("non-finite player pose");
        if (move == 27 && prev == 11) mounted = true;
        if (move == 2 && prev == 28) dismounted = true;
        if (move == 28 || move == 29) {
            auto* path = w.get_object(pawn, "ActiveMovementVolume");
            if (label(path ? path->cls : nullptr) != (move == 28 ? "TdZiplineVolume" : "TdBalanceWalkVolume"))
                return false;
            const auto a = w.get_vec(path, "Start"), b = w.get_vec(path, "End");
            const float dx = b.x - a.x, dy = b.y - a.y;
            const float length = detmath::sqrt(dx*dx + dy*dy);
            const float lateral = std::fabs((pos.x-a.x)*dy - (pos.y-a.y)*dx) / length;
            if (!(lateral < shape.half_extent.x * 2)) return false;
            bool supported = true;
            if (move == 28) {
                const auto hit = session.volumes.trace({pos.x,pos.y,pos.z+300},pos,{},brush_component(w,path));
                if (hit.actor != path) return false;
            } else {
                if (prev != 29) ++beam_entries;
                const float remaining = ((pos.x-a.x)*dx + (pos.y-a.y)*dy) / length;
                const auto floor = session.collision.trace(pos, {pos.x,pos.y,pos.z-shape.half_extent.z-40},
                                                            {shape.half_extent.x,shape.half_extent.y,0});
                supported = floor.hit && pawn_movement_info(pawn).on_floor;
                if (supported && remaining < shape.half_extent.x) crossed_beam = true;
            }
            if (supported) {
                if (prev == move) spline_distance += ((pos.x-previous.x)*dx + (pos.y-previous.y)*dy) *
                                                     (move == 28 ? 1.f : -1.f) / length;
                ++spline_frames;
            }
        }
        if (move == 14) into_grab = true;
        if (move == 10 && prev == 3) pulled_up = true;
        if (move == 6 && w.get_byte(pawn, "Physics") == 13 && w.get_bool(slots[6], "bHasReachedWall")) {
            const auto n = w.get_vec(pawn, "MoveNormal");
            const auto face = session.collision.trace(pos, {pos.x - 80*n.x, pos.y - 80*n.y, pos.z});
            if (face.hit && std::fabs(face.normal.z) < .2f) {
                planted |= w.get_bool(slots[6], "bFoundPossibleHandPlant");
                if (!wall_frames) std::printf("vertical %s z=%.2f plant=%d\n", label(face.actor).c_str(), pos.z, planted);
                if (prev == 6) up_wall += pos.z - previous.z;
                ++wall_frames;
            }
        }
        if (move == 3) {
            const auto ledge = w.get_vec(pawn, "MoveLedgeLocation");
            const auto n = w.get_vec(pawn, "MoveNormal");
            const auto face = session.collision.trace(pos, {pos.x - 80*n.x, pos.y - 80*n.y, pos.z});
            const auto cap = session.collision.trace({ledge.x - n.x*4, ledge.y - n.y*4, ledge.z + 8},
                                                     {ledge.x - n.x*4, ledge.y - n.y*4, ledge.z - 8});
            if (face.hit && cap.hit && std::fabs(cap.location.z - ledge.z) <= 1 &&
                ledge.z > pos.z && std::fabs(vel.z) < 1) {
                if (!hang_frames) std::printf("grab %s cap=%s z=%.2f\n", label(face.actor).c_str(),
                                              label(cap.actor).c_str(), cap.location.z);
                ++hang_frames;
            }
        }
        if (move == 4 || move == 5) {
            const auto n = w.get_vec(pawn, "MoveNormal");
            const auto side = session.collision.trace(pos, {pos.x - 80*n.x, pos.y - 80*n.y, pos.z});
            if (side.hit && std::fabs(side.normal.z) < .2f && w.get_byte(pawn, "Physics") == 12) {
                if (!wall_frames) std::printf("wall %s normal=%.2f,%.2f\n", label(side.actor).c_str(), n.x, n.y);
                ++wall_frames;
                along_wall += std::fabs((pos.x - previous.x) * n.y - (pos.y - previous.y) * n.x);
            }
        }
        previous = pos;
        if (move == 15 || move == 16) {
            const auto low = actor_shape(w, pawn);
            compression = std::max(compression, shape.half_extent.z - low.half_extent.z);
        }
        if (move == 16 && test.challenge == 2) {
            const auto low = actor_shape(w, pawn);
            const Vec3 head{pos.x, pos.y, pos.z + low.half_extent.z};
            const Vec3 stand{pos.x, pos.y, pos.z - low.half_extent.z + 2 * shape.half_extent.z};
            const auto ceiling = session.collision.trace(pos, {pos.x, pos.y, stand.z + 100});
            if (ceiling.hit && ceiling.location.z > head.z && ceiling.location.z < stand.z) {
                if (!passed_under)
                    std::printf("under %s head=%.2f ceiling=%.2f standing=%.2f\n",
                                label(ceiling.actor).c_str(), head.z, ceiling.location.z, stand.z);
                passed_under = true;
                obstruction_end = pos.x + shape.half_extent.x;
            }
        }
        if (move == 9 && !obstacle) {
            edge = w.get_vec(pawn, "MoveLedgeLocation");
            obstacle = w.get_object(pawn, "MovementActor");
            if (!obstacle || (edge.x - pos.x) * forward_x + (edge.y - pos.y) * forward_y <= 0)
                return false;
            std::printf("vault %s edge=%.2f,%.2f,%.2f\n", label(obstacle).c_str(), edge.x, edge.y, edge.z);
        }
        if (obstacle) {
            const float bottom = std::min(pos.z, start.z) - shape.half_extent.z - w.get_float(pawn, "MaxStepHeight");
            const auto below = session.collision.trace(pos, {pos.x, pos.y, bottom});
            const float along = (pos.x - edge.x) * forward_x + (pos.y - edge.y) * forward_y;
            if (move == 9 && along >= 0 && below.hit && below.actor == obstacle && pos.z > below.location.z)
                over = true;
            if (!cleared && over && move == 1 && along > shape.half_extent.x && below.hit &&
                below.actor != obstacle && below.location.z < edge.z && pawn_movement_info(pawn).on_floor) {
                std::printf("land %s z=%.2f beyond=%.2f\n", label(below.actor).c_str(), below.location.z, along);
                cleared = true;
            }
        }
        peak = std::max(peak, pos.z - start.z);
        const bool failed = !w.event_errors().empty() || !w.vm().missing_natives().empty();
        if (i % 10 == 0 || i == test.run || move != prev || failed)
            std::printf("frame %d state=%u phys=%u xyz=%.2f,%.2f,%.2f v=%.1f,%.1f,%.1f yaw=%d k=%d\n",
                        i, unsigned(move), unsigned(w.get_byte(pawn, "Physics")), pos.x, pos.y, pos.z,
                        vel.x, vel.y, vel.z, w.get_rot(pawn, "Rotation").yaw, w.kismet()->activations());
        drop = std::max(drop, start.z - pos.z);
        observed |= move == test.expected || (test.expected == 40 && (move == 4 || move == 5));
        prev = move;
        if (failed) return false;
    }
    const auto pos = w.get_vec(pawn, "Location");
    const int turn = std::abs(((w.get_rot(pawn, "Rotation").yaw - yaw + 32768) & 65535) - 32768);
    std::printf("contact hang=%d wall=%d distance=%.2f over=%d cleared=%d\n",
                hang_frames, wall_frames, along_wall, over, cleared);
    if (test.expected == 28 || test.expected == 29)
        std::printf("spline frames=%d distance=%.2f mounted=%d dismounted=%d\n",
                    spline_frames, spline_distance, mounted, dismounted);
    std::printf("result %s delta=%.2f,%.2f,%.2f peak=%.2f dip=%.2f yaw=%.2f observed=%d\n", test.name,
                pos.x - start.x, pos.y - start.y, pos.z - start.z, peak, drop, turn * 360.f / 65536, observed);
    std::printf("finish initial=%d final=%d phys=%d floor=%d\n", initial, prev, w.get_byte(pawn, "Physics"),
                pawn_movement_info(pawn).on_floor);
    if (!observed || initial != 1 || prev != 1 || w.get_byte(pawn, "Physics") != PHYS_Walking ||
        !pawn_movement_info(pawn).on_floor) return false;
    if (test.challenge && !check_challenge(w, test, baseline)) return false;
    if (test.challenge == 2 && (!passed_under || pos.x <= obstruction_end)) return false;
    if (test.expected == 3) return into_grab && hang_frames >= 15 && peak > 100;
    if (test.expected == 6) {
        std::printf("vertical contact=%d rise=%.2f\n", wall_frames, up_wall);
        return wall_frames > 5 && up_wall > 50 && planted && into_grab && hang_frames && pulled_up &&
               pos.z > start.z + 200;
    }
    if (test.expected == 40) return wall_frames >= 10 && along_wall > 100 && peak > 50 &&
                                   (test.challenge != 8 || (jumped_off && pos.x - start.x < -1700));
    if (test.expected == 10) return into_grab && hang_frames && pulled_up && pos.z > start.z + 200;
    if (test.expected == 91) {
        std::printf("roll distance=%.2f\n", roll_distance);
        return drop > 200 && roll_distance > 100;
    }
    if (test.expected == 7) return launched && peak > 500 && pos.x > start.x + 1000;
    if (test.expected == 29)
        return beam_entries == 1 && crossed_beam && spline_frames > 60 && spline_distance > 1000;
    if (test.expected == 28) return mounted && dismounted && spline_distance > 2000 && drop > 1500 && soft;
    if (test.expected == 9) return cleared;
    if (test.expected == 24) return turn > 32000;
    if (test.button == MeR2)
        return min_game_speed > 0 && min_game_speed < 1 && w.get_bool(w.get_object(pawn, "Controller"), "bReactionTime");
    if (test.expected == 11) return peak > 100 && (!test.run || pos.x - start.x > 500);
    if (test.expected == 15 || test.expected == 16) {
        // Compare cylinders, not world Z: the exit roof need not be level with the start.
        const float restored = actor_shape(w, pawn).half_extent.z;
        std::printf("cylinder half-height=%.2f reduction=%.2f restored=%.2f\n",
                    shape.half_extent.z, compression, restored);
        return compression >= 25 && std::fabs(restored - shape.half_extent.z) < 1 &&
               (test.expected != 16 || pos.x - start.x > 100);
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc != 4) {
        std::fprintf(stderr, "usage: me_parkour_probe <data root> <ALC3 dir> <audit|case>\n");
        return 2;
    }
    MeRuntime runtime;
    if (!runtime.boot(argv[1], "INT", [](const auto& s) {
                          // Boot I/O timings vary even for a bit-identical replay.
                          if (s.compare(0, 9, "IO reads=") != 0) std::puts(s.c_str());
                      },
                      MeRuntime::Use::PrepareWorld)) return 1;
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(argv[2], why)) throw std::runtime_error(why);
    auto& w = session.world;
    auto& k = *w.kismet();
    k.set_trace(true);
    const auto game = session.start();
    if (!game.error.empty() || !game.pawn || !game.player_input)
        throw std::runtime_error("failed SP00 startup: " + game.error);
    for (int i = 0; i < 60; ++i) session.tick_pad({1.f / 60});
    const auto first = k.trace_lines().size();
    bool ok = w.is_live(game.pawn) && k.sequences().size() == 35 && k.events().size() == 231;
    if (std::strcmp(argv[3], "audit") == 0) {
        audit(session, game.pawn);
    } else {
        const auto* t = std::find_if(std::begin(cases), std::end(cases),
                                     [&](const Case& c) { return !std::strcmp(c.name, argv[3]); });
        if (t == std::end(cases)) throw std::runtime_error("unknown case");
        ok = ok && replay(session, game.pawn, *t);
    }
    for (size_t i = first; i < k.trace_lines().size(); ++i)
        std::printf("k %s\n", k.trace_lines()[i].second.c_str());
    for (const auto& [msg, count] : w.event_errors()) std::printf("event %dx %s\n", count, msg.c_str());
    for (const auto& name : runtime.vm->missing_natives()) std::printf("missing %s\n", name.c_str());
    for (const auto& failure : take_native_export_errors()) {
        std::printf("export error %s\n", failure.c_str());
        ok = false;
    }
    std::printf("VM errors=%zu missing=%zu Kismet=%d\n", w.event_errors().size(),
                runtime.vm->missing_natives().size(), k.activations());
    return ok && w.event_errors().empty() && runtime.vm->missing_natives().empty() ? 0 : 1;
} catch (const amr::VmError& e) {
    std::fprintf(stderr, "VM: %s\n", e.message.c_str());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_parkour_probe: %s\n", e.what());
    return 1;
}
