// Random cuts of a director track over random actors, played with jumps in time, and what each step asked of the player's
// controller, for tools/ui_tree_bench/director.py. The Matinee is a real one, moved by the calls that the scripts use.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/kismet.h"
#include "core/linker.h"
#include "core/matinee.h"
#include "core/ui/base.h"
#include "host/ui_widget_bench.h"

namespace amr {
namespace {

bool quiet = true;

uint32_t bits(float v) {
    uint32_t n;
    std::memcpy(&n, &v, sizeof n);
    return n;
}
std::string called(const Object* o) { return o ? names().str(o->name) : "None"; }

void set_view(Vm& vm, Frame& f, Object* self, uint8_t*) {
    auto* target = vm.get_object(f);
    uint8_t held[64]{};
    Property* params = nullptr;
    const auto* value = vm.get_ref(f, held, &params);
    vm.finish(f);
    vm.world->set_object(self, "ViewTarget", target);
    auto* type = params ? prop_struct_type(params) : nullptr;
    float time = -1.f, exponent = -1.f;
    uint8_t function = 255;
    if (value && type) {
        std::memcpy(&time, value + type->find_prop(names().make("BlendTime"))->offset, sizeof time);
        std::memcpy(&exponent, value + type->find_prop(names().make("BlendExp"))->offset, sizeof exponent);
        function = value[type->find_prop(names().make("BlendFunction"))->offset];
    }
    if (!quiet) std::printf("call\tview %s %u %d %u\n", called(target).c_str(), bits(time), int(function), bits(exponent));
}
void notify(Vm& vm, Frame& f, Object*, uint8_t*) {
    const bool now = vm.get_bool(f);
    vm.finish(f);
    if (!quiet) std::printf("call\tnotify %d\n", int(now));
}

uint8_t* element(const apt::Value& list, const char* field, int32_t i) {
    return const_cast<uint8_t*>(list.element(i).field(field).data);
}

}  // namespace

int director_bench(Linker& linker, uint32_t seed, int count) {
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    register_kismet_natives(vm, world);
    auto* event = static_cast<Function*>(linker.find("Engine.PlayerController.NotifyDirectorControl", "Function"));
    if (!event) return std::fprintf(stderr, "no NotifyDirectorControl\n"), 1;
    event->func_flags |= FUNC_Native;
    event->script.clear();
    if (!vm.register_native("Engine.PlayerController.NotifyDirectorControl", notify) ||
        !vm.register_native("Engine.PlayerController.SetViewTarget", set_view) || !world.kismet())
        return std::fprintf(stderr, "the calls are not replaced\n"), 1;
    auto& matinee = *world.kismet()->matinee();

    const auto dice = [&](uint32_t sides) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % sides;
    };
    const auto make = [&](const char* type, const std::string& name, Object* outer = nullptr) {
        return vm.new_object(linker.find_class(type), outer, names().make(name));
    };
    const auto resize = [](Object* o, const char* field, int32_t n) {
        const auto at = apt::property(o, field);
        array_resize(*reinterpret_cast<ScriptArray*>(const_cast<uint8_t*>(at.data)), n, prop_element_stride(prop_inner(at.property)));
        return apt::property(o, field);
    };
    const auto list = [&](Object* o, const char* field, const std::vector<Object*>& items) {
        const auto at = resize(o, field, int32_t(items.size()));
        std::copy(items.begin(), items.end(), static_cast<Object**>(at.array().data));
    };

