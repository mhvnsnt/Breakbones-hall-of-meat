#include "config.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#include "log.h"

namespace config {

Settings s;
std::string path = "skateit.ini";

namespace {

enum Kind { INT, BOOL, FLOAT };
struct Field {
    const char* section;
    const char* key;
    Kind kind;
    void* ptr;
};

std::vector<Field> fields() {
    return {
        {"display", "window_width", INT, &s.window_width},
        {"display", "window_height", INT, &s.window_height},
        {"display", "fullscreen", BOOL, &s.fullscreen},
        {"display", "vsync", BOOL, &s.vsync},
        {"display", "fps_cap", INT, &s.fps_cap},
        {"display", "unlock_framerate", BOOL, &s.unlock_framerate},
        {"display", "aspect", INT, &s.aspect},
        {"rendering", "render_scale", INT, &s.render_scale},
        {"rendering", "msaa", INT, &s.msaa},
        {"rendering", "fxaa", BOOL, &s.fxaa},
        {"rendering", "anisotropy", INT, &s.anisotropy},
        {"rendering", "bilinear_copies", BOOL, &s.bilinear_copies},
        {"post_processing", "bloom", BOOL, &s.pp_bloom},
        {"post_processing", "depth_of_field", BOOL, &s.pp_depth_of_field},
        {"post_processing", "color_grading", BOOL, &s.pp_color_grading},
        {"post_processing", "vignette", BOOL, &s.pp_vignette},
        {"post_processing", "wipeout_effect", BOOL, &s.pp_wipeout_effect},
        {"post_processing", "skater_shadow", BOOL, &s.pp_skater_shadow},
        {"audio", "master_volume", INT, &s.master_volume},
        {"audio", "mute_unfocused", BOOL, &s.mute_unfocused},
        {"controls", "control_scheme", INT, &s.control_scheme},
        {"controls", "button_prompts", INT, &s.button_prompts},
        {"controls", "keyboard_mouse", BOOL, &s.keyboard_mouse},
        {"controls", "stick_deadzone", FLOAT, &s.stick_deadzone},
        {"controls", "flick_sensitivity", FLOAT, &s.flick_sensitivity},
        {"controls", "mouse_sensitivity", FLOAT, &s.mouse_sensitivity},
        {"controls", "invert_flick_y", BOOL, &s.invert_flick_y},
        {"controls", "landing_trick_delay", BOOL, &s.landing_trick_delay},
        {"controls", "late_flips", BOOL, &s.late_flips},
        {"controls", "falling", INT, &s.falling},
        {"controls", "rumble", BOOL, &s.rumble},
        {"controls", "menu_chord", INT, &s.menu_chord},
    };
}

std::string trim(std::string v) {
    size_t a = v.find_first_not_of(" \t\r"), b = v.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : v.substr(a, b - a + 1);
}

void clamp_all() {
    auto cl = [](int& v, int lo, int hi) { v = v < lo ? lo : v > hi ? hi : v; };
    cl(s.window_width, 320, 16384);
    cl(s.window_height, 240, 16384);
    cl(s.fps_cap, 0, 1000);
    cl(s.button_prompts, 0, 2);
    cl(s.aspect, 0, 2);
    cl(s.render_scale, 1, 8);
    if (s.msaa != 1 && s.msaa != 2 && s.msaa != 4 && s.msaa != 8) s.msaa = 1;
    cl(s.anisotropy, 1, 16);
    cl(s.master_volume, 0, 100);
    cl(s.control_scheme, 0, 1);
    cl(s.menu_chord, 0, 2);
    cl(s.falling, 0, 2);
    if (s.stick_deadzone < 0.0f) s.stick_deadzone = 0.0f;
    if (s.stick_deadzone > 0.9f) s.stick_deadzone = 0.9f;
}

}  // namespace

void load(const std::string& file) {
    path = file;
    std::ifstream in(path);
    if (!in) {
        LOG_INFO("config: %s not found, using defaults", path.c_str());
        save();
        return;
    }
    std::string line, section;
    auto fs = fields();
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[') {
            section = trim(line.substr(1, line.find(']') - 1));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(line.substr(0, eq)), val = trim(line.substr(eq + 1));
        for (auto& f : fs) {
            if (section != f.section || key != f.key) continue;
            switch (f.kind) {
            case INT: *(int*)f.ptr = atoi(val.c_str()); break;
            case BOOL: *(bool*)f.ptr = val == "true" || val == "1" || val == "yes"; break;
            case FLOAT: *(float*)f.ptr = (float)atof(val.c_str()); break;
            }
        }
    }
    clamp_all();
    LOG_INFO("config: loaded %s", path.c_str());
}

void save() {
    clamp_all();
    std::ostringstream o;
    o << "# Skate It recomp settings (also editable in-game with Esc)\n";
    std::string section;
    for (auto& f : fields()) {
        if (section != f.section) {
            section = f.section;
            o << "\n[" << section << "]\n";
        }
        o << f.key << " = ";
        switch (f.kind) {
        case INT: o << *(int*)f.ptr; break;
        case BOOL: o << (*(bool*)f.ptr ? "true" : "false"); break;
        case FLOAT: {
            char b[32];
            snprintf(b, sizeof(b), "%.3f", *(float*)f.ptr);
            o << b;
            break;
        }
        }
        o << "\n";
    }
    std::ofstream out(path);
    if (out) out << o.str();
    else LOG_WARN("config: cannot write %s", path.c_str());
}

}  // namespace config
