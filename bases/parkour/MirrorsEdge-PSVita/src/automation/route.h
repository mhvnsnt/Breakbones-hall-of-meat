#pragma once

// No world access. Both games supply one observation and receive one controller sample.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <istream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace route {
// A crossing is clear if every fast mover stays outside the sphere for the whole interval.
struct Crossing {
    float x, y, z, radius, seconds;
    explicit Crossing(const std::string& name) {
        char extra;
        if (std::sscanf(name.c_str(),"clear:%f,%f,%f,%f,%f%c",&x,&y,&z,&radius,&seconds,&extra) != 5 ||
            !std::isfinite(x+y+z+radius+seconds) || radius <= 0 || seconds < 0)
            throw std::runtime_error("clear needs X,Y,Z,R,S: " + name);
    }
    bool blocked(float px, float py, float pz, float vx, float vy, float vz) const {
        const float speed2 = vx*vx + vy*vy + vz*vz;
        if (speed2 < 300*300) return false;
        const float dx = x-px, dy = y-py, dz = z-pz;
        const float t = std::clamp((dx*vx + dy*vy + dz*vz) / speed2,0.f,seconds);
        const float a = dx-vx*t, b = dy-vy*t, c = dz-vz*t;
        return a*a + b*b + c*c < radius*radius;
    }
};
enum class Key { None, Jump, Slide, Use, Attack, Skip, Turn, React, Weapon, Zoom };  // Skip: the button that skips a film
struct Pad {
    int lx = 128, ly = 128, rx = 128, ry = 128;
    Key key = Key::None, also = Key::None;  // two buttons at the most, as jump and attack
};
struct View {
    float x, y, z;
    int yaw, move;
    bool dead;
    std::string checkpoint;
    int pitch = 0;
    bool film = false;  // a film that the player may skip is playing, see Player::needs_film
    bool complete = false;  // the chapter is over and the screen that says so is up
    float lean = 0;     // on a beam: how far she leans, -1 to 1. She falls after she stays at one of the ends
    bool foe = false;   // the partner or the enemy of the lesson lives, at this place. In a disarm: the nearest armed enemy
    float foe_x = 0, foe_y = 0, foe_z = 0;
    int foe_move = 0;   // the MovementState of the enemy: 35 is the stumble after a blow that landed
    bool left = true, right = true;  // facing him: there is floor where a jump to this side ends
    bool held = false;  // the game has taken the controls to show something: the clock of a step stands still
    float swing = 0;    // on a bar (move 60): the angle, positive in front of it
    const void* mover = nullptr;  // the mover under the player, with its pivot and yaw
    float base_x = 0, base_y = 0, base_z = 0;
    int base_yaw = 0;
    bool completed = false;  // the scripts of the chapter have reached its end
    bool armed = false, disarm = false;  // see Player::needs_foe. disarm: the game would let her take the weapon
    float eye_x = 0, eye_y = 0, eye_z = 0;  // see Player::target: where the view starts,
    bool zoomed = false;                    // whether she looks through the scope,
    bool aims = false;                      // and whether the actor of the step is there, with its place
    float aim_x = 0, aim_y = 0, aim_z = 0;
};
struct Step {
    std::string op, name;
    std::string from;  // check: a restart here stands at the start of this earlier checkpoint
    float x = 0, y = 0, z = 0, radius = 0, seconds = 0, pitch = 0;
    int line = 0;
    bool resumed = false;  // check: the game does not award it after a resume at the check before
    Key keys[2] = {Key::None, Key::None};  // press, ahead, hold, go
    int state = 0;                         // go: the MovementState that ends it
    int blows = 0;                         // fight: his stumbles before she takes the weapon, 0 = never
    int steps = 0;                         // near: how many steps are only for a player who is there
    float rest = 1;         // gun: seconds without anybody in sight that end it
    bool keep = false;      // disarm: she keeps the weapon
    bool early = false;     // disarm: anticipate the blow before the window opens
    bool zoom = false;      // shoot: through the scope
    bool straight = false;  // jump, climb, hold, go: on the ground the stick is straight ahead, the view alone steers
};

// "jump", or "jump+attack", or "-" for none.
inline bool read_keys(const std::string& text, Key (&keys)[2]) {
    static constexpr struct { const char* name; Key key; } names[] = {
        {"jump",Key::Jump}, {"slide",Key::Slide}, {"use",Key::Use}, {"attack",Key::Attack},
        {"select",Key::Skip}, {"turn",Key::Turn}, {"react",Key::React}, {"weapon",Key::Weapon}, {"zoom",Key::Zoom}};
    if (text == "-") return true;
    std::istringstream in(text);
    std::string word;
    int n = 0;
    while (std::getline(in,word,'+')) {
        const auto* found = std::find_if(std::begin(names),std::end(names),[&](const auto& k) { return word == k.name; });
        if (found == std::end(names) || n == 2) return false;
        keys[n++] = found->key;
    }
    return n > 0;
}

