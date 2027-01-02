#include "overlay.h"

#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "config.h"
#include "log.h"

namespace render {
void apply_settings();  // render_gl.cpp
}
namespace audio {
void apply_settings();  // audio_sdl.cpp
}

namespace overlay {

namespace {

SDL_Window* g_window = nullptr;
bool g_open = false;
bool g_ready = false;
uint64_t g_hint_until = 0;
int g_custom_w = 0, g_custom_h = 0;

struct Res {
    int w, h;
};
const Res kResolutions[] = {{1280, 720}, {1366, 768}, {1600, 900}, {1920, 1080},
                            {2560, 1440}, {3440, 1440}, {3840, 2160}, {1024, 768}};

void changed() {
    config::save();
    render::apply_settings();
    audio::apply_settings();
}

// The menu is drawn on the render thread; window changes are made on the
// main thread (pump(), from the event loop).
std::atomic<bool> g_window_dirty{false};
// ImGui is fed events on the main thread and drawn on the render thread.
std::mutex g_mutex;

void apply_window() { g_window_dirty = true; }

bool checkbox(const char* label, bool* v, const char* help = nullptr) {
    bool c = ImGui::Checkbox(label, v);
    if (help && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", help);
    if (c) changed();
    return c;
}

void tab_display() {
    auto& s = config::s;
    ImGui::SeparatorText("Window");
    char cur[64];
    snprintf(cur, sizeof(cur), "%d x %d", s.window_width, s.window_height);
    if (ImGui::BeginCombo("Resolution", cur)) {
        for (const Res& r : kResolutions) {
            char l[32];
            snprintf(l, sizeof(l), "%d x %d", r.w, r.h);
            if (ImGui::Selectable(l, r.w == s.window_width && r.h == s.window_height)) {
                s.window_width = r.w;
                s.window_height = r.h;
                apply_window();
                changed();
            }
        }
        ImGui::EndCombo();
    }
    if (!g_custom_w) { g_custom_w = s.window_width; g_custom_h = s.window_height; }
    ImGui::SetNextItemWidth(90);
    ImGui::InputInt("##cw", &g_custom_w, 0);
    ImGui::SameLine();
    ImGui::TextUnformatted("x");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    ImGui::InputInt("##ch", &g_custom_h, 0);
    ImGui::SameLine();
    if (ImGui::Button("Apply custom size")) {
        s.window_width = g_custom_w;
        s.window_height = g_custom_h;
        apply_window();
        changed();
    }
    if (checkbox("Fullscreen (F11)", &s.fullscreen)) apply_window();

    ImGui::SeparatorText("Frame rate");
    checkbox("VSync", &s.vsync, "Synchronize presentation with the display refresh.");
    bool limited = s.fps_cap > 0;
    if (ImGui::Checkbox("Limit FPS", &limited)) {
        s.fps_cap = limited ? 60 : 0;
        changed();
    }
    if (limited) {
        ImGui::SetNextItemWidth(120);
        if (ImGui::InputInt("FPS cap", &s.fps_cap, 1, 10)) {
            if (s.fps_cap < 1) s.fps_cap = 1;
            changed();
        }
        ImGui::SameLine();
        for (int v : {30, 60, 120, 144, 180, 240}) {
            char l[8];
            snprintf(l, sizeof(l), "%d", v);
            if (ImGui::SmallButton(l)) { s.fps_cap = v; changed(); }
            ImGui::SameLine();
        }
        ImGui::NewLine();
    }
    checkbox("Unlock gameplay frame rate", &s.unlock_framerate,
             "Skating normally renders at 30 fps (one frame per two 60 Hz simulation\n"
             "steps). Unlocked, every simulation step is rendered and blended frames\n"
             "are added up to the FPS cap (max 240) as far as your GPU has room.\n"
             "The game speed is the same at every cap.\n"
             "Menus, movies and the intro always stay at their native 60 fps.");
    ImGui::TextDisabled(s.unlock_framerate ? "Gameplay runs up to the cap; menus stay at 60."
                                           : "Native pacing: menus 60 fps, gameplay 30 fps.");

    ImGui::SeparatorText("Aspect ratio");
    const char* aspects[] = {"16:9 (widescreen)", "4:3", "Stretch to window"};
    if (ImGui::Combo("Aspect", &s.aspect, aspects, 3)) changed();
}

void tab_graphics() {
    auto& s = config::s;
    ImGui::SeparatorText("Resolution");
    char cur[48];
    snprintf(cur, sizeof(cur), "%dx (%d x %d)", s.render_scale, 640 * s.render_scale, 528 * s.render_scale);
    if (ImGui::BeginCombo("Internal resolution", cur)) {
        for (int k = 1; k <= 8; k++) {
            char l[48];
            snprintf(l, sizeof(l), "%dx (%d x %d)%s", k, 640 * k, 528 * k, k == 1 ? " native" : "");
            if (ImGui::Selectable(l, k == s.render_scale)) { s.render_scale = k; changed(); }
        }
        ImGui::EndCombo();
    }
    ImGui::SeparatorText("Anti-aliasing");
    const int msaa_vals[] = {1, 2, 4, 8};
    const char* msaa_names[] = {"Off", "2x MSAA", "4x MSAA", "8x MSAA"};
    int mi = s.msaa == 8 ? 3 : s.msaa == 4 ? 2 : s.msaa == 2 ? 1 : 0;
    if (ImGui::Combo("MSAA", &mi, msaa_names, 4)) { s.msaa = msaa_vals[mi]; changed(); }
    checkbox("Post-process anti-aliasing (FXAA)", &s.fxaa, "Smooths remaining edges in the final image.");
    ImGui::SeparatorText("Textures");
    const int af_vals[] = {1, 2, 4, 8, 16};
    const char* af_names[] = {"Off", "2x", "4x", "8x", "16x"};
    int ai = 0;
    for (int i = 0; i < 5; i++) if (af_vals[i] == s.anisotropy) ai = i;
    if (ImGui::Combo("Anisotropic filtering", &ai, af_names, 5)) { s.anisotropy = af_vals[ai]; changed(); }
    checkbox("Smooth screen effects", &s.bilinear_copies, "Bilinear filtering for render-to-texture effects.");
}

void tab_postfx() {
    auto& s = config::s;
    ImGui::TextWrapped("The game's own post-processing passes. Turning a pass off removes it from every scene.");
    ImGui::Spacing();
    checkbox("Bloom", &s.pp_bloom);
    checkbox("Depth of field", &s.pp_depth_of_field);
    checkbox("Color grading / film look", &s.pp_color_grading);
    checkbox("Vignette", &s.pp_vignette);
    checkbox("Wipeout (bail) blur", &s.pp_wipeout_effect);
    checkbox("Skater shadow", &s.pp_skater_shadow);
}

void tab_audio() {
    auto& s = config::s;
    if (ImGui::SliderInt("Master volume", &s.master_volume, 0, 100, "%d%%")) changed();
    checkbox("Mute when the window is not focused", &s.mute_unfocused);
}

void row(const char* a, const char* b) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted(a);
    ImGui::TableSetColumnIndex(1);
    ImGui::TextUnformatted(b);
}

void tab_controls() {
    auto& s = config::s;
    const char* schemes[] = {"Skate 3 (controller, Flick-It)", "Wii Remote motion emulation"};
    if (ImGui::Combo("Control scheme", &s.control_scheme, schemes, 2)) changed();
    const char* prompt_modes[] = {"Auto (controller icons when a gamepad is connected)", "Wii", "Controller"};
    if (ImGui::Combo("Button prompts", &s.button_prompts, prompt_modes, 3)) changed();
    checkbox("Keyboard & mouse", &s.keyboard_mouse, "Keyboard and mouse act as an Xbox controller.");
    if (ImGui::SliderFloat("Stick deadzone", &s.stick_deadzone, 0.0f, 0.5f, "%.2f")) changed();
    if (ImGui::SliderFloat("Flick strength", &s.flick_sensitivity, 0.5f, 2.0f, "%.2f")) changed();
    if (ImGui::SliderFloat("Mouse sensitivity", &s.mouse_sensitivity, 0.2f, 4.0f, "%.2f")) changed();
    checkbox("Invert flick stick vertically", &s.invert_flick_y);
    checkbox("Late flips (restart to apply)", &s.late_flips,
             "Flick a kickflip, heelflip or pop shove-it while already in the air.\n"
             "The game scores these and lists them in its trick book, but was\n"
             "released without a way to do them.");
    checkbox("Original trick pauses", &s.landing_trick_delay,
             "The original game waits for many animations to end before it reacts: after\n"
             "landings and slides, while braking, pushing or turning around, and for\n"
             "several seconds after a fall.\n"
             "Off: every action starts right away. (Takes full effect after a restart.)");
    const char* falls[] = {"Original (forgiving)", "Realistic", "Hard"};
    if (ImGui::Combo("Falling", &s.falling, falls, 3)) changed();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("How hard a hit or how bad a landing makes the skater fall. Realistic and\nHard also make you fall when the board touches something while it is still\nflipping (that part changes after a restart).");
    checkbox("Rumble", &s.rumble);
    const char* chords[] = {"RB + Start", "Back + Start", "Keyboard only (Esc)"};
    if (ImGui::Combo("Open this menu", &s.menu_chord, chords, 3)) changed();

    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    ImGui::Text("Controller: %s", n > 0 ? SDL_GetGamepadNameForID(ids[0]) : "none connected");
    SDL_free(ids);

    ImGui::SeparatorText("Layout (Skate 3 scheme)");
    if (ImGui::BeginTable("layout", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("Controller");
        ImGui::TableSetupColumn("Action");
        ImGui::TableHeadersRow();
        row("Left stick", "Steer / spin in the air");
        row("Right stick", "Flick-It tricks; light up/down = manual");
        row("A / X", "Push");
        row("B", "Brake (menus: back)");
        row("LT / RT", "Grab");
        row("LB / RB", "Session marker (Wii 1 / 2)");
        row("D-pad", "Trick sets / gestures / menus");
        row("Start / Back", "Pause / map");
        ImGui::EndTable();
    }
    ImGui::SeparatorText("Flick-It");
    ImGui::TextWrapped(
        "Pull down to set up (pull up for nollies), then flick: up = ollie, up-left = kickflip, "
        "up-right = heelflip. Rolling around the edge adds shove-it spin: a quarter roll = pop shove-it, "
        "half = 360 shove-it; finishing on a diagonal adds the flip (varials, hardflip, inward heel), "
        "a full roll gives 360 flips and laser flips.");
    ImGui::SeparatorText("Keyboard");
    ImGui::TextWrapped(
        "WASD = left stick, mouse or IJKL = right stick, Space/C/E/F = A/B/X/Y, LMB/RMB = RT/LT, "
        "Q/R = LB/RB, Tab/Enter = Back/Start, arrows = D-pad, H = Home.");
}

// The game's colors: the orange of the Skate It logo on warm black. White text
// stays readable on the darker orange of filled controls.
void skate_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    auto rgb = [](uint32_t c, float a = 1.0f) {
        return ImVec4((float)(c >> 16 & 255) / 255.0f, (float)(c >> 8 & 255) / 255.0f, (float)(c & 255) / 255.0f, a);
    };
    constexpr uint32_t kOrange = 0xF06828, kFill = 0xC24E16, kFillHover = 0xD85C1E, kDark = 0x141110, kFrame = 0x2B2422,
                       kFrameHover = 0x3D302A, kLine = 0x4A3A32;
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = rgb(0xF6F1EC);
    c[ImGuiCol_TextDisabled] = rgb(0xA3968D);
    c[ImGuiCol_WindowBg] = rgb(kDark);
    c[ImGuiCol_PopupBg] = rgb(0x1C1816, 0.98f);
    c[ImGuiCol_Border] = rgb(kLine);
    c[ImGuiCol_FrameBg] = rgb(kFrame);
    c[ImGuiCol_FrameBgHovered] = rgb(kFrameHover);
    c[ImGuiCol_FrameBgActive] = rgb(0x54402F);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = rgb(kFill);
    c[ImGuiCol_TitleBgActive] = rgb(kFill);
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = rgb(kOrange);
    c[ImGuiCol_SliderGrabActive] = rgb(0xFF8A4C);
    c[ImGuiCol_PlotHistogram] = rgb(kFill);  // progress bar
    c[ImGuiCol_Button] = rgb(kFrameHover);
    c[ImGuiCol_ButtonHovered] = rgb(kFillHover);
    c[ImGuiCol_ButtonActive] = rgb(kFill);
    c[ImGuiCol_Header] = rgb(kFill);
    c[ImGuiCol_HeaderHovered] = rgb(kFillHover);
    c[ImGuiCol_HeaderActive] = rgb(kFill);
    c[ImGuiCol_Separator] = rgb(kOrange, 0.55f);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = rgb(kOrange);
    c[ImGuiCol_ResizeGrip] = rgb(kOrange, 0.35f);
    c[ImGuiCol_ResizeGripHovered] = c[ImGuiCol_ResizeGripActive] = rgb(kOrange);
    c[ImGuiCol_ScrollbarBg] = rgb(kDark, 0.0f);
    c[ImGuiCol_ScrollbarGrab] = rgb(kLine);
    c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ScrollbarGrabActive] = rgb(kFillHover);
    c[ImGuiCol_TextSelectedBg] = rgb(kOrange, 0.45f);
    c[ImGuiCol_Tab] = rgb(kFrame);
    c[ImGuiCol_TabHovered] = rgb(kFillHover);
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = rgb(kFill);
    c[ImGuiCol_TabDimmed] = rgb(kFrame);
    c[ImGuiCol_TabSelectedOverline] = c[ImGuiCol_TabDimmedSelectedOverline] = rgb(kOrange);
    c[ImGuiCol_NavCursor] = rgb(0xFFB48A);  // keyboard / controller focus
    st.WindowRounding = 3;
    st.FrameRounding = st.TabRounding = st.GrabRounding = st.PopupRounding = 2;
    st.WindowBorderSize = st.FrameBorderSize = 1;
    st.SeparatorTextBorderSize = 2;
}

}  // namespace

