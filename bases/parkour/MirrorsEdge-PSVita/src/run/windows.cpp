#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#define NOMINMAX
#include <windows.h>
#include <GL/gl.h>

#include "frame.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace {
using namespace run;
bool keys[256]{}, active = false, looking = false, paused = false;
bool jumpPressed = false, restart = false, retry = false;
float mouseX = 0, mouseY = 0;
std::vector<std::unique_ptr<unsigned char[]>> blocks;

void* allocate(size_t n) {
    blocks.push_back(std::make_unique<unsigned char[]>(n));
    return blocks.back().get();
}

void look(HWND window, bool on) {
    if (on == looking) return;
    looking = on;
    if (on) {
        RECT rect;
        GetClientRect(window, &rect);
        MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&rect), 2);
        ClipCursor(&rect);
    } else {
        ClipCursor(nullptr);
    }
    ShowCursor(!on);
}

LRESULT CALLBACK events(HWND window, UINT msg, WPARAM key, LPARAM param) {
    switch (msg) {
    case WM_CLOSE: PostQuitMessage(0); return 0;
    case WM_SETFOCUS: active = true; break;
    case WM_KILLFOCUS:
        active = false;
        look(window, false);
        std::fill_n(keys, 256, false);
        mouseX = mouseY = 0;
        jumpPressed = false;
        break;
    case WM_LBUTTONDOWN: if (active) look(window, true); return 0;
    case WM_KEYDOWN:
        if (key >= 256) break;
        if (!keys[key]) {
            if (key == VK_ESCAPE) PostQuitMessage(0);
            if (key == VK_SPACE) jumpPressed = true;
            if (key == 'R') restart = true;
            if (key == 'T') retry = true;
            if (key == 'P') paused = !paused;
            if (key == VK_TAB) look(window, !looking);
        }
        keys[key] = true;
        return 0;
    case WM_KEYUP: if (key < 256) keys[key] = false; return 0;
    case WM_INPUT:
        if (looking && active && !paused) {
            RAWINPUT raw;
            UINT bytes = sizeof(raw);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(param), RID_INPUT, &raw, &bytes,
                                sizeof(RAWINPUTHEADER)) == bytes && raw.header.dwType == RIM_TYPEMOUSE) {
                mouseX += raw.data.mouse.lLastX * 0.0022f;
                mouseY -= raw.data.mouse.lLastY * 0.0022f;
            }
        }
        break;
    }
    return DefWindowProc(window, msg, key, param);
}

Input poll() {
    Input in;
    in.forward = float((keys['W'] || keys['Z']) - keys['S']);
    in.side = float(keys['D'] - (keys['A'] || keys['Q']));
    in.turn = (keys[VK_RIGHT] - keys[VK_LEFT]) * 2.65f + mouseX / tick;
    in.tilt = (keys[VK_UP] - keys[VK_DOWN]) * 1.7f + mouseY / tick;
    in.jump = keys[VK_SPACE] || jumpPressed;
    in.aim = keys[VK_SHIFT];
    in.restart = restart;
    in.retry = retry;
    mouseX = mouseY = 0;
    jumpPressed = restart = retry = false;
    return in;
}

void draw(const Vertex* v, int n) {
    glVertexPointer(3, GL_FLOAT, sizeof(Vertex), &v->pos);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex), &v->u);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex), &v->color);
    glDrawArrays(GL_TRIANGLES, 0, n);
}

void render(HWND window, const World& world, const Frame& frame, const std::vector<GLuint>& ids) {
    RECT r;
    GetClientRect(window, &r);
    float scale = std::min(r.right / 960.f, r.bottom / 544.f);
    int w = int(scale * 960), h = int(scale * 544);
    glViewport((r.right - w) / 2, (r.bottom - h) / 2, w, h);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glLoadMatrixf(Frame::screen);
    draw(frame.sky.data(), int(frame.sky.size()));
    glEnable(GL_DEPTH_TEST);
    glLoadMatrixf(frame.camera);
    draw(frame.props.data(), int(frame.props.size()));
    glEnable(GL_TEXTURE_2D);
    for (size_t i = 0; i < ids.size(); ++i) {
        glBindTexture(GL_TEXTURE_2D, ids[i]);
        const auto& b = world.batches[i];
        draw(b.vertices, b.count);
    }
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_DEPTH_TEST);
    glLoadMatrixf(Frame::screen);
    draw(frame.hud.data(), int(frame.hud.size()));
}