    for (int n = 0; n < count; ++n) {
        quiet = true;
        auto* player = make("Engine.PlayerController", "Player");
        auto* pawn = make("Engine.CameraActor", "Pawn");
        auto* op = make("Engine.SeqAct_Interp", "Op");
        auto* data = make("Engine.InterpData", "Data", op);
        world.set_float(data, "InterpLength", 100.f);
        world.set_object(op, "InterpData", data);
        std::vector<Object*> groups, actors;
        const uint32_t cameras = 1 + dice(4);
        std::string line;
        const auto links = resize(op, "VariableLinks", int32_t(cameras));
        for (uint32_t i = 0; i < cameras; ++i) {
            const std::string name = "Cam" + std::to_string(i);
            groups.push_back(make("Engine.InterpGroup", "Group" + std::to_string(i), data));
            world.set_name(groups[i], "GroupName", names().make(name));
            str_set(*reinterpret_cast<ScriptArray*>(element(links, "LinkDesc", int32_t(i))), name);
            const bool there = dice(5) != 0;
            actors.push_back(there ? make("Engine.CameraActor", "Actor" + std::to_string(i)) : nullptr);
            if (there) {
                auto* variable = make("Engine.SeqVar_Object", "Var" + std::to_string(i), op);
                world.set_object(variable, "ObjValue", actors[i]);
                auto& linked = *reinterpret_cast<ScriptArray*>(element(links, "LinkedVariables", int32_t(i)));
                array_resize(linked, 1, sizeof(Object*));
                static_cast<Object**>(linked.data)[0] = variable;
            }
            line += there ? "\t1" : "\t0";
        }
        auto* director = make("Engine.InterpGroupDirector", "Director", data);
        world.set_name(director, "GroupName", names().make("Director"));
        auto* track = make("Engine.InterpTrackDirector", "Track", director);
        list(director, "InterpTracks", {track});
        groups.push_back(director);
        list(data, "InterpGroups", groups);
        std::printf("round%s\n", line.c_str());

        const uint32_t cuts = 1 + dice(5);  // the PC also tells the player at the end of a track without any cut
        const auto keys = resize(track, "CutTrack", int32_t(cuts));
        uint32_t quarter = dice(3);
        for (uint32_t i = 0; i < cuts; ++i, quarter += dice(4)) {
            const float at = float(quarter) / 4.f, blend = float(dice(4)) / 3.f;
            const uint32_t to = dice(cameras + 3);
            const std::string target = to < cameras ? "Cam" + std::to_string(to) : to == cameras ? "Director" : to == cameras + 1 ? "Missing" : "None";
            const Name group = target == "None" ? Name{} : names().make(target);
            std::memcpy(element(keys, "Time", int32_t(i)), &at, sizeof at);
            std::memcpy(element(keys, "TransitionTime", int32_t(i)), &blend, sizeof blend);
            std::memcpy(element(keys, "TargetCamGroup", int32_t(i)), &group, sizeof group);
            std::printf("cut\t%u\t%u\t%s\n", bits(at), bits(blend), target.c_str());
        }

        matinee.directed_player = nullptr;
        matinee.activate(op, 0);
        world.set_object(player, "ViewTarget", pawn);
        matinee.directed_player = player;
        const auto run = [&](const std::string& what, auto&& call) {
            std::printf("run\t%s\n", what.c_str());
            quiet = false, call(), quiet = true;
            std::printf("done\nview\t%s\n", called(world.get_object(player, "ViewTarget")).c_str());
        };
        for (uint32_t i = 1 + dice(8); i--;) {
            const uint32_t what = dice(8);
            auto* some = dice(4) ? actors[dice(cameras)] : pawn;
            if (what == 0 && some) {
                world.set_bool(some, "bDeleteMe", true);
                std::printf("delete\t%s\n", called(some).c_str());
            } else if (what == 1 && some) {
                world.set_object(player, "ViewTarget", some);
                std::printf("look\t%s\n", called(some).c_str());
            } else {
                // A quarter is often the very time of a cut.
                const float at = float(dice(quarter + 3)) / 4.f + (dice(3) ? 0.f : 0.125f);
                run("at\t" + std::to_string(bits(at)), [&] { matinee.set_position(op, at, dice(2) != 0); });
            }
        }
        if (!dice(4)) {  // the player already looks where he looked before
            world.set_object(player, "ViewTarget", pawn);
            std::printf("look\tPawn\n");
        }
        run("end\t0", [&] { matinee.halt(op); });
        matinee.checkpoint_clear();
    }
    return 0;
}

}  // namespace amr
