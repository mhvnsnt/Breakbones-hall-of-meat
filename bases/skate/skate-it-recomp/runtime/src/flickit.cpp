#include "flickit.h"

#include <algorithm>
#include <cmath>

namespace flickit {

namespace {

enum State { IDLE, ARMED, ACTIVE, COOLDOWN };

State g_state = IDLE;
bool g_nollie = false;        // started up instead of down
double g_left_time = 0;       // when the stick left the start zone
double g_last_time = 0, g_last_update = 0;
float g_last_x = 0, g_last_y = 0;
float g_last_angle = 0;       // degrees
bool g_have_rim = false;
float g_travel = 0;           // signed rim travel, + = via the left side
bool g_crossed = false;       // passed near the center (straight flick)
float g_peak_speed = 0;
double g_still_since = 0;
float g_end_angle = 0;
// Last time the stick was pulled (even lightly) toward the tail / nose: a
// quick flick can pass that point between two input samples.
double g_shallow_tail = -1, g_shallow_nose = -1;
float g_arm_mag = 0;          // how far the stick was pulled for the set-up (fades slowly)
float g_pop_mag = 0;          // flick across: furthest point reached so far, and when
double g_pop_time = 0;
double g_dip_time = -1;       // set up, and moving in toward the center (last seen)
float g_min_mag = 0;          // closest to the center since the stick left the set-up
double g_center_since = -1;   // resting near the center since, -1 = not

constexpr float kStart = 0.38f;     // magnitude to arm (crouch) / pop
constexpr float kRim = 0.35f;       // magnitude counted as "on the rim"
constexpr float kCenter = 0.22f;
constexpr float kZone = 70.0f;      // degrees around straight down/up
// A bigger angle change between two samples passed through the middle (a
// fast straight flick), not around the rim.
constexpr float kJump = 110.0f;
// Closer to the center than this share of the set-up pull = cutting across.
constexpr float kInside = 0.6f;

float wrap(float a) {
    while (a > 180.0f) a -= 360.0f;
    while (a <= -180.0f) a += 360.0f;
    return a;
}

float angle_of(float x, float y) { return std::atan2(y, x) * 57.29578f; }

bool in_start_zone(float x, float y, bool nollie) {
    float m = std::hypot(x, y);
    if (m < kStart) return false;
    float target = nollie ? 90.0f : -90.0f;
    return std::fabs(wrap(angle_of(x, y) - target)) <= kZone;
}

double g_now = 0, g_arm_time = 0;

void arm(bool nollie, float mag) {
    g_state = ARMED;
    g_arm_time = g_now;
    g_nollie = nollie;
    g_arm_mag = mag;
    g_dip_time = -1;
}

int32_t classify() {
    // "via left" is positive. For ollies the stick rolls clockwise from
    // down toward the left; for nollies counter-clockwise from up.
    float travel = g_nollie ? g_travel : -g_travel;
    // Finish direction relative to the pop direction (+ = toward the left).
    float diff = g_nollie ? -wrap(g_end_angle + 90.0f) : wrap(g_end_angle - 90.0f);
    const bool n = g_nollie;

    if (g_crossed || std::fabs(travel) < 50.0f) {
        if (std::fabs(diff) <= 22.5f) return n ? NOLLIE : OLLIE;
        if (diff > 0 && diff <= 67.5f) return n ? N_KICKFLIP : KICKFLIP;
        if (diff < 0 && diff >= -67.5f) return n ? N_HEELFLIP : HEELFLIP;
        if (diff > 67.5f) return n ? N_POPSHUVIT : POPSHUVIT;
        return n ? N_FSPOPSHUVIT : FSPOPSHUVIT;
    }
    float t = std::fabs(travel);
    int bin = t < 112 ? 0 : t < 157 ? 1 : t < 202 ? 2 : t < 247 ? 3 : t < 300 ? 4 : 5;
    if (travel > 0) {  // backside (via left)
        static const int32_t o[6] = {POPSHUVIT, VARIALKICKFLIP, POPSHUVIT_360, INWARDHEELFLIP, FLIP_360, INWARDHEELFLIP_360};
        static const int32_t nn[6] = {N_POPSHUVIT, N_VARIALKICKFLIP, N_360POPSHUVIT, N_INWARDHEELFLIP, N_360FLIP, N_360INWARDHEELFLIP};
        return n ? nn[bin] : o[bin];
    }
    static const int32_t o[6] = {FSPOPSHUVIT, VARIALHEELFLIP, FS360POPSHUVIT, HARDFLIP, LASERFLIP, HARDFLIP_360};
    static const int32_t nn[6] = {N_FSPOPSHUVIT, N_VARIALHEELFLIP, N_FS360POPSHUVIT, N_HARDFLIP, N_LASERFLIP, N_360HARDFLIP};
    return n ? nn[bin] : o[bin];
}

}  // namespace

bool armed() { return g_state == ARMED; }
bool busy() { return g_state != IDLE; }

void reset() {
    g_state = IDLE;
    g_shallow_tail = g_shallow_nose = -1;
}

bool update(float x, float y, double now, float sensitivity, Result& out) {
    g_now = now;
    float mag = std::hypot(x, y);
    float dt = (float)std::clamp(now - g_last_update, 0.0, 0.1);
    g_last_update = now;
    // Speed over at least 4 ms (samples can be closer together).
    static float speed = 0;
    if (now - g_last_time >= 0.004) {
        speed = std::hypot(x - g_last_x, y - g_last_y) / (float)std::min(now - g_last_time, 0.02);
        g_last_x = x;
        g_last_y = y;
        g_last_time = now;
    }
    // Let go (resting in the middle): whatever was set up is over.
    if (mag >= kCenter) g_center_since = -1;
    else if (g_center_since < 0) g_center_since = now;
    if (g_state == ACTIVE && g_crossed && g_center_since >= 0 && now - g_center_since > 0.25) g_state = IDLE;

    if (mag >= 0.25f && g_state == IDLE) {  // (not the end of the previous flick)
        float a = angle_of(x, y);
        if (std::fabs(wrap(a + 90.0f)) <= kZone) g_shallow_tail = now;
        if (std::fabs(wrap(a - 90.0f)) <= kZone) g_shallow_nose = now;
    }

    switch (g_state) {
    case IDLE: {
        // Quick soft flick: a light pull one way then, within a few samples,
        // the far half the other way.
        if (mag >= kStart) {
            float a = angle_of(x, y);
            bool up = std::fabs(wrap(a - 90.0f)) <= 90.0f, down = std::fabs(wrap(a + 90.0f)) <= 90.0f;
            double since = -1;
            if (up && g_shallow_tail >= 0 && now - g_shallow_tail < 0.15) { g_nollie = false; since = g_shallow_tail; }
            else if (down && g_shallow_nose >= 0 && now - g_shallow_nose < 0.15) { g_nollie = true; since = g_shallow_nose; }
            if (since >= 0) {
                g_state = ACTIVE;
                g_left_time = since;
                g_crossed = true;
                g_travel = 0;
                g_have_rim = false;
                g_peak_speed = speed;
                g_pop_mag = 0;
                g_min_mag = 0;
                g_arm_mag = kStart;
                g_shallow_tail = g_shallow_nose = -1;
                goto active;
            }
        }
        if (in_start_zone(x, y, false)) { arm(false, mag); return false; }
        if (in_start_zone(x, y, true)) { arm(true, mag); return false; }
        return false;
    }

    case ARMED:
        g_arm_mag = std::max(mag, g_arm_mag * std::exp(-dt / 0.2f));
        if (mag < kInside * g_arm_mag) g_dip_time = now;
        if (in_start_zone(x, y, g_nollie)) return false;  // holding = crouch
        // Left the start zone: track the gesture.
        g_state = ACTIVE;
        g_left_time = now;
        g_peak_speed = speed;
        g_pop_mag = 0;
        g_have_rim = mag >= kRim;
        g_last_angle = angle_of(x, y);
        g_end_angle = g_last_angle;
        g_still_since = now;
        // Count the roll from the pop-prep direction, not the zone edge.
        g_travel = g_have_rim ? wrap(g_last_angle - (g_nollie ? 90.0f : -90.0f)) : 0.0f;
        // A flick cuts across the middle, a roll follows the rim. The line from
        // down to up-left passes the center at 0.38 of the way out, so cutting
        // inside is what counts, not touching the center.
        g_crossed = (g_dip_time >= 0 && now - g_dip_time < 0.04) || std::fabs(g_travel) > kJump;
        g_min_mag = std::fabs(g_travel) > kJump ? 0.0f : mag;
        if (g_crossed) g_travel = 0;
        goto active;  // this sample may already complete the flick

    case COOLDOWN:
        // Wait for the stick to come back to center before the next trick,
        // so returning from a flick never arms the opposite gesture.
        if (mag < 0.17f) g_state = IDLE;
        // Pulled straight across to set up the next one (the center can pass
        // unseen between two samples).
        else if (mag >= kStart && std::fabs(wrap(angle_of(x, y) - g_end_angle)) > 60.0f &&
                 std::fabs(std::fabs(angle_of(x, y)) - 90.0f) < 45.0f) {
            arm(in_start_zone(x, y, true), mag);
        }
        return false;

    case ACTIVE:
    active: {
        g_min_mag = std::min(g_min_mag, mag);
        // Moving outward again (a diagonal flick passes the center at just about
        // the set-up distance: noise there must not count as pulling).
        const bool outward = mag > g_min_mag + 0.13f;
        // Pulled back into the set-up position (let go and pulled again, or only
        // wandered off): set up again.
        if (in_start_zone(x, y, g_nollie) && (g_crossed ? outward : std::fabs(g_travel) < 50.0f) &&
            std::fabs(std::fabs(angle_of(x, y)) - 90.0f) < 60.0f) {
            arm(g_nollie, std::max(mag, g_crossed ? 0.0f : g_arm_mag));
            return false;
        }
        g_peak_speed = std::max(g_peak_speed, speed);
        bool done = false, abort = false;
        bool rolled = !g_crossed && std::fabs(g_travel) >= 50.0f;
        if (!g_crossed) {
            if (mag < kCenter) {
                if (rolled) done = true;  // released after a roll
                else g_crossed = true;
            } else if (mag < kInside * g_arm_mag && !rolled) {
                g_crossed = true;
            } else if (mag >= kRim) {
                float a = angle_of(x, y);
                float d = g_have_rim ? wrap(a - g_last_angle) : 0.0f;
                if (std::fabs(d) > kJump && !rolled) {
                    g_crossed = true;  // straight across between two samples
                } else {
                    g_travel += d;
                    if (std::fabs(d) > 2.0f || !g_have_rim) g_still_since = now;
                    g_have_rim = true;
                    g_last_angle = g_end_angle = a;
                    rolled = std::fabs(g_travel) >= 50.0f;
                    // A roll completes when the stick settles or goes all the way round.
                    if (rolled && now - g_still_since > 0.07) done = true;
                    if (std::fabs(g_travel) >= 330.0f) done = true;
                }
            }
            if (g_crossed) g_travel = 0;
        }
        if (g_crossed && !done) {
            // A flick pops when it arrives on the far half: at the edge, or
            // where a lighter one stops. That point decides the trick, not the
            // side it passed the center on.
            float a = angle_of(x, y);
            if (outward && mag >= kCenter && mag > g_pop_mag + 0.02f && std::fabs(wrap(a - (g_nollie ? -90.0f : 90.0f))) <= 112.5f) {
                g_pop_mag = mag;
                g_pop_time = now;
                g_end_angle = a;
            }
            if (g_pop_mag >= kStart && (g_pop_mag >= 0.85f || mag < g_pop_mag - 0.1f || now - g_pop_time > 0.03)) done = true;
        }
        if (!done && now - g_left_time > 0.6) {
            if (rolled) done = true;
            else abort = true;  // released from the crouch without a flick
        }
        if (!done && !abort) return false;
        g_state = COOLDOWN;
        g_shallow_tail = g_shallow_nose = -1;
        if (abort) return false;
        out.gesture = classify();
        out.start = g_arm_time;
        out.duration = (float)std::clamp(now - g_left_time, 0.05, 0.6);
        out.strength = std::clamp(1.2f + g_peak_speed / 12.0f, 1.2f, 4.5f) * sensitivity;
        return true;
    }
    }
    return false;
}

const char* name(int32_t g) {
    static const char* names[30] = {
        "heelflip", "kickflip", "nollie", "nollie heelflip", "nollie kickflip", "nollie pop shove-it",
        "nollie 360 shove-it", "nollie FS pop shove-it", "nollie FS 360 shove-it", "ollie", "pop shove-it",
        "360 shove-it", "FS pop shove-it", "FS 360 shove-it", "inward heelflip", "varial heelflip",
        "varial kickflip", "hardflip", "360 inward heelflip", "laser flip", "360 flip", "360 hardflip",
        "nollie inward heelflip", "nollie varial heelflip", "nollie varial kickflip", "nollie hardflip",
        "nollie 360 inward heelflip", "nollie laser flip", "nollie 360 flip", "nollie 360 hardflip",
    };
    return g >= 0 && g < 30 ? names[g] : "?";
}

}  // namespace flickit