void init(SDL_Window* window, void* gl_context) {
    g_window = window;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    // The system cursor is managed by host_input (hidden over the game, which
    // draws its own); ImGui would otherwise show it on every frame it renders.
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    skate_style();
    ImGuiStyle& st = ImGui::GetStyle();
    st.ScaleAllSizes(1.25f);
    io.FontGlobalScale = 1.25f;
    ImGui_ImplSDL3_InitForOpenGL(window, gl_context);
    ImGui_ImplOpenGL3_Init("#version 330");
    g_ready = true;
    g_hint_until = SDL_GetTicks() + 6000;
}

void shutdown() {
    if (!g_ready) return;
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    g_ready = false;
}

void pump() {
    if (!g_window_dirty.exchange(false)) return;
    auto& s = config::s;
    SDL_SetWindowFullscreen(g_window, s.fullscreen);
    if (!s.fullscreen) SDL_SetWindowSize(g_window, s.window_width, s.window_height);
}

bool process_event(const SDL_Event& e) {
    if (!g_ready) return false;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        ImGui_ImplSDL3_ProcessEvent(&e);
    }
    if (!g_open) return false;
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_INPUT:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_MOUSE_MOTION:
        return !(e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE);
    default: return false;
    }
}

bool is_open() { return g_open; }
bool is_visible() { return g_ready && (g_open || SDL_GetTicks() < g_hint_until); }