// The checkpoint that a run from this start may go without, or none.
inline std::string absent_after_resume(const std::vector<Step>& steps, const std::string& start) {
    const Step* before = nullptr;
    for (const auto& s : steps) {
        if (s.op != "check") continue;
        if (before && before->name == start) return s.resumed ? s.name : "";
        before = &s;
    }
    return "";
}

// Optional QA prefix. Older players reject the directive instead of silently
// measuring a full chapter. Keep the whole route for resume and death handling.
struct Window {
    std::string start;
    int frames = 0;
    std::string chapter = "SP01b";  // the line "chapter ID" before everything else names another one
};

inline std::vector<Step> read(std::istream& file, Window* window = nullptr) {
    if (window) *window = {};
    std::vector<Step> steps;
    std::string line;
    int n = 0;
    while (std::getline(file, line)) {
        Step s;
        s.line = ++n;
        std::istringstream row(line.substr(0, line.find('#')));
        if (!(row >> s.op)) continue;
        if (window && s.op == "chapter" && steps.empty() && !window->frames) {
            std::string extra;
            if (!(row >> window->chapter) || window->chapter.size() > 8 || row >> extra)
                throw std::runtime_error("invalid route chapter");
            continue;
        }
        if (window && s.op == "window" && steps.empty() && !window->frames) {
            int seconds;
            std::string extra;
            if (!(row >> window->start >> seconds) || seconds < 1 || seconds > 3600 || row >> extra)
                throw std::runtime_error("invalid route window");
            window->frames = 30 * seconds;
            continue;
        }
        bool valid = true;
        if (s.op == "wait" || s.op == "use" || s.op == "attack" || s.op == "crouch") row >> s.seconds;
        else if (s.op == "disarm") {
            row >> s.seconds;
            if (row && !row.eof() && !(row >> std::ws).eof() && row.peek() != 'e') {
                row >> s.radius;
                valid = s.radius > 0 && s.radius < 5000;
                std::string word;
                if (row && !row.eof() && !(row >> std::ws).eof() && row.peek() == 'k' && row >> word)
                    valid &= s.keep = word == "keep";
            }
        }
        else if (s.op == "gun") {
            row >> s.radius >> s.seconds;
            valid = s.radius > 0 && s.radius < 5000;
            if (row && !row.eof() && !(row >> std::ws).eof()) {
                row >> s.rest;
                valid &= s.rest > 0 && s.rest <= 10;
            }
        }
        else if (s.op == "ambush") {
            row >> s.radius >> s.seconds;
            valid = s.radius > 0 && s.radius < 5000;
        }
        else if (s.op == "fight") {
            row >> s.blows >> s.seconds >> s.radius;
            valid = s.blows >= 0 && s.blows < 100 && s.radius > 0 && s.radius < 5000;
        }
        else if (s.op == "check") {
            row >> s.name >> s.seconds;
            std::string word;
            if (row && row >> word) {
                if (word == "from") row >> s.from;
                else s.resumed = valid = word == "resumed";
            }
            else if (row.eof() && s.seconds > 0) row.clear();
        }
        else if (s.op == "until") row >> s.name >> s.seconds;
        else if (s.op == "face") {
            row >> s.x >> s.y >> s.seconds;
            valid = std::isfinite(s.x) && std::isfinite(s.y);
        }
        else if (s.op == "event") {
            row >> s.name >> s.seconds;
            valid = s.name == "ground" || s.name == "hang" || s.name == "interact" || s.name == "film" ||
                    s.name == "complete" || s.name == "completed";
        }
        else if (s.op == "descend" || s.op == "ascend") {
            row >> s.z >> s.seconds;
            valid = std::isfinite(s.z);
        }
        else if (s.op == "ride") {
            row >> s.radius >> s.z >> s.seconds;
            valid = (s.radius == 0 || s.radius > 45) && s.radius < 5000 && s.z > 0 && s.z < 5000;
        }
        else if (s.op == "near") {  // the next steps are for a player who is there, others go past them
            row >> s.x >> s.y >> s.z >> s.radius >> s.steps;
            s.seconds = 1;
            valid = s.radius > 0 && s.radius < 5000 && s.steps > 0 && std::isfinite(s.x+s.y+s.z);
        }
        else if (s.op == "skip") s.seconds = 2;  // for the film to end
        else if (s.op == "press" || s.op == "ahead") {
            std::string keys;
            row >> keys >> s.seconds;
            valid = (s.op == "ahead" || keys != "-") && read_keys(keys,s.keys);
        }
        else if (s.op == "go") {
            std::string keys;
            row >> keys >> s.state >> s.x >> s.y >> s.z >> s.seconds;
            valid = read_keys(keys,s.keys) && s.state > 0 && s.state < 256 && std::isfinite(s.x+s.y+s.z);
        }
        else if (s.op == "hold") {
            std::string keys;
            row >> keys >> s.x >> s.y >> s.z >> s.seconds;
            valid = read_keys(keys,s.keys) && std::isfinite(s.x+s.y+s.z);
        }
        else if (s.op == "foe") {
            row >> s.radius >> s.seconds;
            valid = s.radius > 0 && s.radius < 5000;
        }
        else if (s.op == "shoot") {
            row >> s.name;
            if (s.name == "at") {
                s.name.clear();
                row >> s.x >> s.y >> s.z;
            }
            row >> s.radius >> s.seconds;
            valid = s.radius > 0 && s.radius < 5000 && std::isfinite(s.x+s.y+s.z) &&
                    (s.name.empty() || s.name.find('.') != std::string::npos);
        }
        else if (s.op == "look") {
            int ticks = 0;
            row >> s.pitch >> ticks;
            s.seconds = float(ticks) / 30;
            valid = std::abs(s.pitch) >= 1 && std::abs(s.pitch) < 90;
            if (row && !row.eof() && !(row >> std::ws).eof()) {
                row >> s.x >> s.y >> s.z >> s.radius;
                valid &= s.radius > 0 && s.radius < 5000 && std::isfinite(s.x+s.y+s.z);
            }
        }
        else {
            valid = s.op == "run" || s.op == "enter" || s.op == "jump" || s.op == "slide" ||
                    s.op == "climb" || s.op == "mount" || s.op == "barge" || s.op == "swing" || s.op == "edge" || s.op == "roll" || s.op == "cross" ||
                    s.op == "die" || s.op == "fatal_jump";
            row >> s.x >> s.y >> s.z >> s.radius >> s.seconds;
            valid &= s.radius > 0 && s.radius < 5000 && std::isfinite(s.x+s.y+s.z);
        }
        std::string extra;
        if (valid && row && s.op == "disarm") {
            if (row >> extra) valid = s.early = extra == "early";
            else row.clear();
        }
        if (valid && row && (s.op == "jump" || s.op == "climb" || s.op == "hold" || s.op == "go")) {
            // The last word of the line. Nothing there is right too.
            if (row >> extra) valid = s.straight = extra == "straight";
            else row.clear();
        }
        if (valid && row && s.op == "shoot") {
            if (row >> extra) valid = s.zoom = extra == "zoom";
            else row.clear();
        }
        if (!valid || !row || !(s.seconds > 0 && s.seconds <= 900) || row >> extra ||
            steps.size() >= 4096 || s.name.size() > 63)
            throw std::runtime_error("invalid route line " + std::to_string(n));
        steps.push_back(s);
    }
    if (steps.empty() || steps.front().op != "check" || file.bad() ||
        (steps.back().op != "check" && steps.back().name != "complete" && steps.back().name != "completed"))
        throw std::runtime_error("route must begin at a checkpoint and end at one or with the chapter");
    for (size_t i = 0; i < steps.size(); ++i) for (int k = 1; k <= steps[i].steps; ++k)
        if (i+k+1 >= steps.size() || steps[i+k].op == "check" || steps[i+k].op == "near")
            throw std::runtime_error("near passes a checkpoint, line " + std::to_string(steps[i].line));
    if (window && window->frames && std::none_of(steps.begin(), steps.end(), [&](const Step& s) {
            return s.op == "check" && s.name == window->start;
        })) throw std::runtime_error("unknown route checkpoint");
    return steps;
}

