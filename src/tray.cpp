#define NOMINMAX
#include "tray.h"
#include <shellapi.h>
#include <algorithm>

// What shell32 sends in WM_COPYDATA (dwData 1): NOTIFYICONDATA with 32-bit handles, behind a header.
struct NotifyData32 {
    DWORD cbSize, hWnd;
    UINT uID, uFlags, uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState, dwStateMask;
    WCHAR szInfo[256];
    UINT uVersion;
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};
struct TrayData { DWORD signature, message; NotifyData32 nid; };
static const DWORD kTraySignature = 0x34753423;

static HWND gHost, gNotify;
static UINT gMsg, gTaskbarCreated;
static std::vector<TrayIcon> gIcons;
static ULONGLONG gLastReclaim;

HWND TrayHostWindow() { return gHost; }
HWND ExplorerTrayWindow() {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr));)
        if (h != gHost) return h;
    return nullptr;
}

static HWND H(DWORD v) { return (HWND)(LONG_PTR)(LONG)v; }     // 32-bit handle values are sign-extended
static void Changed() { if (gNotify) PostMessageW(gNotify, gMsg, 0, 0); }

static int Find(const NotifyData32& n) {
    bool byGuid = (n.uFlags & NIF_GUID) != 0;
    for (size_t i = 0; i < gIcons.size(); i++) {
        const TrayIcon& t = gIcons[i];
        if (byGuid ? (t.hasGuid && IsEqualGUID(t.guid, n.guidItem)) : (!t.hasGuid && t.hwnd == H(n.hWnd) && t.uid == n.uID)) return (int)i;
    }
    return -1;
}

static void Apply(TrayIcon& t, const NotifyData32& n) {
    if (n.uFlags & NIF_MESSAGE) t.callback = n.uCallbackMessage;
    if (n.uFlags & NIF_ICON) {
        if (t.icon) DestroyIcon(t.icon);
        t.icon = n.hIcon ? CopyIcon((HICON)(LONG_PTR)(LONG)n.hIcon) : nullptr;   // the app may free its handle right after
    }
    if (n.uFlags & NIF_TIP) {
        WCHAR tip[128];
        memcpy(tip, n.szTip, sizeof tip);
        tip[127] = 0;
        t.tip = tip;
    }
    if ((n.uFlags & NIF_STATE) && (n.dwStateMask & NIS_HIDDEN)) t.hidden = (n.dwState & NIS_HIDDEN) != 0;
}

static BOOL Handle(DWORD msg, const NotifyData32& n) {
    int i = Find(n);
    switch (msg) {
    case NIM_ADD: {
        if (i >= 0) { Apply(gIcons[i], n); Changed(); return TRUE; }   // re-added after TaskbarCreated: take the fresh icon
        TrayIcon t;
        t.hwnd = H(n.hWnd); t.uid = n.uID;
        if (n.uFlags & NIF_GUID) { t.hasGuid = true; t.guid = n.guidItem; }
        Apply(t, n);
        gIcons.push_back(t);
        Changed();
        return TRUE;
    }
    case NIM_MODIFY:
        if (i < 0) {
            if (!(n.uFlags & NIF_ICON)) return FALSE;
            return Handle(NIM_ADD, n);   // e.g. an app that missed our TaskbarCreated
        }
        Apply(gIcons[i], n);
        Changed();
        return TRUE;
    case NIM_DELETE:
        if (i < 0) return FALSE;
        if (gIcons[i].icon) DestroyIcon(gIcons[i].icon);
        gIcons.erase(gIcons.begin() + i);
        Changed();
        return TRUE;
    case NIM_SETVERSION:
        if (i < 0) return FALSE;
        gIcons[i].version = n.uVersion;
        return TRUE;
    case NIM_SETFOCUS:
        return i >= 0;
    }
    return FALSE;
}

static LRESULT ForwardToExplorer(UINT m, WPARAM w, LPARAM l) {
    HWND ex = ExplorerTrayWindow();
    DWORD_PTR r = 0;
    if (ex) SendMessageTimeoutW(ex, m, w, l, SMTO_ABORTIFHUNG, 2000, &r);
    return (LRESULT)r;
}

static LRESULT CALLBACK HostProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_COPYDATA) {
        auto* cds = (COPYDATASTRUCT*)l;
        if (cds && cds->dwData == 1 && cds->cbData >= offsetof(TrayData, nid) + offsetof(NotifyData32, szTip)) {
            TrayData d = {};
            memcpy(&d, cds->lpData, std::min<size_t>(cds->cbData, sizeof d));
            if (d.signature == kTraySignature) {
                BOOL r = Handle(d.message, d.nid);
                ForwardToExplorer(m, w, l);   // keeps Explorer's tray (balloons, toasts, our exit) in sync
                return r;
            }
        }
        return ForwardToExplorer(m, w, l);    // app-bar queries, icon positions...: Explorer knows best
    }
    return DefWindowProcW(h, m, w, l);
}

void TrayReclaim() {
    if (!gHost) return;
    if (FindWindowW(L"Shell_TrayWnd", nullptr) == gHost) return;
    ULONGLONG now = GetTickCount64();
    if (now - gLastReclaim < 3000) return;   // never fight Explorer in a loop
    gLastReclaim = now;
    SetWindowPos(gHost, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SendNotifyMessageW(HWND_BROADCAST, gTaskbarCreated, 0, 0);   // apps re-add their icons, now to us
}

bool TrayStart(HWND notify, UINT msg) {
    gNotify = notify;
    gMsg = msg;
    gTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = HostProc; wc.hInstance = inst; wc.lpszClassName = L"Shell_TrayWnd";
    RegisterClassW(&wc);
    RECT r = { 0, 0, 1, 1 };
    if (HWND ex = ExplorerTrayWindow()) GetWindowRect(ex, &r);   // same geometry for apps that ask
    gHost = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"Shell_TrayWnd", L"", WS_POPUP,
                            r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!gHost) return false;
    ChangeWindowMessageFilterEx(gHost, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    SetWindowPos(gHost, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    gLastReclaim = GetTickCount64();
    SendNotifyMessageW(HWND_BROADCAST, gTaskbarCreated, 0, 0);   // every app re-adds its icon, to us
    return true;
}

void TrayStop() {
    if (gHost) { DestroyWindow(gHost); gHost = nullptr; }
    for (auto& t : gIcons) if (t.icon) DestroyIcon(t.icon);
    gIcons.clear();
    gNotify = nullptr;
}

std::vector<TrayIcon>& TrayIcons() {
    for (auto it = gIcons.begin(); it != gIcons.end();) {
        if (!IsWindow(it->hwnd)) { if (it->icon) DestroyIcon(it->icon); it = gIcons.erase(it); }
        else ++it;
    }
    return gIcons;
}

void TrayInvoke(const TrayIcon& t, bool right, POINT pt) {
    if (!IsWindow(t.hwnd) || !t.callback) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(t.hwnd, &pid);
    AllowSetForegroundWindow(pid);   // lets the app bring up its menu / window in front
    auto send = [&](UINT what) {
        if (t.version >= 4) SendNotifyMessageW(t.hwnd, t.callback, MAKEWPARAM(pt.x, pt.y), MAKELPARAM(what, t.uid));
        else SendNotifyMessageW(t.hwnd, t.callback, t.uid, what);
    };
    if (right) {
        send(WM_RBUTTONDOWN);
        send(WM_RBUTTONUP);
        if (t.version >= 3) send(WM_CONTEXTMENU);
    } else {
        send(WM_LBUTTONDOWN);
        send(WM_LBUTTONUP);
        if (t.version >= 3) send(NIN_SELECT);
    }
}
