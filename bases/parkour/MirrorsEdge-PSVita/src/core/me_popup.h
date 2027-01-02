// The small message of the game: bags found, a scene that can be skipped, the zoom of the rifle, the lesson page of the
// training. The scripts fill it (TdSPHUD.ActivatePopUp); here is what TdSPHUD.DrawPopUp makes of it.
#pragma once

#include <cstdint>
#include <string>

namespace amr {

class World;
struct Object;

struct MePopUp {
    enum Kind : uint8_t { None, Sniper, Objective, Tutorial, Bag, Skip };  // EPopUpType
    Kind kind = None;
    float alpha = 0.f;  // its own second in and second out, times the fade of the display
    float fade = 1.f;   // of the display: the shadow has it alone
    std::string text;

    bool shown() const { return kind != None && alpha > 0.f; }
    bool operator==(const MePopUp& o) const { return kind == o.kind && alpha == o.alpha && fade == o.fade && text == o.text; }
};

// The mark in the middle of the screen, TdSPHUD.DrawLivingHUD: a weapon adds its own, red for a while after it hit
// somebody; the small one changes when the slow time is full.
struct MeReticleMark {
    bool armed = false, charged = false, hit = false;
    bool operator==(const MeReticleMark& o) const { return armed == o.armed && charged == o.charged && hit == o.hit; }
};
MeReticleMark me_reticle_mark(World& w, Object* controller);

// Once in a frame: a message whose time is over is taken away, as DrawPopUp does.
MePopUp me_pop_up(World& w, Object* controller);

// Where it is drawn, for a screen of width x height. The PC draws at 1280 x 720 and moves with the size of the screen.
struct MePopUpPlace {
    float icon[4]{};             // x, y, width, height; no width without one
    float button[2]{}, text[2]{};
    float scale = 1.f;           // of the letters that are made for 720 lines
    float shadow = 1.f;
};
// `button`: the width of its picture in the font, 0 without one.
MePopUpPlace me_pop_up_place(MePopUp::Kind kind, float button, float width, float height);

}  // namespace amr
