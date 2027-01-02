#include "game_setup.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "config.h"
#include "game_module.h"
#include "gx/gl.h"
#include "gx/render.h"
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "log.h"
#include "overlay.h"

namespace fs = std::filesystem;

namespace app_icon {
void set_metadata();
void apply(SDL_Window* window);
}

namespace game_setup {
namespace {

std::string g_base;     // folder of this program
std::string g_payload;  // folder of the setup tools

std::string slurp_line(const std::string& path) {
    std::ifstream in(path);
    std::string line;
    std::getline(in, line);
    return line;
}

std::string module_path() { return fs::absolute("build/skateit.module").string(); }

bool built() {
    std::error_code ec;
    std::string id = slurp_line(g_payload + "/build-id.txt");
    return !id.empty() && slurp_line("build/version.txt") == id && fs::exists(module_path(), ec) &&
           fs::exists("game/RVSP69/sys/main.dol", ec);
}

// Runs the setup step. `piped`: its output can be read from the process.
SDL_Process* run_setup(const std::string& game, bool piped) {
#ifdef _WIN32
    std::string python = g_payload + "/python/pythonw.exe";  // (no console window)
#else
    std::string python = g_payload + "/python/bin/python3";
#endif
    std::string script = g_payload + "/tools/setup_game.py", data = fs::current_path().string();
    std::vector<const char*> args = {python.c_str(), "-I", "-B", "-X", "utf8", "-u", script.c_str(), "--watch-input", "--data", data.c_str()};
    if (!game.empty()) {
        args.push_back("--game");
        args.push_back(game.c_str());
    }
    args.push_back(nullptr);
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)args.data());
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);  // closes with this program
    SDL_SetNumberProperty(p, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, piped ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_INHERITED);
    if (piped) SDL_SetBooleanProperty(p, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* proc = SDL_CreateProcessWithProperties(p);
    SDL_DestroyProperties(p);
    return proc;
}

// --------------------------------------------------------------- setup window

std::mutex g_pick_mutex;  // file dialogs may answer from another thread
std::string g_picked;

void SDLCALL on_picked(void*, const char* const* files, int) {
    std::lock_guard<std::mutex> lk(g_pick_mutex);
    if (files && files[0]) g_picked = files[0];
}

struct Setup {
    SDL_Process* proc = nullptr;
    std::string buffer, text, error;
    std::vector<std::string> lines;
    float value = 0;
    bool done = false;

    void begin(const std::string& game) {
        *this = Setup{};
        text = "Starting";
        proc = run_setup(game, true);
        if (!proc) error = std::string("The setup can't start: ") + SDL_GetError();
    }
    void line(const std::string& l) {
        LOG_INFO("setup: %s", l.c_str());
        float v;
        int at = 0;
        if (sscanf(l.c_str(), "progress %f %n", &v, &at) == 1 && at) {
            value = v;
            text = l.substr((size_t)at);
        } else if (l.rfind("wrong-input game ", 0) == 0) {
            error = l.substr(17);
        } else if (!l.empty()) {
            lines.push_back(l);
        }
    }
    void poll() {
        if (!proc) return;
        SDL_IOStream* out = SDL_GetProcessOutput(proc);
        int code = 0;
        bool ended = SDL_WaitProcess(proc, false, &code);
        char b[4096];
        while (size_t n = SDL_ReadIO(out, b, sizeof(b))) buffer.append(b, n);
        for (size_t e; (e = buffer.find('\n')) != std::string::npos; buffer.erase(0, e + 1)) {
            std::string l = buffer.substr(0, e);
            if (!l.empty() && l.back() == '\r') l.pop_back();
            line(l);
        }
        if (!ended) return;
        SDL_DestroyProcess(proc);
        proc = nullptr;
        done = code == 0;
        if (done || !error.empty()) return;
        for (size_t i = lines.size() > 6 ? lines.size() - 6 : 0; i < lines.size(); i++) error += lines[i] + "\n";
        if (error.empty()) error = "The setup stopped with code " + std::to_string(code) + ".";
    }
    void cancel() {
        if (!proc) return;
        SDL_CloseIO(SDL_GetProcessInput(proc));
        for (int i = 0; i < 100 && !SDL_WaitProcess(proc, false, nullptr); i++) SDL_Delay(50);
        SDL_KillProcess(proc, true);  // (only if it hangs)
        SDL_DestroyProcess(proc);
        proc = nullptr;
    }
};

