// Windowed-only guarantee. Nothing here trusts the ini or the command line:
// the D3D9 present parameters are rewritten in process, the display mode API
// is replaced, and the process ends itself on anything unexpected.
#include "guard.h"
#include <d3d9.h>
#include <map>
#include <string>
#include <vector>

namespace oracle {
namespace {
constexpr UINT kWidth = 640, kHeight = 360;

[[noreturn]] void fatal(const char* why) {
    logf("FATAL %s", why);
    TerminateProcess(GetCurrentProcess(), 95);
    for (;;) Sleep(1000);
}

// Replaces a whole function; there is no path back to the original.
bool replace(const wchar_t* dll, const char* name, const void* mine) {
    HMODULE m = LoadLibraryW(dll);
    auto* at = m ? reinterpret_cast<uint8_t*>(GetProcAddress(m, name)) : nullptr;
    DWORD old;
    if (!at || !VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    const int32_t rel = int32_t(reinterpret_cast<const uint8_t*>(mine) - (at + 5));
    at[0] = 0xe9;
    memcpy(at + 1, &rel, 4);
    VirtualProtect(at, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 5);
    return at[0] == 0xe9 && !memcmp(at + 1, &rel, 4);
}

LONG WINAPI no_mode_2(void*, DWORD) { logf("blocked ChangeDisplaySettings"); return DISP_CHANGE_FAILED; }
LONG WINAPI no_mode_5(const void*, void*, HWND, DWORD, void*) { logf("blocked ChangeDisplaySettingsEx"); return DISP_CHANGE_FAILED; }
LONG WINAPI no_config(UINT32, void*, UINT32, void*, UINT32) { logf("blocked SetDisplayConfig"); return ERROR_ACCESS_DENIED; }
HRESULT WINAPI no_ex(UINT, void** out) { if (out) *out = nullptr; return D3DERR_NOTAVAILABLE; }
HRESULT WINAPI no_factory(const void*, void**) { fatal("DXGI requested; only D3D9 windowed is allowed"); }

void force_window(D3DPRESENT_PARAMETERS* p, const char* where) {
    if (!p) fatal("no present parameters");
    logf("%s asked windowed=%d %ux%u hz=%u", where, p->Windowed, p->BackBufferWidth, p->BackBufferHeight,
         p->FullScreen_RefreshRateInHz);
    p->Windowed = TRUE;
    p->FullScreen_RefreshRateInHz = 0;
    p->PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    if (p->BackBufferWidth > kWidth || p->BackBufferHeight > kHeight || !p->BackBufferWidth)
        fatal("back buffer larger than 640x360");
}

template<class F> F hook_slot(void* object, int slot, F mine) {
    auto* table = *reinterpret_cast<uint32_t**>(object);
    const auto previous = reinterpret_cast<F>(table[slot]);
    if (previous == mine) return nullptr;
    if (!poke(uint32_t(table + slot), reinterpret_cast<void*>(mine)) ||
        table[slot] != uint32_t(mine)) fatal("could not hook D3D9");
    return previous;
}

// A desktop that is not on screen has no display mode for D3D9 to report.
using ModeFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDISPLAYMODE*);
ModeFn real_mode;
HRESULT WINAPI display_mode(IDirect3D9* self, UINT adapter, D3DDISPLAYMODE* m) {
    HRESULT hr = real_mode(self, adapter, m);
    static bool said;
    if (!said) logf("GetAdapterDisplayMode hr=%08lx format=%d %ux%u", hr, FAILED(hr) ? -1 : int(m->Format), FAILED(hr) ? 0 : m->Width, FAILED(hr) ? 0 : m->Height);
    said = true;
    if (FAILED(hr) || m->Format == D3DFMT_UNKNOWN) { *m = {1920, 1080, 60, D3DFMT_X8R8G8B8}; hr = D3D_OK; }
    return hr;
}

char g_shot[1024];
volatile LONG g_want;
// What the game really binds while the frame of a shot is drawn: sRGB decode of
// every named sampler, the constants of the tone mapping pass and its exposure.
struct Sampler { std::string name; int reg, count; bool sampler; };
std::map<void*, std::vector<Sampler>> g_ps;
const std::vector<Sampler>& constants(IDirect3DPixelShader9* ps) {
    auto [it, added] = g_ps.try_emplace(ps);
    if (!added) return it->second;
    UINT n = 0; ps->GetFunction(nullptr, &n);
    std::vector<char> b(n); ps->GetFunction(b.data(), &n);
    for (size_t i = 0; i + 32 < b.size(); i += 4) if (!memcmp(&b[i], "CTAB", 4)) {
        const char* t = &b[i + 4]; const char* end = b.data() + b.size();
        uint32_t h[7]; memcpy(h, t, 28);
        for (uint32_t k = 0; k < h[3] && t + h[4] + 20 * (k + 1) <= end; ++k) {
            uint32_t name; uint16_t r[3]; memcpy(&name, t + h[4] + 20 * k, 4); memcpy(r, t + h[4] + 20 * k + 4, 6);
            if (t + name < end) it->second.push_back({t + name, r[1], r[2], r[0] == 3});
        }
        break;
    }
    return it->second;
}
std::map<std::string, int> g_seen;
void texel(IDirect3DDevice9* d, IDirect3DTexture9* t) {
    IDirect3DSurface9 *s = nullptr, *m = nullptr; D3DSURFACE_DESC q{}; D3DLOCKED_RECT r;
    HRESULT hr = t->GetSurfaceLevel(0, &s);
    if (SUCCEEDED(hr)) { s->GetDesc(&q); hr = d->CreateOffscreenPlainSurface(q.Width, q.Height, q.Format, D3DPOOL_SYSTEMMEM, &m, nullptr); }
    if (SUCCEEDED(hr)) hr = d->GetRenderTargetData(s, m);
    if (SUCCEEDED(hr) && q.Format == D3DFMT_A16B16G16R16 && SUCCEEDED(hr = m->LockRect(&r, nullptr, D3DLOCK_READONLY))) {
        // The pass stores exposure / 64.
        logf("exposure %.4f", *static_cast<const uint16_t*>(r.pBits) / 65535.f * 64); m->UnlockRect();
    } else logf("exposure not read, format %d hr=%08lx", int(q.Format), hr);
    if (s) s->Release(); if (m) m->Release();
}
void inspect(IDirect3DDevice9* d) {
    if (g_want != 1) return;
    IDirect3DPixelShader9* ps = nullptr;
    if (FAILED(d->GetPixelShader(&ps)) || !ps) return;
    const auto& list = constants(ps);
    bool tone = false;
    for (const auto& c : list) tone |= c.name == "SceneInverseHighLights";
    for (const auto& c : list) if (c.sampler) for (int k = 0; k < c.count; ++k) {
        DWORD srgb = 99; const HRESULT hr = d->GetSamplerState(c.reg + k, D3DSAMP_SRGBTEXTURE, &srgb);
        IDirect3DBaseTexture9* t = nullptr; d->GetTexture(c.reg + k, &t); D3DSURFACE_DESC q{};
        if (t && t->GetType() == D3DRTYPE_TEXTURE) static_cast<IDirect3DTexture9*>(t)->GetLevelDesc(0, &q);
        char b[256]; sprintf_s(b, "%s fmt %x srgb %lu hr %lx", c.name.c_str(), unsigned(q.Format), srgb, hr); ++g_seen[b];
        if (tone && c.name == "ExposureTexture" && t) texel(d, static_cast<IDirect3DTexture9*>(t));
        if (t) t->Release();
    } else if (tone) { float f[4]{}; d->GetPixelShaderConstantF(c.reg, f, 1); logf("tone %s %g %g %g %g", c.name.c_str(), f[0], f[1], f[2], f[3]); }
    ps->Release();
}
using DipFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
using DpUpFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DipUpFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
DipFn real_dip; DpUpFn real_dpup; DipUpFn real_dipup;
HRESULT WINAPI dip(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, INT b, UINT m, UINT n, UINT s, UINT c) { inspect(d); return real_dip(d, t, b, m, n, s, c); }
HRESULT WINAPI dpup(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT c, const void* v, UINT s) { inspect(d); return real_dpup(d, t, c, v, s); }
HRESULT WINAPI dipup(IDirect3DDevice9* d, D3DPRIMITIVETYPE t, UINT m, UINT n, UINT c, const void* i, D3DFORMAT f, const void* v, UINT s) { inspect(d); return real_dipup(d, t, m, n, c, i, f, v, s); }
void save(IDirect3DDevice9* d) {
    if (InterlockedCompareExchange(&g_want, 2, 1) != 1) return;
    IDirect3DSurface9 *back = nullptr, *flat = nullptr, *sys = nullptr;
    D3DSURFACE_DESC s{};
    HRESULT hr = d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back);
    if (SUCCEEDED(hr)) hr = back->GetDesc(&s);
    if (SUCCEEDED(hr)) hr = d->CreateRenderTarget(s.Width, s.Height, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &flat, nullptr);
    if (SUCCEEDED(hr)) hr = d->StretchRect(back, nullptr, flat, nullptr, D3DTEXF_NONE);
    if (SUCCEEDED(hr)) hr = d->CreateOffscreenPlainSurface(s.Width, s.Height, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr);
    if (SUCCEEDED(hr)) hr = d->GetRenderTargetData(flat, sys);
    D3DLOCKED_RECT r;
    if (SUCCEEDED(hr) && SUCCEEDED(hr = sys->LockRect(&r, nullptr, D3DLOCK_READONLY))) {
        BITMAPFILEHEADER f{0x4d42, DWORD(54 + s.Width * s.Height * 4), 0, 0, 54};
        BITMAPINFOHEADER i{40, LONG(s.Width), -LONG(s.Height), 1, 32};
        if (FILE* o = fopen(g_shot, "wb")) {
            fwrite(&f, 14, 1, o); fwrite(&i, 40, 1, o);
            for (UINT y = 0; y < s.Height; ++y) fwrite(static_cast<char*>(r.pBits) + y * r.Pitch, 4, s.Width, o);
            fclose(o);
        }
        sys->UnlockRect();
    }
    for (auto* x : {back, flat, sys}) if (x) x->Release();
    for (auto& [k, n] : g_seen) logf("bound %5d %s", n, k.c_str());
    g_seen.clear();
    g_ps.clear();  // a released shader's address can come back
    logf("shot %s %ux%u hr=%08lx", g_shot, s.Width, s.Height, hr);
    InterlockedExchange(&g_want, 0);
}
using PresentFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using SwapPresentFn = HRESULT(WINAPI*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
PresentFn real_present;
SwapPresentFn real_swap_present;
HRESULT WINAPI present(IDirect3DDevice9* d, const RECT* a, const RECT* b, HWND w, const RGNDATA* r) { save(d); return real_present(d, a, b, w, r); }
HRESULT WINAPI swap_present(IDirect3DSwapChain9* c, const RECT* a, const RECT* b, HWND w, const RGNDATA* r, DWORD f) {
    IDirect3DDevice9* d = nullptr;
    if (g_want == 1 && SUCCEEDED(c->GetDevice(&d))) { save(d); d->Release(); }
    return real_swap_present(c, a, b, w, r, f);
}

using CreateDeviceFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using SwapFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**);
CreateDeviceFn real_device;
ResetFn real_reset;
SwapFn real_swap;

HRESULT WINAPI reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p) { force_window(p, "Reset"); return real_reset(d, p); }
HRESULT WINAPI swap_chain(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p, IDirect3DSwapChain9** out) {
    force_window(p, "CreateAdditionalSwapChain");
    return real_swap(d, p, out);
}
HRESULT WINAPI device(IDirect3D9* self, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                      D3DPRESENT_PARAMETERS* p, IDirect3DDevice9** out) {
    force_window(p, "CreateDevice");
    const HRESULT hr = real_device(self, adapter, type, focus, flags, p, out);
    logf("CreateDevice hr=%08lx windowed=%d flags=%08lx", hr, p->Windowed, flags);
    if (!p->Windowed) fatal("device is not windowed");
    if (SUCCEEDED(hr) && out && *out) {
        if (auto f = hook_slot(*out, 16, reset)) real_reset = f;
        if (auto f = hook_slot(*out, 13, swap_chain)) real_swap = f;
        if (auto f = hook_slot(*out, 17, present)) real_present = f;
        if (auto f = hook_slot(*out, 82, dip)) real_dip = f;
        if (auto f = hook_slot(*out, 83, dpup)) real_dpup = f;
        if (auto f = hook_slot(*out, 84, dipup)) real_dipup = f;
        IDirect3DSwapChain9* c = nullptr;
        if (SUCCEEDED((*out)->GetSwapChain(0, &c))) { if (auto f = hook_slot(c, 3, swap_present)) real_swap_present = f; c->Release(); }
    }
    return hr;
}
decltype(&Direct3DCreate9) real_create9;
IDirect3D9* WINAPI create9(UINT version) {
    IDirect3D9* d = real_create9(version);
    if (d) if (auto f = hook_slot(d, 16, device)) real_device = f;
    if (d) if (auto f = hook_slot(d, 8, display_mode)) real_mode = f;
    logf("Direct3DCreate9 hooked");
    return d;
}

