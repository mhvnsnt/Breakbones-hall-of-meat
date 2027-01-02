// inject <timeout s> <dll> <exe> [args...]
// Starts the exe suspended on a private desktop (or, with ORACLE_OFFSCREEN
// set, on the current one with its windows outside every monitor), loads the DLL, and resumes
// it only if the DLL accepted every guard. The process is killed on timeout,
// on any display mode change, when a window of it reaches a monitor, and when this launcher dies.
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

static std::vector<DEVMODEW> modes() {
    std::vector<DEVMODEW> out;
    DISPLAY_DEVICEW d{sizeof d};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &d, 0); ++i) {
        DEVMODEW m{};
        m.dmSize = sizeof m;
        if ((d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && EnumDisplaySettingsW(d.DeviceName, ENUM_CURRENT_SETTINGS, &m)) out.push_back(m);
    }
    return out;
}
static bool same(const std::vector<DEVMODEW>& a, const std::vector<DEVMODEW>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].dmPelsWidth != b[i].dmPelsWidth || a[i].dmPelsHeight != b[i].dmPelsHeight ||
            a[i].dmDisplayFrequency != b[i].dmDisplayFrequency) return false;
    return true;
}

// A visible top-level window of the game that touches a monitor.
static BOOL CALLBACK touches(HWND w, LPARAM p) {
    DWORD pid = 0;
    RECT r;
    GetWindowThreadProcessId(w, &pid);
    if (pid != *reinterpret_cast<DWORD*>(p) || !IsWindowVisible(w) || !GetWindowRect(w, &r) || IsRectEmpty(&r)) return TRUE;
    if (!MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) return TRUE;
    wchar_t cls[64] = L"", title[64] = L"";
    GetClassNameW(w, cls, 64);
    GetWindowTextW(w, title, 64);
    fwprintf(stderr, L"window [%ls] [%ls] style %08lx at %ld %ld %ldx%ld\n", cls, title, GetWindowLongW(w, GWL_STYLE),
             r.left, r.top, r.right - r.left, r.bottom - r.top);
    *reinterpret_cast<DWORD*>(p) = 0;
    return FALSE;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) return fwprintf(stderr, L"inject <timeout> <dll> <exe> [args]\n"), 2;
    HANDLE once = CreateMutexW(nullptr, TRUE, L"Local\\pc_oracle_launch");
    if (!once || GetLastError() == ERROR_ALREADY_EXISTS) return fwprintf(stderr, L"another run is active\n"), 5;
    std::wstring exe = argv[3], line = L"\"" + exe + L"\"";
    for (int i = 4; i < argc; ++i) line += L" " + std::wstring(argv[i]);
    const std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));

    HDESK desk = CreateDesktopW(L"pc_oracle", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk) return fwprintf(stderr, L"CreateDesktop %lu\n", GetLastError()), 6;
    wchar_t desk_name[] = L"WinSta0\\pc_oracle";
    STARTUPINFOW si{sizeof si};
    const bool off_screen = GetEnvironmentVariableW(L"ORACLE_OFFSCREEN", nullptr, 0) != 0;
    if (!off_screen) si.lpDesktop = desk_name;
    PROCESS_INFORMATION pi{};
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limit.BasicLimitInformation.ActiveProcessLimit = 1;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
    const auto before = modes();
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, dir.c_str(), &si, &pi))
        return fwprintf(stderr, L"CreateProcess %lu\n", GetLastError()), 3;
    auto die = [&](const wchar_t* why, int code) {
        fwprintf(stderr, L"%ls\n", why);
        TerminateProcess(pi.hProcess, UINT(code));
        WaitForSingleObject(pi.hProcess, 5000);
        return code;
    };
    if (!AssignProcessToJobObject(job, pi.hProcess)) return die(L"no job object", 7);
    const size_t bytes = (wcslen(argv[2]) + 1) * 2;
    void* remote = VirtualAllocEx(pi.hProcess, nullptr, bytes, MEM_COMMIT, PAGE_READWRITE);
    if (!remote || !WriteProcessMemory(pi.hProcess, remote, argv[2], bytes, nullptr)) return die(L"remote write", 8);
    // Built for x86, so kernel32 sits at the same base as in the game.
    auto load = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32"), "LoadLibraryW"));
    HANDLE t = CreateRemoteThread(pi.hProcess, nullptr, 0, load, remote, 0, nullptr);
    DWORD module = 0;
    if (!t || WaitForSingleObject(t, 20000) || !GetExitCodeThread(t, &module) || !module)
        return die(L"guards refused; the game was never resumed", 4);
    wprintf(L"pid %lu\n", pi.dwProcessId);
    fflush(stdout);
    ResumeThread(pi.hThread);
    const ULONGLONG end = GetTickCount64() + ULONGLONG(_wtoi(argv[1])) * 1000;
    while (WaitForSingleObject(pi.hProcess, 10) == WAIT_TIMEOUT) {
        if (!same(before, modes())) return die(L"display mode changed; killed", 92);
        DWORD seen = pi.dwProcessId;
        EnumWindows(touches, reinterpret_cast<LPARAM>(&seen));
        if (!seen) return die(L"a window reached a monitor; killed", 93);
        if (GetTickCount64() > end) { die(L"timeout; killed", 91); break; }
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    wprintf(L"exit %lu\n", code);
    CloseDesktop(desk);
    return int(code);
}