// Asks for the disc and shows the progress. False when the player closed it.
bool setup_window(std::string game) {
    app_icon::set_metadata();
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERR("setup: %s", SDL_GetError());
        return false;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window* w = SDL_CreateWindow("Skate It Recomp", 760, 380, SDL_WINDOW_OPENGL);
    SDL_GLContext gl = w ? SDL_GL_CreateContext(w) : nullptr;
    if (!gl) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Skate It Recomp", "This PC needs a graphics driver with OpenGL 3.3.", w);
        return false;
    }
    app_icon::apply(w);
    SDL_GL_SetSwapInterval(1);
    overlay::init(w, gl);
    ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    auto clear_color = (PFNGLCLEARCOLORPROC)SDL_GL_GetProcAddress("glClearColor");
    auto clear = (PFNGLCLEARPROC)SDL_GL_GetProcAddress("glClear");

    Setup setup;
    std::error_code ec;
    if (!game.empty() || fs::exists("game/RVSP69/sys/main.dol", ec)) setup.begin(game);  // e.g. after an update
    bool open = true;
    while (open && !setup.done) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) open = false;
            if (e.type == SDL_EVENT_DROP_FILE && !setup.proc) setup.begin(e.drop.data);
        }
        {
            std::lock_guard<std::mutex> lk(g_pick_mutex);
            if (!g_picked.empty() && !setup.proc) setup.begin(g_picked);
            g_picked.clear();
        }
        setup.poll();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {28, 24});
        ImGui::Begin("setup", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PopStyleVar();
        ImGui::SeparatorText("Skate It Recomp");
        ImGui::Spacing();
        if (setup.proc) {
            ImGui::TextWrapped("Building the game from your disc. This is only needed once and takes a few minutes.");
            ImGui::Spacing();
            ImGui::ProgressBar(setup.value, {-1, 0});
            ImGui::TextUnformatted(setup.text.c_str());
            ImGui::Spacing();
            if (ImGui::Button("Cancel")) setup.cancel();
        } else {
            if (!setup.error.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.62f, 0.45f, 1.0f));
                ImGui::TextWrapped("%s", setup.error.c_str());
                ImGui::PopStyleColor();
                ImGui::Spacing();
            }
            ImGui::TextWrapped(
                "Choose your own copy of Skate It for the Wii. It has to be the PAL release (RVSP69), as a disc image "
                "(ISO, RVZ, WIA, WBFS, CISO or GCZ) or an extracted folder. You can also drop it onto this window.");
            ImGui::Spacing();
            ImGui::TextWrapped("The setup takes a few minutes and about 4 GB of space.");
            ImGui::Spacing();
            static const SDL_DialogFileFilter kFilters[] = {{"Wii disc images", "iso;rvz;wia;wbfs;ciso;gcz"}, {"All files", "*"}};
            if (ImGui::Button("Choose disc image")) SDL_ShowOpenFileDialog(on_picked, nullptr, w, kFilters, 2, nullptr, false);
            ImGui::SameLine();
            if (ImGui::Button("Choose folder")) SDL_ShowOpenFolderDialog(on_picked, nullptr, w, nullptr, false);
        }
        ImGui::End();
        ImGui::Render();
        clear_color(0.08f, 0.07f, 0.06f, 1);
        clear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(w);
        SDL_Delay(10);
    }
    setup.cancel();
    overlay::shutdown();
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(w);
    return setup.done;
}

void redirect_log() {
    std::error_code ec;
    fs::create_directories("logs", ec);
    fs::rename("logs/skateit.log", "logs/skateit.prev.log", ec);
    if (freopen("logs/skateit.log", "w", stderr)) setvbuf(stderr, nullptr, _IONBF, 0);
}

}  // namespace

int start(int& argc, char** argv) {
    std::string data, game;
    bool prepare = false;
    int n = 1;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto value = [&](const char* name, std::string& out) {
            std::string eq = std::string(name) + "=";
            if (a == name && i + 1 < argc) out = argv[++i];
            else if (a.rfind(eq, 0) == 0) out = a.substr(eq.size());
            else return false;
            return true;
        };
        if (value("--data", data) || value("--game", game)) continue;
        if (a == "--prepare") prepare = true;
        else argv[n++] = argv[i];
    }
    argc = n;

    if (const char* b = SDL_GetBasePath()) g_base = b;
    std::error_code ec;
    for (const char* p : {"setup", "../lib/skateit-recomp"})
        if (fs::exists(g_base + p + "/build-id.txt", ec)) g_payload = fs::canonical(g_base + p, ec).string();
    if (g_payload.empty()) {
        fprintf(stderr, "The setup files next to the program are missing. Please unpack the whole download.\n");
        return 1;
    }
    if (!game.empty()) game = fs::absolute(game).string();
    const char* env = SDL_getenv("RECOMPLAUNCHER_DATA");
    if (data.empty() && env) data = env;
    if (data.empty()) {
#ifdef _WIN32
        data = g_base + "data";
#else
        if (char* p = SDL_GetPrefPath("", "skateit-recomp")) {
            data = p;
            SDL_free(p);
        }
#endif
    }
    fs::create_directories(data, ec);
    fs::current_path(data, ec);
    if (ec) {
        fprintf(stderr, "Can't use the data folder %s: %s\n", data.c_str(), ec.message().c_str());
        return 1;
    }
    if (prepare) {
        SDL_Process* p = run_setup(game, false);
        int code = 1;
        if (!p) fprintf(stderr, "The setup can't start: %s\n", SDL_GetError());
        else SDL_WaitProcess(p, true, &code);
        return code;
    }

    redirect_log();
    fs::create_directories("cache", ec);
    render::g_shader_cache = "cache/shaders.cache";
    if (!built() && (!setup_window(game) || !built())) return 0;
    std::string path = module_path();
    SDL_SharedObject* module = SDL_LoadObject(path.c_str());
    auto entry = module ? (GameModuleEntry)SDL_LoadFunction(module, "skateit_game_module") : nullptr;
    if (!entry) {
        LOG_ERR("The game module can't be loaded: %s", SDL_GetError());
        fs::remove("build/version.txt", ec);  // built again on the next start
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Skate It Recomp",
                                 "The game that was built from your disc can't be loaded. Start the program again to rebuild it.", nullptr);
        return 1;
    }
    link_game_module(entry);
    return -1;
}

}  // namespace game_setup