uint32_t import_slot(const char* dll, const char* name) {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + nt->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (; d->Name; ++d) {
        if (_stricmp(reinterpret_cast<char*>(base + d->Name), dll)) continue;
        auto* names = reinterpret_cast<uint32_t*>(base + d->OriginalFirstThunk);
        for (int i = 0; names[i]; ++i)
            if (!(names[i] >> 31) && !strcmp(reinterpret_cast<char*>(base + names[i] + 2), name))
                return uint32_t(base) + d->FirstThunk + 4 * i;
    }
    return 0;
}
}  // namespace

void request_shot(const char* path) { strcpy_s(g_shot, path); InterlockedExchange(&g_want, 1); }
bool shot_pending() { return g_want != 0; }

bool install_window_guard() {
    // The launcher starts us on a desktop that is never switched to, except for
    // a rendered run, whose window guard.cpp keeps outside every monitor.
    wchar_t desktop[64] = L"";
    GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof desktop, nullptr);
    STARTUPINFOW si{sizeof si};
    GetStartupInfoW(&si);
    logf("desktop %ls startup %ls", desktop, si.lpDesktop ? si.lpDesktop : L"-");
    if (!off_screen() && _wcsicmp(desktop, L"pc_oracle")) return logf("REFUSED: not on the private desktop"), false;
    const uint32_t slot = import_slot("d3d9.dll", "Direct3DCreate9");
    if (!slot) return logf("REFUSED: no Direct3DCreate9 import"), false;
    real_create9 = *reinterpret_cast<decltype(real_create9)*>(slot);
    if (!poke(slot, reinterpret_cast<void*>(create9)) || *reinterpret_cast<uint32_t*>(slot) != uint32_t(create9))
        return logf("REFUSED: D3D9 hook not in place"), false;
    const struct { const wchar_t* dll; const char* name; const void* fn; } gone[] = {
        {L"user32.dll", "ChangeDisplaySettingsA", no_mode_2}, {L"user32.dll", "ChangeDisplaySettingsW", no_mode_2},
        {L"user32.dll", "ChangeDisplaySettingsExA", no_mode_5}, {L"user32.dll", "ChangeDisplaySettingsExW", no_mode_5},
        {L"user32.dll", "SetDisplayConfig", no_config},
        {L"d3d9.dll", "Direct3DCreate9Ex", no_ex},
        {L"dxgi.dll", "CreateDXGIFactory", no_factory},
    };
    for (const auto& g : gone)
        if (!replace(g.dll, g.name, g.fn)) return logf("REFUSED: %s not blocked", g.name), false;
    logf("WINDOW GUARD OK");
    return true;
}
}  // namespace oracle