void capture(const char* path, HWND window) {
    RECT r;
    GetClientRect(window, &r);
    std::vector<unsigned char> pixels(r.right * r.bottom * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, r.right, r.bottom, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
    if (FILE* f = std::fopen(path, "wb")) {
        std::fprintf(f, "P6\n%ld %ld\n255\n", r.right, r.bottom);
        for (int i = r.bottom - 1; i >= 0; --i)
            std::fwrite(pixels.data() + i * r.right * 3, 3, r.right, f);
        std::fclose(f);
    }
}
}  // namespace

int main(int argc, char** argv) {
    const bool test = argc == 2 && !std::strcmp(argv[1], "--test");
    const bool probe = argc == 2 && !std::strcmp(argv[1], "--probe");
    char path[MAX_PATH];
    if (!GetModuleFileNameA(nullptr, path, MAX_PATH) || !std::strrchr(path, '\\')) return 1;
    *std::strrchr(path, '\\') = 0;
    if (!SetCurrentDirectoryA(path)) return 1;
    World world;
    if (!world.load("run.mep", allocate)) {
        if (!test && !probe) MessageBoxA(nullptr, "Missing or invalid run.mep beside RoofRun.exe", "Roof Run", MB_ICONERROR);
        return 2;
    }
    if (test) return testCourse(world.terrain) ? 0 : 3;

    SetProcessDPIAware();
    WNDCLASSA wc{};
    wc.style = CS_OWNDC;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.lpfnWndProc = events;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = "RoofRunWindow";
    if (!RegisterClassA(&wc)) return 4;
    RECT rect{0, 0, 960, 544};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    HWND window = CreateWindowA(wc.lpszClassName, "Roof Run | SP00 - Click for mouse / Tab to release",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!window) return 5;
    HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR desc{};
    desc.nSize = sizeof(desc);
    desc.nVersion = 1;
    desc.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    desc.iPixelType = PFD_TYPE_RGBA;
    desc.cColorBits = 32;
    desc.cDepthBits = 24;
    if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &desc), &desc)) return 6;
    HGLRC context = wglCreateContext(dc);
    if (!context || !wglMakeCurrent(dc, context)) return 7;
    RAWINPUTDEVICE mouse{1, 2, 0, window};
    RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    std::vector<GLuint> ids(world.batches.size());
    glGenTextures(int(ids.size()), ids.data());
    for (size_t i = 0; i < ids.size(); ++i) {
        auto& b = world.batches[i];
        glBindTexture(GL_TEXTURE_2D, ids[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, b.width, b.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, b.pixels);
    }
    ShowWindow(window, probe ? SW_SHOWNOACTIVATE : SW_SHOW);
    Player p;
    Frame frame;
    using Clock = std::chrono::steady_clock;
    auto start = Clock::now(), previous = start;
    float debt = 0;
    bool quit = false;
    int frames = 0;
    FILE* log = probe ? std::fopen("roof-probe.log", "w") : nullptr;
    if (log) std::fprintf(log, "OpenGL %s\n", glGetString(GL_RENDERER));
    while (!quit) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) quit = true;
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        auto now = Clock::now();
        if ((active || probe) && !paused)
            debt += std::min(0.1f, std::chrono::duration<float>(now - previous).count());
        previous = now;
        while (debt >= tick) { p.step(world.terrain, poll()); debt -= tick; }
        frame.build(p, false);
        render(window, world, frame, ids);
        if (probe) {
            if (!frames) capture("roof-start.ppm", window);
            if (p.jumps && p.ticks > 0 && p.velocity.z > 0) {
                capture("roof-jump.ppm", window);
                quit = true;
            }
            if (now - start > std::chrono::seconds(12)) quit = true;
            if (log && (frames % 30 == 0 || quit)) {
                std::fprintf(log, "frame=%d ticks=%d pos=%.1f,%.1f,%.1f yaw=%.3f jumps=%d gl=%x\n",
                             frames, p.ticks, p.pos.x, p.pos.y, p.pos.z, p.yaw, p.jumps, glGetError());
                std::fflush(log);
            }
        }
        SwapBuffers(dc);
        ++frames;
        if (!active && !probe) Sleep(40);
        else Sleep(1);
    }
    if (log) std::fclose(log);
    look(window, false);
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
    DestroyWindow(window);
    return probe && !p.jumps ? 8 : 0;
}
