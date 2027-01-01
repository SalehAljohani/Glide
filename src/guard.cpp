// GlideGuard: gives the Windows taskbar back when Glide dies without cleaning up (End task, a crash, a fail-fast).
// A killed process can't run code, so this has to be a second one. Glide starts it before it hides the taskbar,
// and it sleeps on Glide's process handle: no timers, no polling, no window. After a clean exit there is nothing
// left to fix and the same calls change nothing. Run by hand with no arguments, it restores the taskbar right away.
//
// It is its own small exe, not a Glide.exe switch: "end every Glide.exe" then leaves it alive, and it doesn't load
// the graphics libraries Glide links to.

#define UNICODE
#define _UNICODE
#include <windows.h>
#include <string>

#pragma comment(lib, "user32.lib")

static const wchar_t kWait[] = L"--wait ";

// Starts this exe again and lets the caller exit. The copy's parent is then gone, so ending Glide's process tree
// (taskkill /T, Task Manager's "End process tree") can't find it.
static bool Detach(const wchar_t* handle) {
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n == MAX_PATH) return false;
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + kWait + handle;
    STARTUPINFOW si = { sizeof si };
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;   // no busy cursor
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static BOOL CALLBACK AnnounceWorkArea(HMONITOR m, HDC, LPRECT, LPARAM) {
    MONITORINFO mi = { sizeof mi };
    if (GetMonitorInfoW(m, &mi)) SystemParametersInfoW(SPI_SETWORKAREA, TRUE, &mi.rcWork, SPIF_SENDCHANGE);
    return TRUE;
}
static void RestoreTaskbar() {
    for (const wchar_t* cls : { L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd" })
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, cls, nullptr));) ShowWindow(h, SW_SHOWNA);
    // Glide stretched the work area over the taskbar's strip. Announcing a work area change makes Explorer put its
    // own strip back, so nothing has to be remembered and every taskbar edge and auto-hide come out right.
    // Once per screen: Glide does it on each screen it shows its dock on.
    EnumDisplayMonitors(nullptr, nullptr, AnnounceWorkArea, 0);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int) {
    HANDLE running = nullptr;
    if (*cmd) {
        const size_t n = ARRAYSIZE(kWait) - 1;
        bool detached = !wcsncmp(cmd, kWait, n);
        if (detached) cmd += n;
        else if (Detach(cmd)) return 0;   // if that fails, guard from here
        running = CreateMutexW(nullptr, FALSE, L"Local\\Glide.Guard");   // the installer waits for it before replacing this exe
        HANDLE glide = (HANDLE)(ULONG_PTR)wcstoull(cmd, nullptr, 10);    // inherited, so it can't name a reused process id
        if (WaitForSingleObject(glide, INFINITE) != WAIT_OBJECT_0) return 1;
    }
    // Started again already? Then the taskbar is hidden on purpose, and the new Glide has its own guard.
    HANDLE dock = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\Glide.Dock.Singleton");
    if (dock) CloseHandle(dock);
    else RestoreTaskbar();
    if (running) CloseHandle(running);
    return 0;
}
