#include "me_popup.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "props.h"
#include "world.h"

namespace amr {
namespace {
int health(World& w, Object* pawn) {
    auto* p = w.prop_of(pawn, "Health");
    int32_t v = 0;
    if (p && p->pk == PropKind::Int) std::memcpy(&v, pawn->props + p->offset, sizeof v);
    return v;
}
}  // namespace

MePopUp me_pop_up(World& w, Object* controller) {
    MePopUp out;
    auto* hud = controller ? w.get_object(controller, "myHUD") : nullptr;
    auto* kind = hud ? w.prop_of(hud, "PopUpType") : nullptr;
    if (!kind || !w.get_byte(hud, "PopUpType")) return out;
    // TdHUD.PostRender and DrawHUD, then DrawLivingHUD: what must hold before the message is looked at.
    auto* info = w.world_info();
    auto* pawn = w.get_object(controller, "Pawn");
    if (!w.get_bool(hud, "bShowHUD") || w.get_bool(hud, "bShowScores") || !pawn || health(w, pawn) <= 0 ||
        w.get_object(info, "Pauser")) return out;
    const auto type = MePopUp::Kind(w.get_byte(hud, "PopUpType"));
    const float last = w.get_float(hud, "PopUpDuration");
    const float time = w.get_float(info, "TimeSeconds") - w.get_float(hud, "PopUpStartTime");
    if (time > last || (type == MePopUp::Skip && !w.get_bool(controller, "bCinematicMode"))) {
        w.set_byte(hud, "PopUpType", 0);
        return out;
    }
    if (type == MePopUp::Tutorial && w.get_byte(controller, "bIgnoreButtonInput") > 0) return out;
    out.kind = type;
    out.fade = w.get_float(hud, "FadeAmount");
    out.alpha = (time < 1.f ? time : time > last - 1.f ? last - time : 1.f) * out.fade;
    if (auto* text = w.prop_of(hud, "PopUpMessage"); text && text->pk == PropKind::Str)
        out.text = str_get(*reinterpret_cast<const ScriptArray*>(hud->props + text->offset));
    // Without the menus of the PC nobody counts the bags: no icon alone.
    if (out.text.empty()) out = {};
    return out;
}

MeReticleMark me_reticle_mark(World& w, Object* controller) {
    MeReticleMark out;
    auto* pawn = controller ? w.get_object(controller, "Pawn") : nullptr;
    if (!pawn) return out;
    out.armed = w.get_object(pawn, "Weapon") != nullptr;
    out.charged = w.prop_of(controller, "ReactionTimeEnergy") && w.get_float(controller, "ReactionTimeEnergy") >= 100.f;
    out.hit = w.prop_of(pawn, "LastEnemyHitTimeOut") && w.get_float(w.world_info(), "TimeSeconds") < w.get_float(pawn, "LastEnemyHitTimeOut");
    return out;
}

MePopUpPlace me_pop_up_place(MePopUp::Kind kind, float button, float width, float height) {
    // PopUpPos of TdSPHUD. The heights are the ones that the PC measures with (MaxCharHeight): 25 and 35 for the letters
    // and the buttons of 720 lines, and 38 is the most of all sizes, which the shadow goes by. It counts in whole pixels.
    constexpr float at[2] = {96, 80}, icon = 32, letters = 25, buttons = 35, tallest = 38, shadow = .04f;
    const float x = width / 1280, y = height / 720;
    MePopUpPlace out;
    out.scale = float(double(width) * double(.56249994f)) / 720;
    float cursor = 0;
    if (kind == MePopUp::Bag || kind == MePopUp::Objective) {
        out.icon[0] = at[0] * x, out.icon[1] = (at[1] - icon * .5f) * y;
        out.icon[2] = icon * x, out.icon[3] = icon * y;
        cursor += (icon + 32) * x;
    }
    if (button > 0) {
        out.button[0] = at[0] * x + cursor;
        out.button[1] = at[1] * y - std::trunc(buttons * out.scale) * .5f;
        cursor += std::trunc(button * out.scale) + 16 * x;
    }
    out.text[0] = at[0] * x + cursor;
    out.text[1] = at[1] * y - std::trunc(letters * out.scale) * .5f;
    out.shadow = std::max(1.f, tallest * (height / 720) * shadow);
    return out;
}

}  // namespace amr
