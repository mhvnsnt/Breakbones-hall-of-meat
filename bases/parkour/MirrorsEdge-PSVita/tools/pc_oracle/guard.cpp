#include "guard.h"

namespace oracle {
namespace {
wchar_t g_docs[MAX_PATH];
decltype(&SHGetFolderPathW) real_folder;
decltype(&ShowWindow) real_show;
decltype(&SetWindowPos) real_pos;
decltype(&SystemParametersInfoW) real_spi;
decltype(&CreateWindowExW) real_create;
decltype(&CreateWindowExA) real_create_a;

int outside() { return GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN) + 200; }
bool top_level(HWND w) { return !(GetWindowLongW(w, GWL_STYLE) & WS_CHILD); }

HRESULT WINAPI folder(HWND w, int csidl, HANDLE t, DWORD f, LPWSTR out) {
    const int id = csidl & 0xff;
    if (id == CSIDL_PERSONAL || id == CSIDL_APPDATA || id == CSIDL_LOCAL_APPDATA ||
        id == CSIDL_COMMON_APPDATA || id == CSIDL_COMMON_DOCUMENTS) {
        wcscpy_s(out, MAX_PATH, g_docs);
        logf("folder %d -> sandbox", id);
        return S_OK;
    }
    return real_folder(w, csidl, t, f, out);
}
BOOL WINAPI show(HWND w, int cmd) {
    if (cmd == SW_SHOW || cmd == SW_SHOWNORMAL || cmd == SW_SHOWMAXIMIZED || cmd == SW_RESTORE ||
        cmd == SW_SHOWDEFAULT) cmd = SW_SHOWNOACTIVATE;
    // A minimised window is parked on a monitor, whatever its own position.
    if (off_screen() && cmd != SW_HIDE) cmd = SW_SHOWNOACTIVATE;
    return real_show(w, cmd);
}
BOOL WINAPI pos(HWND w, HWND, int x, int y, int cx, int cy, UINT flags) {
    if (off_screen() && top_level(w)) x = outside(), y = 0;
    return real_pos(w, HWND_BOTTOM, x, y, cx, cy, flags | SWP_NOACTIVATE);
}
BOOL WINAPI move(HWND w, int x, int y, int cx, int cy, BOOL) {
    return pos(w, HWND_BOTTOM, x, y, cx, cy, 0);
}
INT_PTR WINAPI dialog(HINSTANCE, LPCWSTR, HWND, DLGPROC, LPARAM) { logf("blocked DialogBoxParamW"); return 0; }
DWORD create_ex(DWORD ex, HWND parent, int* x, int* y) {
    if (parent && parent != GetDesktopWindow()) return ex;
    if (off_screen()) *x = outside(), *y = 0, ex = (ex | WS_EX_TOOLWINDOW) & ~DWORD(WS_EX_TOPMOST | WS_EX_APPWINDOW);
    return ex | WS_EX_NOACTIVATE;
}
HWND WINAPI create(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD s, int x, int y, int cx, int cy, HWND p,
                   HMENU m, HINSTANCE i, LPVOID l) {
    ex = create_ex(ex, p, &x, &y);
    return real_create(ex, c, n, s & ~DWORD(p ? 0 : WS_MAXIMIZE), x, y, cx, cy, p, m, i, l);
}
HWND WINAPI create_a(DWORD ex, LPCSTR c, LPCSTR n, DWORD s, int x, int y, int cx, int cy, HWND p,
                     HMENU m, HINSTANCE i, LPVOID l) {
    ex = create_ex(ex, p, &x, &y);
    return real_create_a(ex, c, n, s & ~DWORD(p ? 0 : WS_MAXIMIZE), x, y, cx, cy, p, m, i, l);
}
BOOL WINAPI spi(UINT a, UINT b, PVOID c, UINT f) {
    // UE3 turns StickyKeys/ToggleKeys/FilterKeys and the screen saver off.
    switch (a) {
    case SPI_GETWORKAREA: case SPI_GETSTICKYKEYS: case SPI_GETTOGGLEKEYS: case SPI_GETFILTERKEYS:
    case SPI_GETNONCLIENTMETRICS: case SPI_GETWHEELSCROLLLINES: case SPI_GETMOUSE:
    case SPI_GETICONTITLELOGFONT:
        return real_spi(a, b, c, f);
    }
    logf("blocked SystemParametersInfo %u", a);
    return TRUE;
}
int WINAPI msgbox(HWND, LPCWSTR text, LPCWSTR title, UINT) { logf("MessageBoxW [%ls] %ls", title, text); return IDOK; }
int WINAPI msgbox_a(HWND, LPCSTR text, LPCSTR title, UINT) { logf("MessageBoxA [%s] %s", title, text); return IDOK; }
HINSTANCE WINAPI shell(HWND, LPCWSTR, LPCWSTR f, LPCWSTR, LPCWSTR, INT) { logf("blocked ShellExecute %ls", f); return HINSTANCE(33); }
HINSTANCE WINAPI shell_a(HWND, LPCSTR, LPCSTR f, LPCSTR, LPCSTR, INT) { logf("blocked ShellExecute %s", f); return HINSTANCE(33); }
void WINAPI outdbg(LPCWSTR s) { logf("dbg %ls", s); }

int WINAPI ret0_0() { return 0; }
int WINAPI ret1_0() { return 1; }
int WINAPI ret0_1(int) { return 0; }
int WINAPI ret1_1(int) { return 1; }
int WINAPI ret1_2(int, int) { return 1; }
int WINAPI ret1_4(int, int, int, int) { return 1; }
int WINAPI ret0_4(int, int, int, int) { return 0; }
int WINAPI ret0_6(int, int, int, int, int, int) { return 0; }
int WINAPI cursor_count(BOOL show) { return show ? 0 : -1; }
int WINAPI no_connect(SOCKET, const void*, int) { logf("blocked connect"); WSASetLastError(WSAENETUNREACH); return SOCKET_ERROR; }
int WINAPI no_sendto(SOCKET, const char*, int n, int, const void*, int) { return n; }
void* WINAPI no_host(const char* name) { logf("blocked gethostbyname %s", name); WSASetLastError(WSAHOST_NOT_FOUND); return nullptr; }
void __cdecl fixed_srand(unsigned seed) { logf("srand(%u) -> 1", seed); static auto real = reinterpret_cast<void(__cdecl*)(unsigned)>(GetProcAddress(GetModuleHandleW(L"MSVCR80.dll"), "srand")); if (real) real(1); }

template<class F> void swap(uint32_t slot, F* real, const void* mine) {
    *real = *reinterpret_cast<F*>(slot);
    poke(slot, mine);
}

// Import by ordinal, for the two winsock DLLs.
void patch_ordinal(const char* dll, WORD ordinal, const void* mine) {
    auto* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + nt->OptionalHeader.DataDirectory[1].VirtualAddress);
    for (; d->Name; ++d) {
        if (_stricmp(reinterpret_cast<char*>(base + d->Name), dll)) continue;
        auto* names = reinterpret_cast<uint32_t*>(base + d->OriginalFirstThunk);
        for (int i = 0; names[i]; ++i)
            if (names[i] == (0x80000000u | ordinal)) poke(uint32_t(base) + d->FirstThunk + 4 * i, mine);
    }
}
}  // namespace

