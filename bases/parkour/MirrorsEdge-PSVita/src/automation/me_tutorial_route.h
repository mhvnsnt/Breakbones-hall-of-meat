#pragma once
// The automatic player in the training chapter. The route file has the format of Flight. The name of a checkpoint is
// the number of the lesson, "C2".
#include "automation/me_route.h"
#include "automation/scene_eyes.h"
#include "core/me_world.h"

namespace amr::vita {
class TutorialEyes {
    Vec3 last{};
    int lesson = -1, age = 0;  // of the lesson, in ticks
    bool seen = false;
    int out_of_control = 0;  // ticks in move 72

    static Object* object(World& w, Object* from, const char* name) { return from ? w.get_object(from,name) : nullptr; }
public:
    int thrown = 0;  // times the game put her back to the start of a lesson without a fall

    route::View observe(MeWorld& game) {
        auto& w = game.world;
        auto* pc = w.local_player()->controller();
        auto* pawn = object(w,pc,"Pawn");
        auto* rules = object(w,w.world_info(),"Game");
        auto* hud = w.vm().me_state->hud;
        const bool live = pawn && w.is_live(pawn);
        const auto p = live ? w.get_vec(pawn,"Location") : last;
        const auto view = w.get_rot(pc,"Rotation");
        // Zero for some ticks between two lessons: the last one still counts.
        const int active = w.get_byte(rules,"ActiveMovementChallenge");
        const int now = active ? active : std::max(lesson,0);
        route::View v{p.x,p.y,p.z,view.yaw,live ? w.get_byte(pawn,"MovementState") : 0,false,"C" + std::to_string(now),view.pitch};
        // The question after the training.
        v.complete = game.menus() ? scene_eyes::find(*game.menus(),"TdUIScene_MessageBox") != nullptr
                                  : hud && hud->state().menu == MeHudMenu::Complete;
        // She does not die here: the game catches a fall (move 72) and puts her back to the start of the lesson. A blow
        // or a wrong turn puts her back too, and only the place tells it.
        // A long jump into something soft can pass through move 72 for its last tick and still end well.
        out_of_control = v.move == 72 ? out_of_control+1 : 0;
        v.dead = !live || out_of_control > 2 || apt::property(pawn,"Health").as<int>(PropKind::Int) <= 0;
        const float dx = p.x-last.x, dy = p.y-last.y, dz = p.z-last.z;
        // The start of a lesson can place her too, some ticks after its number changed.
        age = now == lesson ? age+1 : 0;
        if (seen && !v.dead && age > 30 && dx*dx+dy*dy+dz*dz > 300.f*300.f && at_start(w,rules,p)) {
            v.dead = true;
            ++thrown;
        }
        seen = true;
        last = p;
        lesson = now;
        auto* foe = object(w,object(w,rules,"AiTutorialController"),"Pawn");
        if (foe && w.is_live(foe) && !w.get_bool(foe,"bHidden")) {
            const auto at = w.get_vec(foe,"Location");
            v.foe = true;
            v.foe_x = at.x, v.foe_y = at.y, v.foe_z = at.z;
        }
        v.held = v.move == 1 && w.get_byte(pc,"bIgnoreMoveInput") && w.get_byte(pc,"bIgnoreLookInput");
        if (v.move == 29) v.lean = w.get_float(apt::property(pawn,"Moves").element(29).object(),"BalanceFactor");
        if (v.move == 60) v.swing = w.get_float(apt::property(pawn,"Moves").element(60).object(),"SwingAngle");
        return v;
    }
    // The signals of an "until" line.
    static bool ready(MeWorld& game, const std::string& name) {
        auto& w = game.world;
        auto* pc = w.local_player()->controller();
        const auto* hud = w.vm().me_state->hud;
        auto* menus = game.menus();  // those of the PC: its scenes hold the texts, and our HUD is empty
        if (name == "free") return !w.get_byte(pc,"bIgnoreMoveInput") && !w.get_byte(pc,"bIgnoreLookInput") &&
                                   !w.get_byte(pc,"bIgnoreButtonInput") && !(hud && hud->state().menu != MeHudMenu::None) &&
                                   !(menus && menus->paused());
        if (name == "look") return !w.get_byte(pc,"bIgnoreLookInput") && !w.get_byte(pc,"bIgnoreButtonInput");
        if (name == "charged") return w.get_float(pc,"ReactionTimeEnergy") >= 100.f;
        if (name == "disarm") return hud && hud->state().disarm_window;
        if (name == "objectives" && menus) return scene_eyes::find(*menus,"TdUIScene_ObjectivesScene");
        if (name == "objectives") return hud && hud->state().menu == MeHudMenu::Objectives;
        if (name[0] == '[' && menus) return hud && scene_eyes::lesson(*menus,hud->state().language).find(name) != std::string::npos;
        if (name[0] == '[') return hud && hud->state().prompt.find(name) != std::string::npos;  // a button on the screen
        if (name.rfind("clear:",0) == 0) return clear_of_traffic(w,name);
        throw std::runtime_error("unknown signal of the training: " + name);
    }

    // SELECT, once, at its release. With the menus of the PC it goes to them as a key: the scene of the lesson takes it, or
    // the controller of the game. The frame gives them the pad of the person besides, so both halves go at once.
    static void press_select(MeWorld& game) {
        auto* menus = game.menus();
        if (!menus) {
            game.press_hud(MeHudKey::Select);
            return;
        }
        MeMenuPad pad;
        pad.dt = 0.f;
        pad.buttons = MeMenuPad::Select;
        menus->keys(pad);
        pad.buttons = 0;
        menus->keys(pad);
    }

    // Actions that Kismet has no code for and that end all the same: the HUD of MeWorld passes the locks on, and the
    // others go to the handler of their target. The report counts the rest.
    static void credit(route::Report& report) {
        // kismet.cpp leaves the crowd of the training out on purpose, see update_kind.
        report.left_out = {"TdGame.SeqAct_TdCrowdSpawner"};
        for (const char* cls : {"TdGame.SeqAct_TdDisablePlayerInput","TdGame.SeqAct_TdEnablePlayerInput",
                                "TdGame.SeqAct_TdAIPlayAnimation","Engine.SeqAct_SetStaticMesh"})
            report.dispatched[cls] = 1 << 30;
    }

private:
    static bool at_start(World& w, Object* rules, Vec3 p) {
        auto* start = object(w,rules,"CurrentStart");
        if (!start) return true;
        const auto at = w.get_vec(start,"Location");
        return std::hypot(at.x-p.x,at.y-p.y) < 60.f;
    }
};
}  // namespace amr::vita