class Player {
    std::vector<Step> path;
    size_t cursor = 0, restart = 0;
    int age = 0, phase = 0, hz, retries = 0, dead_ticks = 0, stale = 0, held = 0;
    float best = 1e30f, swung = 0, last_z = 0;
    bool dying = false;
    std::string absent;
    float ride_x = 0, ride_y = 0, ride_z = 0;
    const void* ride_on = nullptr;
    int ride_off = 0;       // ticks on another mover
    float ride_base[3]{};   // last pivot and yaw of the mover
    float walk_x = 0, walk_y = 0;  // disarm: her place in the last tick
    int blocked = 0, around = 0, side = 1;
    // fight: his stumbles, ticks in this one, ticks in his strike, ticks without either, ticks left of a press, ticks without him
    int landed = 0, reeling = 0, striking = 0, idle = 0, beat = 0, gone = 0;
    int since = 0, aside = 0;  // fight: ticks since the last stumble began, ticks left of a dodge
    bool dodged = false;       // she has jumped aside from this strike
    bool leaves = false;       // there is no floor on either side, so she walks away from it
    float home_x = 0, home_y = 0;  // fight: where it began
    int steady = 0;         // shoot: ticks with the view on the target
    float lead_x = 0, lead_y = 0;  // aim: the stick that a moving target needs when the view is on it
    bool resumed = true;    // no checkpoint awarded since the start of the run or the last death
    std::vector<bool> died;
    void seek(size_t at) {
        cursor = at;
        stale = age = phase = blocked = around = steady = 0;
        landed = reeling = striking = idle = beat = gone = since = aside = 0;
        dodged = false;
        lead_x = lead_y = 0;
        best = 1e30f;
    }
    size_t resume_at(size_t at) const {
        const auto& from = path[at].from;
        if (from.empty()) return at;
        for (size_t i=at; i-- > 0;) if (path[i].op == "check" && path[i].name == from) return i+1;
        return at;
    }
    static int axis(float value) {
        if (std::abs(value) < .02f) return 128;
        // Invert the pad's 30 percent dead zone.
        return 128 + int(std::copysign(39 + 88 * std::min(1.f, std::abs(value)), value));
    }
    static constexpr float kRadians = .00009587379924f;
    static float turn_to(float dx, float dy, int yaw) {
        return std::remainder(std::atan2(dy,dx) - yaw * kRadians, 6.283185307f);
    }
    static Pad toward(float dx, float dy, int yaw) {
        const float turn = turn_to(dx,dy,yaw);
        Pad p;
        p.rx = axis(turn * 5.f);
        p.lx = axis(std::sin(turn));
        p.ly = axis(-std::cos(turn));
        return p;
    }
    // The PC takes the sideways part of the stick into a jump. With "straight" she leaves the ground where she looks.
    static Pad toward(const Step& s, const View& v) {
        Pad p = toward(s.x-v.x,s.y-v.y,v.yaw);
        if (s.straight && v.move == 1 && std::abs(turn_to(s.x-v.x,s.y-v.y,v.yaw)) < .5f) { p.lx = 128; p.ly = 0; }
        return p;
    }
    void fail(const char* reason) { failure = std::string(reason) + " line " + std::to_string(line()); }
    // Press the button once, as a tap, then wait for the film to end.
    bool skip(const View& v, Pad& p) {
        if (!phase) {
            if (!v.film) { fail("no film to skip"); return true; }
            phase = 1;
        }
        const int tap = std::max(1,hz/15);
        if (age < tap) p.key = Key::Skip;
        else if (!v.film) { seek(cursor+1); return false; }
        else if (age >= 2*hz) { fail("the film goes on"); return true; }
        ++age;
        return true;
    }
    // Phases: turn the view to the pitch, hold it, bring it back to level.
    bool look(const Step& s, const View& v, Pad& p) {
        const float error = std::remainder((phase == 2 ? 0 : s.pitch * .01745329252f) - v.pitch * kRadians, 6.283185307f);
        const bool there = std::abs(error) < .035f;
        if (phase == 0 && there) { phase = 1; age = 0; }
        if (phase == 1 && age >= int(std::lround(s.seconds * hz))) { phase = 2; age = 0; return look(s,v,p); }
        if (phase == 2 && there) { seek(cursor+1); return false; }
        if (phase != 1 && age >= 2*hz) { fail(phase ? "the view does not come back to level" : "the view does not reach the pitch"); return true; }
        const float dx = s.x-v.x, dy = s.y-v.y, dz = s.z-v.z;
        if (s.radius > 0 && dx*dx+dy*dy+dz*dz > s.radius*s.radius) p = toward(dx,dy,v.yaw);
        p.ry = axis(-error * 5.f);
        ++age;
        return true;
    }
    static void hold(Pad& p, const Step& s) { p.key = s.keys[0]; p.also = s.keys[1]; }
    // Run to the partner and turn to him.
    bool meet(const Step& s, const View& v, Pad& p) {
        if (age >= int(std::lround(s.seconds * hz))) { fail(v.foe ? "the partner is out of reach" : "no partner"); return true; }
        ++age;
        if (!v.foe) return true;
        const float dx = v.foe_x-v.x, dy = v.foe_y-v.y, turn = turn_to(dx,dy,v.yaw);
        const bool near = std::sqrt(dx*dx+dy*dy) <= s.radius;
        if (near && std::abs(turn) <= .12f) { seek(cursor+1); return false; }
        p = toward(dx,dy,v.yaw);
        if (near) p.lx = p.ly = 128;  // turn in place
        return true;
    }
    // Walk to the enemy and stop within 110 units, which slides her to an arm's length.
    // Held by an obstacle, she goes half a second to one side, the next time to the other.
    bool close_in(const View& v, Pad& p) {
        const float dx = v.foe_x-v.x, dy = v.foe_y-v.y;
        p = toward(dx,dy,v.yaw);
        const bool near = dx*dx+dy*dy < 110*110;
        blocked = !near && std::hypot(v.x-walk_x,v.y-walk_y) < 1 ? blocked+1 : 0;
        walk_x = v.x; walk_y = v.y;
        if (blocked >= hz/3 && !around) { around = hz/2; side = -side; blocked = 0; }
        if (near) { p.lx = p.ly = 128; around = 0; }
        else if (around) {
            --around;
            const float turn = turn_to(dx,dy,v.yaw) + side * 1.2f;
            p.lx = axis(std::sin(turn));
            p.ly = axis(-std::cos(turn));
        }
        return near;
    }
    // Turn the view from her eye to a point, with the right stick alone. True while the view passes within `size` of it.
    // Call it on every tick: it learns how fast the point moves, else the view stays behind.
    bool aim(Pad& p, const View& v, float x, float y, float z, float size) {
        const float dx = x-v.eye_x, dy = y-v.eye_y, dz = z-v.eye_z, flat = std::hypot(dx,dy);
        const float up = std::atan2(dz,flat), turn = turn_to(dx,dy,v.yaw);
        const float rise = std::remainder(up - v.pitch * kRadians, 6.283185307f);
        const auto lead = [](float& kept, float error) {
            kept = std::abs(error) < .2f ? std::clamp(kept + error * .5f,-1.f,1.f) : 0.f;
            return kept;
        };
        p.rx = axis(turn * 5.f + lead(lead_x,turn));
        p.ry = axis(-rise * 5.f - lead(lead_y,rise));
        return std::hypot(turn*std::cos(up),rise) <= std::atan2(size,std::hypot(flat,dz));
    }
    // Follow the target. Once the view has been on it for a tenth of a second, press attack once, as a tap.
    bool shoot(const Step& s, const View& v, Pad& p) {
        const int tap = std::max(1,hz/15);
        const bool there = s.name.empty() || v.aims, ready = !s.zoom || v.zoomed;
        const bool on = there && (s.name.empty() ? aim(p,v,s.x,s.y,s.z,s.radius) : aim(p,v,v.aim_x,v.aim_y,v.aim_z,s.radius));
        steady = on && ready ? steady+1 : 0;
        if (!phase && steady > hz/10) phase = 1;
        if (phase) {
            if (phase++ > tap) return false;
            p.key = Key::Attack;
        } else if (!ready && age % hz < tap) p.key = Key::Zoom;  // a press that the game did not take is made again
        ++age;
        return true;
    }
    // Fire at the armed enemy that the view shows while it is on him. Over when none has been there for `rest` seconds or her weapon is gone.
    bool gun(const Step& s, const View& v, Pad& p) {
        const float dx = v.foe_x-v.x, dy = v.foe_y-v.y, dz = v.foe_z-v.z;
        const bool there = v.foe && dx*dx+dy*dy+dz*dz <= s.radius*s.radius;
        gone = there ? 0 : gone+1;
        if (age > 1 && (!v.armed || gone > s.rest*hz)) return false;
        if (there) steady = aim(p,v,v.foe_x,v.foe_y,v.foe_z,25) ? steady+1 : 0;
        // Far away in short taps: a burst spreads and empties the weapon.
        const bool far = dx*dx+dy*dy > 1500*1500;
        if (there && steady > hz/15 && (!far || age % (hz/5) < std::max(1,hz/15))) p.key = Key::Attack;
        ++age;
        return true;
    }
    // Go up to the nearest armed enemy, take the weapon when the game opens the window, then drop it.
    // She keeps a step away until he strikes, as he shoots or strikes from any distance.
    bool disarm(const Step& s, const View& v, Pad& p) {
        if (!phase && v.armed) phase = 1;
        if (phase == 1 && v.move == 1) { if (s.keep) return false; phase = 2; age = 0; }
        if (phase && !v.armed) return false;
        const int tap = std::max(1,hz/15);
        if (phase == 2 && age % (hz/2) < tap) p.key = Key::Weapon;
        if (!phase && v.foe) {
            close_in(v,p);
            // Up close the HUD can be late. Anticipate only on request: a press one tick
            // before a normal window can cost her the rising edge that takes the weapon.
            striking = v.foe_move == 17 ? striking+1 : 0;
            if (v.disarm || (s.early && striking == hz/3)) p.key = Key::Weapon;
        }
        ++age;
        return true;
    }
    // Strike the nearest armed enemy as he begins to strike, and count his stumbles. Measured on the PC against Celeste:
    // a blow in the first 9 ticks of hers makes her stumble, a later one is too late, and one while she waits makes her
    // dodge. She butts a blow that comes within 3 s of the last one (TdAI_Celeste.NotifyPrepareForMeleeAttack), so with a
    // number of blows the player waits that long and jumps aside from what comes meanwhile. When he does not strike she provokes him: after 1.5 s, or after two thirds of a second with 0 blows.
    // After `blows` stumbles take the weapon, 0.4 s into the stumble: Celeste lets go of hers after eight, and only in the
    // first 20 ticks. With 0 blows she never does and strikes until he is down. Over when she takes it, or when no armed enemy is within the radius.
    // She jumps to the side where there is floor, of two such sides towards the place where the step began. Without one she
    // goes back there.
    bool fight(const Step& s, const View& v, Pad& p) {
        const float dx = v.foe_x-v.x, dy = v.foe_y-v.y, dz = v.foe_z-v.z;
        if (!age) { home_x = v.x; home_y = v.y; }
        if (!v.foe || dx*dx+dy*dy+dz*dz > s.radius*s.radius) {
            // The enemies are in the view from the second tick on.
            if (age > 1 && ++gone > hz/10) return false;
            ++age;
            return true;
        }
        gone = 0;
        const bool reels = v.foe_move == 35;
        ++since;
        if (reels && !reeling) { ++landed; since = 0; }
        reeling = reels ? reeling+1 : 0;
        const int tap = std::max(1,hz/15), grab = hz*2/5;
        const bool ripe = s.blows && landed >= s.blows;
        if (ripe && v.move == 18) return false;  // she has the weapon
        const bool near = close_in(v,p);
        if (ripe && reels) {
            if (reeling > grab && reeling <= grab+tap) p.key = Key::Weapon;
        } else {
            striking = v.foe_move == 17 ? striking+1 : 0;
            idle = near && !reels && !striking ? idle+1 : 0;
            const float far = std::hypot(dx,dy);
            const bool rested = !s.blows || !landed || since > 3*hz;
            if (!striking) dodged = false;
            const bool missed = dodged && striking > hz/2 && far < 130;  // his strike has gone past her
            if (!beat && rested && (missed || (striking && striking <= hz/6 && far < 150) || idle >= (s.blows ? hz*3/2 : hz*2/3))) {
                beat = tap;
                idle = 0;
            } else if (!beat && !aside && !dodged && s.blows && striking && far < 260 && v.move == 1) {
                dodged = true;
                aside = hz/5;
                const float right = ((home_y-v.y)*dx-(home_x-v.x)*dy) / std::max(1.f,far);
                side = std::hypot(home_x-v.x,home_y-v.y) > 200 ? (right > 0 ? 1 : -1) : -side;
                if (!(side > 0 ? v.right : v.left)) side = -side;
                leaves = !v.left && !v.right;
            }
            if (aside && leaves) {
                p = toward(home_x-v.x,home_y-v.y,v.yaw);
                --aside;
            } else if (aside) {  // to the left or the right, a jump makes it a dodge
                p.lx = side > 0 ? 255 : 0;
                p.ly = 128;
                if (aside > hz/5-tap) p.key = Key::Jump;
                --aside;
            }
            if (beat) { p.key = Key::Attack; --beat; }
        }
        ++age;
        return true;
    }
    // Run from one side of the pivot of a mover to the other, to be a hard target,
    // until the mover has dropped by z or the time is over. The two ends turn with it. The view stays
    // on the point of the next step, to leave without a turn. Radius 0 stands still.
    bool ride(const Step& s, const View& v, Pad& p) {
        if (!v.mover) return true;
        // A strut can carry her for a tick. She changes mover once she stays on the other one.
        ride_off = v.mover == ride_on ? 0 : ride_off+1;
        const bool fresh = !phase || ride_off > hz/3;
        if (fresh || !ride_off) {
            ride_base[0] = v.base_x;
            ride_base[1] = v.base_y;
            ride_base[2] = v.base_yaw * kRadians;
        }
        const float c = std::cos(ride_base[2]), n = std::sin(ride_base[2]);
        if (fresh) {
            ride_on = v.mover;
            ride_off = 0;
            const float dx = v.x-v.base_x, dy = v.y-v.base_y;
            const float size = s.radius / std::max(1.f, std::sqrt(dx*dx+dy*dy));
            ride_x = (dx*c+dy*n)*size;
            ride_y = (dy*c-dx*n)*size;
            ride_z = v.base_z;
            phase = -1;
        }
        if (!ride_off && v.base_z < ride_z-s.z) return false;
        for (int i = 0; i < 2 && s.radius > 0; ++i, phase = -phase) {
            const float dx = ride_base[0] + float(phase)*(ride_x*c-ride_y*n) - v.x;
            const float dy = ride_base[1] + float(phase)*(ride_x*n+ride_y*c) - v.y;
            p = toward(dx,dy,v.yaw);
            if (dx*dx+dy*dy > 45*45) break;
        }
        if (cursor+1 < path.size() && path[cursor+1].op != "check")
            p.rx = toward(path[cursor+1].x-v.x,path[cursor+1].y-v.y,v.yaw).rx;
        return true;
    }
public:
    int deaths = 0, planned = 0, max_stale = 0;
    std::string failure;
    Player(std::vector<Step> steps, int rate, const std::string& start)
        : path(std::move(steps)), hz(rate), died(path.size()) {
        auto it = std::find_if(path.begin(), path.end(), [&](const Step& s) {
            return s.op == "check" && s.name == start;
        });
        if (it == path.end() || hz <= 0) throw std::runtime_error("invalid start or rate");
        cursor = restart = size_t(it - path.begin());
        absent = absent_after_resume(path,start);
    }
    bool done() const { return cursor == path.size() || !failure.empty(); }
    int line() const { return cursor < path.size() ? path[cursor].line : 0; }
    // Looking for a film costs a search. Observe it only for a step that asks.
    bool needs_film() const {
        return !done() && (path[cursor].op == "skip" || path[cursor].name == "film" ||
                           (cursor+1 < path.size() && path[cursor+1].op == "skip"));
    }
    // The same for the enemies.
    bool needs_foe() const { return !done() && (path[cursor].op == "disarm" || path[cursor].op == "fight" ||
                                                      path[cursor].op == "ambush" || path[cursor].op == "gun"); }
    // The same for what a step aims at: the eye, the scope, and the actor that it names.
    const Step* target() const { return !done() && (path[cursor].op == "shoot" || path[cursor].op == "gun") ? &path[cursor] : nullptr; }
    const Step* step() const { return cursor < path.size() ? &path[cursor] : nullptr; }
    // There is no next pad poll after the final game tick. Only the
    // pending script event may consume this observation.
    bool chapter_transition(const View& v) {
        if (done() || !v.completed || cursor + 1 != path.size() ||
            path[cursor].op != "event" || path[cursor].name != "completed") return false;
        tick(v);
        return done();
    }
    Pad tick(const View& v) { return tick(v, [](const std::string&) { return false; }); }
    template<class Ready>
    Pad tick(const View& v, Ready ready) {
        if (done()) return {};
        const float rise = v.z-last_z;
        last_z = v.z;
        if (v.dead) {
            if (!dying) {
                ++deaths;
                dying = true;
                if (path[cursor].op == "die" || path[cursor].op == "fatal_jump") {
                    died[cursor] = true;
                    ++planned;
                } else if (++retries > 2) failure = "death limit";
            }
            if (++dead_ticks > 20*hz) failure = "respawn timeout";
            return {};
        }
        if (dying) {
            dying = false;
            dead_ticks = 0;
            // The game can award a checkpoint while the approach step is still active.
            // Always restart at the observed save, never request a checkpoint switch.
            for (size_t i=restart; i<path.size(); ++i)
                if (path[i].op == "check" && path[i].name == v.checkpoint) { restart = i; break; }
            seek(resume_at(restart));
            resumed = true;
        }
        if (v.held && path[cursor].op != "until" && path[cursor].op != "check" && path[cursor].op != "event") {
            if (++held > 90*hz) fail("the controls do not come back");
            return {};
        }
        held = 0;
        while (!done()) {
            const Step& s = path[cursor];
            const bool expired = age >= int(std::lround(s.seconds * hz));
            if (s.op == "until") {
                if (ready(s.name)) { seek(cursor+1); continue; }
            } else if (s.op == "event") {
                const int state = s.name == "ground" ? 1 : s.name == "hang" ? 3 : 39;
                if (s.name == "film" ? v.film : s.name == "complete" ? v.complete : s.name == "completed" ? v.completed : v.move == state) { seek(cursor+1); continue; }
            } else if (s.op == "face") {
                // Turn in place before Use, even when the approach was a strafe.
                const float turn = turn_to(s.x-v.x,s.y-v.y,v.yaw);
                if (std::abs(turn) <= .045f) { seek(cursor+1); continue; }
                if (!expired) {
                    ++age;
                    Pad p;
                    p.rx = axis(turn * 5.f);
                    return p;
                }
            } else if (s.op == "descend" || s.op == "ascend") {
                // Wait for the mount to finish. Steering towards a world
                // point would rotate the camera and send the stick forward.
                const bool up = s.op == "ascend";
                // The way up may leave the ladder by itself before this tick.
                if (up ? v.z >= s.z : v.move == 21 && v.z <= s.z) { seek(cursor+1); continue; }
                if (!expired) {
                    ++age;
                    Pad p;
                    if (v.move == 21) p.ly = up ? 0 : 255;
                    return p;
                }
            } else if (s.op == "check") {
                if (v.checkpoint == s.name) {
                    if (cursor > restart) { retries = 0; resumed = false; }
                    restart = cursor;
                    seek(cursor+1);
                    continue;
                }
                if (expired && (s.name == absent || (s.resumed && resumed))) { seek(cursor+1); continue; }
            } else if (s.op == "skip" || s.op == "look") {
                Pad p;
                if (s.op == "skip" ? skip(v,p) : look(s,v,p)) return failure.empty() ? p : Pad{};
                continue;
            } else if (s.op == "foe") {
                Pad p;
                if (meet(s,v,p)) return failure.empty() ? p : Pad{};
                continue;
            } else if (s.op == "shoot") {
                Pad p;
                if (expired && !phase) {
                    fail(!s.name.empty() && !v.aims ? "no target" : s.zoom && !v.zoomed ? "no scope" : "the view does not stay on the target");
                    return {};
                }
                if (!shoot(s,v,p)) { seek(cursor+1); continue; }
                return p;
            } else if (s.op == "go") {
                if (v.move == s.state) { seek(cursor+1); continue; }
                if (!expired) {
                    ++age;
                    Pad p = toward(s,v);
                    hold(p,s);
                    return p;
                }
            } else if (s.op == "press" || s.op == "hold" || s.op == "ahead") {
                if (expired) { seek(cursor+1); continue; }
                ++age;
                Pad p = s.op == "hold" ? toward(s,v) : Pad{};
                if (s.op == "ahead") p.ly = 0;  // where she looks, for a move that turns the view itself
                hold(p,s);
                return p;
            } else if (s.op == "near") {
                const float dx = s.x-v.x, dy = s.y-v.y, dz = s.z-v.z;
                seek(cursor+1 + (dx*dx+dy*dy+dz*dz > s.radius*s.radius ? s.steps : 0));
                continue;
            } else if (s.op == "disarm") {
                Pad p;
                // The enemies are in the view from the second tick on.
                const float dx = v.foe_x-v.x, dy = v.foe_y-v.y, dz = v.foe_z-v.z;
                if (s.radius > 0 && age == 1 && !v.armed && (!v.foe || dx*dx+dy*dy+dz*dz > s.radius*s.radius)) {
                    seek(cursor+1);
                    continue;
                }
                if (!expired) {
                    if (!disarm(s,v,p)) { seek(cursor+1); continue; }
                    return p;
                }
            } else if (s.op == "gun") {
                Pad p;
                if (expired || !gun(s,v,p)) { seek(cursor+1); continue; }
                return p;
            } else if (s.op == "ambush") {
                // Stand still and face the nearest armed enemy until he is near, or the time is over.
                const float dx = v.foe_x-v.x, dy = v.foe_y-v.y, dz = v.foe_z-v.z;
                if (expired || (v.foe && dx*dx+dy*dy+dz*dz <= s.radius*s.radius)) { seek(cursor+1); continue; }
                ++age;
                Pad p;
                if (v.foe) p = toward(dx,dy,v.yaw);
                p.lx = p.ly = 128;
                return p;
            } else if (s.op == "fight") {
                Pad p;
                if (!expired) {
                    if (!fight(s,v,p)) { seek(cursor+1); continue; }
                    return p;
                }
            } else if (s.op == "ride") {
                Pad p;
                if (expired || !ride(s,v,p)) { seek(cursor+1); continue; }
                ++age;
                return p;
            } else if (s.op == "wait" || s.op == "use" || s.op == "attack" || s.op == "crouch") {
                if (expired) { seek(cursor+1); continue; }
                ++age;
                Pad p;
                if (s.op == "use") p.key = Key::Use;
                if (s.op == "attack") p.key = Key::Attack;
                if (s.op == "crouch") p.key = Key::Slide;
                return p;
            } else {
                const float dx = s.x-v.x, dy = s.y-v.y, dz = s.z-v.z;
                const float dist = std::sqrt(dx*dx+dy*dy+dz*dz);
                // A pass through the air does not count as being up there.
                const bool there = dist <= s.radius && (s.op != "mount" || v.move == 1 || v.move == 15);
                // The end of a chapter part can lie on the way: the game has placed her elsewhere by then.
                const bool crossed = s.op == "cross" && cursor+1 < path.size() && path[cursor+1].name == v.checkpoint;
                if (crossed || died[cursor] || (s.op != "die" && s.op != "fatal_jump" && there)) {
                    seek(cursor+1);
                    continue;
                }
                if (!expired) {
                    // Holding the planned hazard is progress until its deadline.
                    // Still fail an approach stuck outside the specified radius.
                    // Door traversal has a separate time limit and wait log.
                    if (s.op == "enter" || dist <= s.radius || dist < best-5) { best = dist; stale = 0; }
                    else max_stale = std::max(max_stale, ++stale);
                    Pad p = toward(s,v);
                    if ((s.op == "jump" || s.op == "fatal_jump") && age < hz/2) p.key = Key::Jump;
                    if ((s.op == "climb" || s.op == "mount") && age % (hz/2+1) != hz/2) p.key = Key::Jump;
                    if (s.op == "slide") p.key = Key::Slide;
                    // One press for the roll: a second one too soon after it does not count.
                    if (s.op == "roll" && v.move == 2 && dz > rise * .15f * hz) p.key = Key::Slide;
                    // Along a ledge: the stick alone, she faces the wall.
                    if (s.op == "edge") {
                        p.lx = std::sin(turn_to(dx,dy,v.yaw)) > 0 ? 255 : 1;
                        p.ly = p.rx = 128;
                    }
                    // Swing with the stick and let the bar go on the way up, in front of it.
                    if (s.op == "swing" && v.move == 60) {
                        if (v.swing > .6f && v.swing > swung) p.key = Key::Jump;
                        p.lx = 128; p.ly = 0;
                    }
                    swung = v.swing;
                    if (s.op == "barge" && age % (hz/3+1) == 0) p.key = Key::Attack;
                    // On a beam the side stick corrects the lean. The game itself keeps her on the middle line.
                    if (v.move == 29) p.lx = axis(v.lean * -4.f);
                    // On a ledge, only a push to the side counts.
                    if (v.move == 30 && s.op != "edge") { p.lx = p.lx < 128 ? 0 : 255; p.ly = 128; }
                    ++age;
                    return p;
                }
            }
            if (expired) failure = "timeout line " + std::to_string(s.line);
            ++age;
            return {};
        }
        return {};
    }
};
} // namespace route
