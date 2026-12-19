// Notification-area ("hidden icons") host. Apps add their tray icons with Shell_NotifyIcon, which sends
// them to the top-most window of class Shell_TrayWnd. We register such a window so the dock can list
// those icons, and forward every message to Explorer's own tray so it stays in sync (and takes over
// again the moment we exit).
#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct TrayIcon {
    HWND hwnd = nullptr;
    UINT uid = 0, callback = 0, version = 0;
    GUID guid = {};
    bool hasGuid = false, hidden = false;
    HICON icon = nullptr;
    std::wstring tip;
};

bool TrayStart(HWND notify, UINT msg);      // msg is posted to notify whenever the icon list changes
void TrayStop();
HWND TrayHostWindow();
HWND ExplorerTrayWindow();                  // Explorer's real taskbar, never ours
std::vector<TrayIcon>& TrayIcons();         // drops icons whose window died
void TrayInvoke(const TrayIcon& t, bool right, POINT pt);   // left/right click as Explorer delivers it
void TrayReclaim();                         // make sure Shell_NotifyIcon still reaches us
