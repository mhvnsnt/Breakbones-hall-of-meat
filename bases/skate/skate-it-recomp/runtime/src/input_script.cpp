#include "input_script.h"
#include "gx/render.h"
#include "gx/gx.h"

#include <cstdint>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#include "config.h"
#include "log.h"
#include "overlay.h"

extern volatile int g_dump_request;
uint64_t sim_step();  // game_hooks.cpp
extern volatile uint32_t g_irq_pending;

namespace render {
void request_screenshot(const std::string& path);  // render_gl.cpp
void request_capture(const std::string& dir);
}

namespace input_script {

namespace {

struct Cmd {
    std::string op;
    std::vector<std::string> args;
    int line = 0;
};

std::vector<Cmd> g_cmds;
size_t g_pc = 0;
bool g_active = false;
double g_until = 0;       // current command ends at this time
bool g_started = false;   // current command has been initialized
int g_phase = 0;          // press: 0 = held, 1 = release gap
PadState g_pad;           // persistent button state
PadState g_frame;         // state for the running command
std::string g_shot_dir;
std::vector<std::pair<size_t, int>> g_loops;  // (start pc, remaining)
std::vector<std::pair<float, float>> g_path;
double g_path_t0 = 0, g_path_len = 0;

bool* button(PadState& p, const std::string& n) {
    if (n == "a") return &p.a;
    if (n == "b") return &p.b;
    if (n == "x") return &p.x;
    if (n == "y") return &p.y;
    if (n == "lb") return &p.lb;
    if (n == "rb") return &p.rb;
    if (n == "start") return &p.start;
    if (n == "back") return &p.back;
    if (n == "guide") return &p.guide;
    if (n == "l3") return &p.l3;
    if (n == "r3") return &p.r3;
    if (n == "up") return &p.up;
    if (n == "down") return &p.down;
    if (n == "left") return &p.left;
    if (n == "right") return &p.right;
    return nullptr;
}

void set_button(PadState& p, const std::string& n, bool on) {
    if (n == "lt") { p.lt = on ? 1.0f : 0.0f; return; }
    if (n == "rt") { p.rt = on ? 1.0f : 0.0f; return; }
    if (bool* b = button(p, n)) *b = on;
    else LOG_WARN("script: unknown button '%s'", n.c_str());
}

float num(const Cmd& c, size_t i, float def) { return i < c.args.size() ? (float)atof(c.args[i].c_str()) : def; }

}  // namespace

bool load(const std::string& path, const std::string& shot_dir) {
    std::ifstream in(path);
    if (!in) {
        LOG_ERR("script: cannot open %s", path.c_str());
        return false;
    }
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        n++;
        size_t h = line.find('#');
        if (h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        Cmd c;
        c.line = n;
        if (!(ss >> c.op)) continue;
        if (c.op == "log") {
            std::string rest;
            std::getline(ss, rest);
            c.args.push_back(rest);
        } else {
            std::string a;
            while (ss >> a) c.args.push_back(a);
        }
        g_cmds.push_back(c);
    }
    g_shot_dir = shot_dir.empty() ? "." : shot_dir;
    g_active = !g_cmds.empty();
    LOG_INFO("script: %zu commands from %s", g_cmds.size(), path.c_str());
    return true;
}

bool active() { return g_active; }

PadState update(double now) {
    if (!g_active) return {};
    for (int guard = 0; guard < 64; guard++) {
        if (g_pc >= g_cmds.size()) {
            g_active = false;
            LOG_INFO("script: finished");
            return g_pad;
        }
        const Cmd& c = g_cmds[g_pc];
        if (!g_started) {
            g_started = true;
            g_frame = g_pad;
            g_until = now;
            const std::string& op = c.op;
            if (op == "wait") {
                g_until = now + num(c, 0, 1);
            } else if (op == "press") {
                g_until = now + num(c, 1, 0.12f);
                set_button(g_frame, c.args.empty() ? "a" : c.args[0], true);
            } else if (op == "hold") {
                g_until = now + num(c, 1, 0.5f);
                set_button(g_frame, c.args.empty() ? "a" : c.args[0], true);
            } else if (op == "down" || op == "up") {
                if (!c.args.empty()) set_button(g_pad, c.args[0], op == "down");
            } else if (op == "lstick" || op == "rstick") {
                float x = num(c, 0, 0), y = num(c, 1, 0);
                g_until = now + num(c, 2, 0.5f);
                if (op == "lstick") { g_frame.lx = x; g_frame.ly = y; }
                else { g_frame.rx = x; g_frame.ry = y; }
            } else if (op == "lhold") {  // left stick from here on
                g_pad.lx = num(c, 0, 0);
                g_pad.ly = num(c, 1, 0);
                g_frame = g_pad;
            } else if (op == "path") {
                g_path.clear();
                for (size_t i = 0; i + 1 < c.args.size(); i++) {
                    float x = 0, y = 0;
                    if (sscanf(c.args[i].c_str(), "%f,%f", &x, &y) == 2) g_path.push_back({x, y});
                }
                g_path_t0 = now;
                g_path_len = c.args.empty() ? 0.2 : atof(c.args.back().c_str());
                g_until = now + g_path_len;
            } else if (op == "point") {
                if (!c.args.empty() && c.args[0] == "off") g_pad.pointer = false;
                else { g_pad.pointer = true; g_pad.px = num(c, 0, 0); g_pad.py = num(c, 1, 0); }
                g_frame = g_pad;
            } else if (op == "shot") {
                render::request_screenshot(g_shot_dir + "/" + (c.args.empty() ? "shot" : c.args[0]) + ".png");
            } else if (op == "fpscap") {  // change the FPS cap as the settings menu would
                config::s.fps_cap = c.args.empty() ? 0 : atoi(c.args[0].c_str());
                LOG_INFO("script: fps cap %d", config::s.fps_cap);
            } else if (op == "menu") {  // open / close the settings menu
                overlay::toggle();
            } else if (op == "capture") {
                render::request_capture(g_shot_dir);
            } else if (op == "log") {
                LOG_INFO("script:%s step %llu", c.args.empty() ? "" : c.args[0].c_str(), (unsigned long long)sim_step());
            } else if (op == "repeat") {
                g_loops.push_back({g_pc + 1, (int)num(c, 0, 1)});
            } else if (op == "end") {
                if (!g_loops.empty()) {
                    if (--g_loops.back().second > 0) {
                        g_pc = g_loops.back().first;
                        g_started = false;
                        continue;
                    }
                    g_loops.pop_back();
                }
            } else if (op == "dump") {
                g_dump_request = 1;
                g_irq_pending = 1;
            } else if (op == "quit") {
                LOG_INFO("script: quit");
                config::save();
                render::wait_screenshots();
                begin_exit();
                render::stop();
                finish_exit();
            } else {
                LOG_WARN("script: line %d: unknown command '%s'", c.line, op.c_str());
            }
        }
        if (now < g_until) {
            PadState p = g_frame;
            if (c.op == "path" && g_path.size() >= 2) {
                double t = (now - g_path_t0) / std::max(1e-3, g_path_len) * (double)(g_path.size() - 1);
                size_t i = std::min((size_t)t, g_path.size() - 2);
                float f = (float)std::min(1.0, t - (double)i);
                p.rx = g_path[i].first + (g_path[i + 1].first - g_path[i].first) * f;
                p.ry = g_path[i].second + (g_path[i + 1].second - g_path[i].second) * f;
            }
            return p;
        }
        // Command finished; a press leaves a short gap so the release registers.
        if (c.op == "press" && g_phase == 0) {
            g_phase = 1;
            g_frame = g_pad;
            g_until += 0.25;
            continue;
        }
        g_phase = 0;
        g_pc++;
        g_started = false;
    }
    return g_pad;
}

}  // namespace input_script
