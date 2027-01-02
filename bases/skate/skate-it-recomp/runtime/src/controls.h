#pragma once
#include <cstdint>

// Interface between host input (host_input.cpp) and the game hooks
// (game_hooks.cpp). Everything runs on the guest thread.
namespace controls {

// Values for the game's logical input channels while the Skate 3 control
// scheme is active (see Sk8::Input::cInput channels).
struct Overrides {
    bool active = false;
    float manual = 0;     // + = tail down (manual), - = nose manual
    bool grab = false;
    float grab_value = 0;
    float brake = 0;
    int crouch = 0;       // 1 stick pulled down for a trick, -1 pushed up (nollie)
};
const Overrides& overrides();

// Pops a stick-recognized trick gesture for the game's gesture recognizer.
bool gesture_waiting();
bool pop_gesture(int32_t& id, float& duration, float& strength, bool& first);  // first: not offered before
void gesture_used();  // a trick started
void forget_gestures();
double get_up_asked();  // seconds since a button or flick last asked to get up

}  // namespace controls

namespace wiimote {
bool rumble(int chan);
}