bool off_screen() {
    static const bool yes = GetEnvironmentVariableW(L"ORACLE_OFFSCREEN", nullptr, 0) != 0;
    return yes;
}

LRESULT CALLBACK on_cbt(int code, WPARAM w, LPARAM l) {
    if (code == HCBT_CREATEWND) {
        auto* c = reinterpret_cast<CBT_CREATEWNDW*>(l)->lpcs;
        if (!(c->style & WS_CHILD)) c->x = outside(), c->y = 0, c->style &= ~(WS_MINIMIZE | WS_MAXIMIZE);
    }
    if (code == HCBT_ACTIVATE || code == HCBT_SETFOCUS) return 1;
    return CallNextHookEx(nullptr, code, w, l);
}
void watch_windows() {
    if (off_screen()) SetWindowsHookExW(WH_CBT, on_cbt, nullptr, GetCurrentThreadId());
}

bool install_guard() {
    if (!GetEnvironmentVariableW(L"ORACLE_DOCS", g_docs, MAX_PATH)) return false;
    swap(0x01a8b994, &real_folder, reinterpret_cast<void*>(folder));
    swap(0x01a8baf0, &real_show, reinterpret_cast<void*>(show));
    swap(0x01a8baa0, &real_pos, reinterpret_cast<void*>(pos));
    swap(0x01a8ba64, &real_spi, reinterpret_cast<void*>(spi));
    swap(0x01a8baf8, &real_create, reinterpret_cast<void*>(create));
    swap(0x01a8baf4, &real_create_a, reinterpret_cast<void*>(create_a));
    const struct { uint32_t slot; const void* fn; } stubs[] = {
        {0x01a8ba3c, dialog},
        {0x01a8ba58, msgbox}, {0x01a8b9ec, msgbox_a}, {0x01a8b998, shell}, {0x01a8b99c, shell_a},
        {0x01a8b244, outdbg},
        {0x01a8b9e8, ret1_1},        // SetForegroundWindow
        {0x01a8ba24, ret0_1},        // SetFocus
        {0x01a8ba28, ret0_1},        // SetActiveWindow
        {0x01a8ba70, ret0_1},        // SetCapture
        {0x01a8bac4, ret1_0},        // ReleaseCapture
        {0x01a8ba6c, ret1_1},        // ClipCursor
        {0x01a8bac0, ret1_2},        // SetCursorPos
        {0x01a8ba50, cursor_count},  // ShowCursor
        {0x01a8badc, ret0_1},        // SetCursor
        {0x01a8b9f0, ret0_1},        // GetAsyncKeyState
        {0x01a8ba2c, ret0_1},        // GetKeyState
        {0x01a8ba84, ret0_4},        // SetWindowsHookExW
        {0x01a8bb00, ret1_4},        // RegisterHotKey
        {0x01a8b2e4, ret1_1},        // SetLocalTime
        {0x01a8b01c, ret0_6},        // RegSetValueExA
        {0x01a8b614, fixed_srand},
    };
    for (const auto& s : stubs) poke(s.slot, s.fn);
    if (off_screen()) {
        poke(0x01a8b9f4, reinterpret_cast<void*>(move));    // MoveWindow
        poke(0x01a8b9b8, reinterpret_cast<void*>(ret1_2));  // SetWindowPlacement
    }
    for (const char* dll : {"WSOCK32.dll", "WS2_32.dll"}) {
        patch_ordinal(dll, 4, no_connect);
        patch_ordinal(dll, 20, no_sendto);
        patch_ordinal(dll, 52, no_host);
    }
    return true;
}
}  // namespace oracle
