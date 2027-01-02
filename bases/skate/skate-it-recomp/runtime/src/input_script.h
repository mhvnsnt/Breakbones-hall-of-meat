#pragma once
#include <string>

// Scripted controller input for automated testing (--script file).
//
// One command per line, executed in order ('#' starts a comment):
//   wait <sec>                    do nothing
//   press <button> [sec]          press and release (default 0.12 s), then wait 0.25 s
//   hold <button> <sec>           hold for the duration
//   down <button> / up <button>   change a button without waiting
//   lstick <x> <y> <sec>          hold the left stick (x right, y up, -1..1)
//   rstick <x> <y> <sec>          hold the right stick
//   path <x,y> <x,y> ... <sec>    move the right stick through points over <sec>
//   point <x> <y>                 aim the Wii Remote pointer (-1..1, +y down); "point off" hides it
//   shot <name>                   save the next presented frame as <shot-dir>/<name>.png
//   log <text>                    write a marker to the log
//   repeat <n> ... end            repeat the enclosed commands n times
//   quit                          exit the program
// Buttons: a b x y lb rb lt rt start back guide l3 r3 up down left right
namespace input_script {

struct PadState {
    float lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
    bool a = false, b = false, x = false, y = false, lb = false, rb = false;
    bool back = false, start = false, guide = false, l3 = false, r3 = false;
    bool up = false, down = false, left = false, right = false;
    bool pointer = false;          // pointer set by the script
    float px = 0, py = 0;          // -1..1, +y down
};

bool load(const std::string& path, const std::string& shot_dir);
bool active();
// Advances the script; returns the scripted pad state for this moment.
PadState update(double now);

}  // namespace input_script
