#pragma once
#include <cstdint>

// Skate 3 style "Flick-It" recognition on an analog stick.
//
// Gestures start by pulling the stick down (ollie family) or pushing it up
// (nollie family). The trick is chosen by where the stick finishes and how far
// it rolled around the rim on the way:
//   straight flick: up = ollie, up-left = kickflip, up-right = heelflip,
//                   left / right = (FS) pop shove-it
//   roll via left:  quarter = pop shove-it, half = 360 shove-it,
//                   finish up-left = varial kickflip, past the top to
//                   up-right = inward heelflip, full circle = 360 flip /
//                   360 inward heelflip
//   roll via right: mirrored (FS shove-its, varial heelflip, hardflip,
//                   laser flip, 360 hardflip)
// Nollie tricks mirror everything vertically.
namespace flickit {

// Gesture IDs of the game's trick recognizer (lm_Buttonless).
enum Gesture : int32_t {
    HEELFLIP = 0, KICKFLIP = 1, NOLLIE = 2, N_HEELFLIP = 3, N_KICKFLIP = 4,
    N_POPSHUVIT = 5, N_360POPSHUVIT = 6, N_FSPOPSHUVIT = 7, N_FS360POPSHUVIT = 8,
    OLLIE = 9, POPSHUVIT = 10, POPSHUVIT_360 = 11, FSPOPSHUVIT = 12, FS360POPSHUVIT = 13,
    INWARDHEELFLIP = 14, VARIALHEELFLIP = 15, VARIALKICKFLIP = 16, HARDFLIP = 17,
    INWARDHEELFLIP_360 = 18, LASERFLIP = 19, FLIP_360 = 20, HARDFLIP_360 = 21,
    N_INWARDHEELFLIP = 22, N_VARIALHEELFLIP = 23, N_VARIALKICKFLIP = 24, N_HARDFLIP = 25,
    N_360INWARDHEELFLIP = 26, N_LASERFLIP = 27, N_360FLIP = 28, N_360HARDFLIP = 29,
};

struct Result {
    int32_t gesture;
    float duration;  // seconds
    float strength;  // peak "acceleration" in g, drives pop height
    double start;    // when the stick was pulled for it (now_seconds)
    double done = 0; // when it was complete
};

// Feed the stick every input update (x right, y up, -1..1). Returns true when
// a gesture completed.
bool update(float x, float y, double now_seconds, float sensitivity, Result& out);

// Drops any gesture in progress (back to idle).
void reset();

// True while the stick is held in a gesture start zone (crouch / pop prep).
bool armed();

// True from the crouch until the stick is back near the center after a trick.
bool busy();

const char* name(int32_t gesture);

}  // namespace flickit