void toggle() {
    g_open = !g_open;
    g_hint_until = 0;
    LOG_DBG("overlay %s", g_open ? "open" : "closed");
}

void render() {
    if (!g_ready) return;
    bool hint = SDL_GetTicks() < g_hint_until;
    if (!g_open && !hint) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (g_open) {
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(760, 620), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowBgAlpha(0.94f);
        if (ImGui::Begin("Skate It Recomp Settings", nullptr, ImGuiWindowFlags_NoCollapse)) {
            if (ImGui::BeginTabBar("tabs")) {
                if (ImGui::BeginTabItem("Display")) { tab_display(); ImGui::EndTabItem(); }
                if (ImGui::BeginTabItem("Graphics")) { tab_graphics(); ImGui::EndTabItem(); }
                if (ImGui::BeginTabItem("Post-processing")) { tab_postfx(); ImGui::EndTabItem(); }
                if (ImGui::BeginTabItem("Audio")) { tab_audio(); ImGui::EndTabItem(); }
                if (ImGui::BeginTabItem("Controls")) { tab_controls(); ImGui::EndTabItem(); }
                ImGui::EndTabBar();
            }
            ImGui::Separator();
            if (ImGui::Button("Resume")) g_open = false;
            ImGui::SameLine();
            if (ImGui::Button("Reset to defaults")) {
                config::s = config::Settings{};
                apply_window();
                changed();
            }
            ImGui::SameLine();
            if (ImGui::Button("Quit game")) {
                SDL_Event q{};
                q.type = SDL_EVENT_QUIT;
                SDL_PushEvent(&q);
            }
            ImGui::SameLine();
            ImGui::TextDisabled("Saved to %s", config::path.c_str());
        }
        ImGui::End();
    } else {
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + 16, vp->Pos.y + 16));
        ImGui::SetNextWindowBgAlpha(0.6f);
        ImGui::Begin("##hint", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::TextUnformatted("Press Esc (or RB + Start) for settings");
        ImGui::End();
    }
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

}  // namespace overlay
