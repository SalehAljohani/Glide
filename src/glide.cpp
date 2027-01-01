// Glide: a lightweight, auto-hiding dock for any edge of the screen, on every monitor.
// Native Win32 + GDI+ + DirectWrite + DWM. While the dock is hidden nothing polls: no timers run and no frames are drawn.
// It only wakes on OS events (shell hook, the thin edge triggers, tray / sound / network callbacks, hotkey).

#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <exdisp.h>
#include <shldisp.h>
#include <servprov.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellscalingapi.h>
#include <propvarutil.h>
#include <appmodel.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <vector>
namespace Gdiplus { using std::max; using std::min; }
#include <objidl.h>
#include <gdiplus.h>
#include <d2d1.h>
#include <dwrite.h>
#include "system.h"
#include "tray.h"
#include "icons.h"
#include "edge.h"
#include "theme.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "propsys.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "uuid.lib")

using namespace Gdiplus;
using std::vector;
using std::wstring;

static const PROPERTYKEY PK_AppUserModelId = { { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 5 };
static const PROPERTYKEY PK_FileDescription = { { 0x0CEF7D53, 0xFA64, 0x11D1, { 0xA2, 0x03, 0x00, 0x00, 0xF8, 0x1F, 0xED, 0xEE } }, 3 };
static const wchar_t kAppsFolder[] = L"shell:AppsFolder\\";
static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kApp[] = L"Glide";

enum : UINT_PTR { T_SHOW = 1, T_HIDECHECK, T_TICK, T_HOVERPOP, T_POPCHECK, T_REBUILD, T_DRAGACT, T_WORKAREA };
enum : UINT { WM_APP_HIDETB = WM_APP + 1, WM_APP_SHOW, WM_APP_SYS, WM_APP_TRAY, WM_APP_TRAYICON };

// ------------------------------------------------------------------ basics
static HINSTANCE gInst;
static DWORD gSelfPid;
static float gScale = 1.f;   // of the screen the dock is on, times the chosen size
static float gDpi = 1.f;     // of that screen alone
static RECT gMon;            // that screen
static HWND gDock, gDockGlass, gPop, gPopGlass, gNotch;
static UINT gShellMsg, gTaskbarCreated;

static float S(float v) { return v * gScale; }
static float R(float v) { return roundf(v); }
static double Now() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static bool EqI(const wstring& a, const wstring& b) { return !a.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0; }
static bool StartsWithI(const wstring& s, const wchar_t* p) { size_t n = wcslen(p); return s.size() >= n && _wcsnicmp(s.c_str(), p, n) == 0; }
static bool HasExt(const wstring& p, const wchar_t* e) { return _wcsicmp(PathFindExtensionW(p.c_str()), e) == 0; }
static bool IsDir(const wstring& p) { DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

static bool Elevated() {
    static const bool e = [] {
        HANDLE t; TOKEN_ELEVATION te = {}; DWORD n = 0;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
        GetTokenInformation(t, TokenElevation, &te, sizeof te, &n);
        CloseHandle(t);
        return te.TokenIsElevated != 0;
    }();
    return e;
}
// Asks the desktop's Explorer, which runs with the user's normal rights, to open something for us.
static bool OpenViaExplorer(const wchar_t* what, const wchar_t* args) {
    IShellWindows* sw = nullptr; IDispatch* d = nullptr; IServiceProvider* sp = nullptr; IShellBrowser* sb = nullptr;
    IShellView* sv = nullptr; IDispatch* bg = nullptr; IShellFolderViewDual* fv = nullptr; IDispatch* app = nullptr; IShellDispatch2* sd = nullptr;
    VARIANT desk, none; long hw = 0;
    VariantInit(&desk); VariantInit(&none);
    desk.vt = VT_I4; desk.lVal = CSIDL_DESKTOP;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&sw)))
        && sw->FindWindowSW(&desk, &none, SWC_DESKTOP, &hw, SWFO_NEEDDISPATCH, &d) == S_OK
        && SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&sp)))
        && SUCCEEDED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&sb)))
        && SUCCEEDED(sb->QueryActiveShellView(&sv))
        && SUCCEEDED(sv->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&bg)))
        && SUCCEEDED(bg->QueryInterface(IID_PPV_ARGS(&fv)))
        && SUCCEEDED(fv->get_Application(&app))
        && SUCCEEDED(app->QueryInterface(IID_PPV_ARGS(&sd)));
    if (ok) {
        DWORD pid = 0;
        GetWindowThreadProcessId((HWND)(LONG_PTR)hw, &pid);
        if (pid) AllowSetForegroundWindow(pid);   // lets what it opens come to the front
        VARIANT a, show;
        VariantInit(&a); VariantInit(&show);
        if (args) { a.vt = VT_BSTR; a.bstrVal = SysAllocString(args); }
        show.vt = VT_I4; show.lVal = SW_SHOWNORMAL;
        BSTR f = SysAllocString(what);
        ok = SUCCEEDED(sd->ShellExecute(f, a, none, none, show));
        SysFreeString(f);
        VariantClear(&a);
    }
    SafeRelease(sd); SafeRelease(app); SafeRelease(fv); SafeRelease(bg); SafeRelease(sv);
    SafeRelease(sb); SafeRelease(sp); SafeRelease(d); SafeRelease(sw);
    return ok;
}
// Opens an app, file or link with the user's normal rights. What an elevated Glide starts itself would be elevated
// too (a browser, a download...), so then Explorer does it; if it can't, nothing opens rather than opening as admin.
static void Open(const wchar_t* what, const wchar_t* args = nullptr) {
    if (!Elevated()) ShellExecuteW(nullptr, nullptr, what, args, nullptr, SW_SHOWNORMAL);
    else if (!OpenViaExplorer(what, args)) MessageBeep(MB_ICONWARNING);
}

// ------------------------------------------------------------------ config
struct Config {
    int size = 100, hoverZoom = 116, showDelay = 80, hideDelay = 350, theme = 0;
    bool previews = true, hideTaskbar = true, allScreens = true;
    Edge edge = Edge::Right;
    theme::Material material = theme::Material::Glass;
    wstring accent = L"Windows";   // a name from theme::kAccents, or #rrggbb
    wstring font;                  // a font family; empty: the Windows one
    vector<wstring> pins;
};
static Config gCfg;
static wstring gCfgPath;

static wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr; wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) r = p;
    CoTaskMemFree(p);
    return r;
}
static int CfgInt(const wchar_t* k, int def) { return (int)GetPrivateProfileIntW(L"Dock", k, def, gCfgPath.c_str()); }
static wstring CfgStr(const wchar_t* k) {
    wchar_t v[128];
    GetPrivateProfileStringW(L"Dock", k, L"", v, ARRAYSIZE(v), gCfgPath.c_str());
    return v;
}
static void CfgPut(const wchar_t* sec, const wstring& k, const wstring& v) { WritePrivateProfileStringW(sec, k.c_str(), v.c_str(), gCfgPath.c_str()); }

static void SaveConfig() {
    CfgPut(L"Dock", L"Size", std::to_wstring(gCfg.size));
    CfgPut(L"Dock", L"Material", theme::kMaterialNames[(int)gCfg.material]);
    CfgPut(L"Dock", L"Accent", gCfg.accent);
    CfgPut(L"Dock", L"Font", gCfg.font);
    CfgPut(L"Dock", L"HoverZoom", std::to_wstring(gCfg.hoverZoom));
    CfgPut(L"Dock", L"ShowDelay", std::to_wstring(gCfg.showDelay));
    CfgPut(L"Dock", L"HideDelay", std::to_wstring(gCfg.hideDelay));
    CfgPut(L"Dock", L"Theme", std::to_wstring(gCfg.theme));
    CfgPut(L"Dock", L"Previews", gCfg.previews ? L"1" : L"0");
    CfgPut(L"Dock", L"HideTaskbar", gCfg.hideTaskbar ? L"1" : L"0");
    CfgPut(L"Dock", L"Edge", kEdgeNames[(int)gCfg.edge]);
    CfgPut(L"Dock", L"AllScreens", gCfg.allScreens ? L"1" : L"0");
    // the whole section in one write: pin by pin, a crash part-way would lose the rest
    wstring sec = L"Count=" + std::to_wstring(gCfg.pins.size()) + L'\0';
    for (size_t i = 0; i < gCfg.pins.size(); i++) sec += L"Pin" + std::to_wstring(i + 1) + L"=" + gCfg.pins[i] + L'\0';
    WritePrivateProfileSectionW(L"Pins", sec.c_str(), gCfgPath.c_str());
}

// First run: start from the apps already pinned to the Windows taskbar, plus Downloads.
static void ImportTaskbarPins() {
    wstring dir = KnownFolder(FOLDERID_RoamingAppData) + L"\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar";
    vector<std::pair<ULONGLONG, wstring>> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.lnk").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do v.push_back({ ((ULONGLONG)fd.ftCreationTime.dwHighDateTime << 32) | fd.ftCreationTime.dwLowDateTime, dir + L"\\" + fd.cFileName });
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(v.begin(), v.end());
    for (auto& p : v) gCfg.pins.push_back(p.second);
    wstring dl = KnownFolder(FOLDERID_Downloads);
    if (!dl.empty()) gCfg.pins.push_back(dl);
}

static void LoadConfig() {
    wstring roaming = KnownFolder(FOLDERID_RoamingAppData);
    wstring dir = roaming + L"\\Glide";
    CreateDirectoryW(dir.c_str(), nullptr);
    gCfgPath = dir + L"\\glide.ini";
    if (GetFileAttributesW(gCfgPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // keep the pins from when this app was called Perch
        if (!CopyFileW((roaming + L"\\Perch\\perch.ini").c_str(), gCfgPath.c_str(), TRUE)) {
            // UTF-16 BOM so WritePrivateProfileString keeps non-ASCII paths intact
            HANDLE f = CreateFileW(gCfgPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE) { WORD bom = 0xFEFF; DWORD w; WriteFile(f, &bom, 2, &w, nullptr); CloseHandle(f); }
        } else {
            CfgPut(L"Dock", L"HoverZoom", L"116");   // the old defaults magnified much more and used a size icons are not drawn at
            WritePrivateProfileStringW(L"Dock", L"IconSize", nullptr, gCfgPath.c_str());
        }
    }
    gCfg = Config();
    // Up to version 1 only the icons had a size. Now one size, in per cent, scales everything: carry the old choice over once.
    int version = CfgInt(L"Version", 0);
    if (version < 2) {
        int icon = CfgInt(L"IconSize", 0);
        if (version < 1) icon = icon == 32 ? 36 : icon == 48 ? 44 : icon == 64 ? 56 : icon;   // the first menu's steps
        int size = icon <= 0 ? 100 : icon == 44 ? 115 : icon == 56 ? 130 : (int)lroundf(icon / 36.f * 20) * 5;
        if (!CfgInt(L"Size", 0)) CfgPut(L"Dock", L"Size", std::to_wstring(size));
        WritePrivateProfileStringW(L"Dock", L"IconSize", nullptr, gCfgPath.c_str());
        CfgPut(L"Dock", L"Version", L"2");
    }
    gCfg.size = std::clamp(CfgInt(L"Size", 100), 70, 200);
    wstring material = CfgStr(L"Material");
    for (int k = 0; k < (int)ARRAYSIZE(theme::kMaterialNames); k++) if (EqI(material, theme::kMaterialNames[k])) gCfg.material = (theme::Material)k;
    if (wstring a = CfgStr(L"Accent"); !a.empty()) gCfg.accent = a;
    gCfg.font = CfgStr(L"Font");
    gCfg.hoverZoom = std::clamp(CfgInt(L"HoverZoom", 116), 100, 160);
    gCfg.showDelay = std::clamp(CfgInt(L"ShowDelay", 80), 0, 2000);
    gCfg.hideDelay = std::clamp(CfgInt(L"HideDelay", 350), 0, 5000);
    gCfg.theme = std::clamp(CfgInt(L"Theme", 0), 0, 2);
    gCfg.previews = CfgInt(L"Previews", 1) != 0;
    gCfg.hideTaskbar = CfgInt(L"HideTaskbar", 1) != 0;
    gCfg.allScreens = CfgInt(L"AllScreens", 1) != 0;
    wchar_t edge[16];
    GetPrivateProfileStringW(L"Dock", L"Edge", L"", edge, ARRAYSIZE(edge), gCfgPath.c_str());
    for (int k = 0; k < (int)ARRAYSIZE(kEdgeNames); k++) if (!_wcsicmp(edge, kEdgeNames[k])) gCfg.edge = (Edge)k;
    int n = (int)GetPrivateProfileIntW(L"Pins", L"Count", -1, gCfgPath.c_str());
    if (n < 0) { ImportTaskbarPins(); SaveConfig(); return; }
    for (int i = 1; i <= n; i++) {
        wchar_t v[2048];
        GetPrivateProfileStringW(L"Pins", (L"Pin" + std::to_wstring(i)).c_str(), L"", v, 2048, gCfgPath.c_str());
        if (*v) gCfg.pins.push_back(v);
    }
}

// ------------------------------------------------------------------ theme
static bool gDark = true;
static theme::Look gLook;
static Color C(theme::Rgba c) { return Color(c.a, c.r, c.g, c.b); }

static DWORD RegDword(const wchar_t* key, const wchar_t* val, DWORD def) {
    DWORD v = 0, sz = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, key, val, RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS ? v : def;
}
static theme::Rgba AccentBase(const wstring& accent) {
    for (auto& p : theme::kAccents) if (p.base.a && EqI(accent, p.name)) return p.base;
    if (accent.size() == 7 && accent[0] == L'#') {
        wchar_t* end;
        unsigned long v = wcstoul(accent.c_str() + 1, &end, 16);
        if (!*end) return { (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v, 255 };
    }
    DWORD a = RegDword(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0xFFD77800);
    return { (BYTE)a, (BYTE)(a >> 8), (BYTE)(a >> 16), 255 };
}
static void LoadTheme() {
    gDark = gCfg.theme == 1 || (gCfg.theme == 0 && RegDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", 0) == 0);
    gLook = theme::MakeLook(gCfg.material, gDark, AccentBase(gCfg.accent));
    // Undocumented but stable since 1903: makes our context menus follow dark mode.
    typedef int(WINAPI * SetPreferredAppMode)(int);
    typedef void(WINAPI * FlushMenuThemes)();
    if (HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        auto spam = (SetPreferredAppMode)GetProcAddress(ux, MAKEINTRESOURCEA(135));
        auto fmt = (FlushMenuThemes)GetProcAddress(ux, MAKEINTRESOURCEA(136));
        if (spam) spam(gDark ? 2 : 3);
        if (fmt) fmt();
    }
}
static Color Text() { return C(gLook.text); }
static Color Text2() { return C(gLook.text2); }   // second lines, hints
static Color Off() { return C(gLook.off); }       // switched off, unavailable
static Color Hover() { return C(gLook.hover); }
static Color Accent() { return C(gLook.accent); }

struct ACCENTPOLICY { int state, flags; DWORD color; int anim; };
struct WINCOMPATTR { int attr; void* data; SIZE_T size; };
static void StyleGlass(HWND h) {
    typedef BOOL(WINAPI * SWCA)(HWND, WINCOMPATTR*);
    static SWCA swca = (SWCA)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    // Let DWM round the glass: the acrylic accent blur ignores a window region and fills the whole rectangle, so
    // square corners of blur poked out past our drawn rim. DWM's corners are antialiased and clip the blur, but
    // their radius is fixed (GlassRadius), so the rim we draw on the layer above uses that same radius.
    DWM_WINDOW_CORNER_PREFERENCE cp = DWMWCP_ROUND;
    DwmSetWindowAttribute(h, DWMWA_WINDOW_CORNER_PREFERENCE, &cp, sizeof cp);
    COLORREF bc = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(h, DWMWA_BORDER_COLOR, &bc, sizeof bc);
    if (swca) {
        // 4, ACCENT_ENABLE_ACRYLICBLURBEHIND: the only blur that still works for never-activated popups
        // 1, ACCENT_ENABLE_GRADIENT: a plain colour
        const theme::Rgba t = gLook.tint;
        ACCENTPOLICY ap = { gCfg.material == theme::Material::Solid ? 1 : 4, 2, (DWORD)t.a << 24 | (DWORD)t.b << 16 | (DWORD)t.g << 8 | t.r, 0 };
        WINCOMPATTR d = { 19, &ap, sizeof ap };
        // a window that is already blurred keeps its old colour when only the colour changes, so switch the blur off first
        ACCENTPOLICY none = {};
        WINCOMPATTR off = { 19, &none, sizeof none };
        swca(h, &off);
        swca(h, &d);
    }
}
static float GlassRadius() { return 8 * gDpi; }   // DWMWCP_ROUND: 8 px at 100% scale, scaled with the window's DPI only
static float CardRadius() { return theme::Inner(GlassRadius(), S(theme::kPanelPad)); }
static float RowRadius() { return theme::Inner(CardRadius(), S(theme::kInset)); }

// ------------------------------------------------------------------ drawing helpers
struct Surface {
    int w = 0, h = 0;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr, old = nullptr;
    BYTE* bits = nullptr;
    void Ensure(int W, int H) {
        W = std::max(W, 1); H = std::max(H, 1);
        if (dc && W == w && H == h) return;
        Free();
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        dc = CreateCompatibleDC(nullptr);
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
        old = (HBITMAP)SelectObject(dc, bmp);
        w = W; h = H;
    }
    void Free() {
        if (dc) { SelectObject(dc, old); DeleteObject(bmp); DeleteDC(dc); }
        dc = nullptr; bmp = old = nullptr; bits = nullptr; w = h = 0;
    }
    void Present(HWND hw, int x, int y, BYTE alpha = 255) { Present(hw, x, y, { 0, 0, w, h }, alpha); }
    void Present(HWND hw, int x, int y, const RECT& part, BYTE alpha = 255) {   // part: the piece of the surface shown at x, y
        POINT src = { part.left, part.top }, dst = { x, y };
        SIZE sz = { Width(part), Height(part) };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };
        UpdateLayeredWindow(hw, nullptr, &dst, &sz, dc, &src, 0, &bf, ULW_ALPHA);
    }
};

static void Prep(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
}

// Text goes through DirectWrite + Direct2D, like the Windows 11 shell. GDI+ DrawString placed each glyph at a
// fractional pixel position, so stems straddled two pixels and text looked soft no matter how the box was rounded.
// Fonts are DirectWrite text formats; Txt draws with a software Direct2D DC target bound to just the text's box
// on the surface being painted (gTextSurf), so it blends into the premultiplied layer in paint order.
struct TFont { int fam; float px; IDWriteTextFormat* fmt; };
static IDWriteFactory* gDW;
static ID2D1Factory* gD2D;
static ID2D1DCRenderTarget* gTextRT;
static ID2D1SolidColorBrush* gTextBrush;
static IDWriteRenderingParams* gTextParams;
static IDWriteInlineObject* gEllipsis;
static Surface* gTextSurf;   // set by the Render* function that is painting
static vector<TFont*> gFonts;

static bool TextInit() {
    if (gDW) return true;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&gDW))) { gDW = nullptr; return false; }
    // grayscale (ClearType needs an opaque background), symmetric smoothing, the user's gamma and contrast
    IDWriteRenderingParams* def = nullptr;
    if (SUCCEEDED(gDW->CreateRenderingParams(&def))) {
        gDW->CreateCustomRenderingParams(def->GetGamma(), def->GetEnhancedContrast(), 0.f, DWRITE_PIXEL_GEOMETRY_FLAT,
                                         DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, &gTextParams);
        def->Release();
    }
    return true;
}
static bool TextTarget() {
    if (gTextRT) return true;
    if (!TextInit()) return false;
    if (!gD2D && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &gD2D))) { gD2D = nullptr; return false; }
    // software: the boxes are tiny, and a GPU target would mean a readback per string
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    if (FAILED(gD2D->CreateDCRenderTarget(&p, &gTextRT))) { gTextRT = nullptr; return false; }
    gTextRT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (gTextParams) gTextRT->SetTextRenderingParams(gTextParams);
    gTextRT->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 1), &gTextBrush);
    return true;
}

static bool HasFont(const wchar_t* family) {
    IDWriteFontCollection* fc = nullptr;
    if (!TextInit() || FAILED(gDW->GetSystemFontCollection(&fc))) return false;
    UINT32 idx; BOOL ok = FALSE;
    fc->FindFamilyName(family, &idx, &ok);
    fc->Release();
    return ok != FALSE;
}
// fam 0 = text, 1 = semibold; px is in device pixels (the targets run at 96 DPI, so DIPs are pixels)
static TFont* GetFont(int fam, float px) {
    px = std::max(1.f, roundf(px));   // whole-pixel sizes hint cleanly; fractional ones look soft
    for (auto* e : gFonts) if (e->fam == fam && fabsf(e->px - px) < 0.01f) return e;
    TFont* f = new TFont{ fam, px, nullptr };
    if (TextInit()) {
        const wchar_t* name = !gCfg.font.empty() && HasFont(gCfg.font.c_str()) ? gCfg.font.c_str()
                            : HasFont(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";   // the first is Windows 11's
        gDW->CreateTextFormat(name, nullptr, fam ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                              DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"", &f->fmt);
        if (f->fmt) {
            f->fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (!gEllipsis) gDW->CreateEllipsisTrimmingSign(f->fmt, &gEllipsis);
            DWRITE_TRIMMING tr = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            f->fmt->SetTrimming(&tr, gEllipsis);
        }
    }
    gFonts.push_back(f);
    return f;
}
static TFont* Small() { return GetFont(0, S(theme::kSmall)); }
static TFont* SmallStrong() { return GetFont(1, S(theme::kSmall)); }
static TFont* Body() { return GetFont(0, S(theme::kBody)); }
static TFont* BodyStrong() { return GetFont(1, S(theme::kBody)); }
static void ClearFonts() {
    for (auto* e : gFonts) { SafeRelease(e->fmt); delete e; }
    gFonts.clear();
    SafeRelease(gEllipsis);   // made from one of the formats; rebuilt with the next one
}
static void TextShutdown() {
    ClearFonts();
    SafeRelease(gTextBrush); SafeRelease(gTextRT); SafeRelease(gTextParams); SafeRelease(gD2D); SafeRelease(gDW);
}

static IDWriteTextLayout* Layout(const wstring& s, TFont* f, float w, float h) {
    IDWriteTextLayout* l = nullptr;
    if (f && f->fmt && gDW) gDW->CreateTextLayout(s.c_str(), (UINT32)s.size(), f->fmt, std::max(w, 0.f), std::max(h, 0.f), &l);
    return l;
}

static void AddRound(GraphicsPath& p, const RectF& r, float rad) {
    float d = std::min(rad * 2, std::min(r.Width, r.Height));
    if (d <= 0.5f) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}
static void FillRound(Graphics& g, const Brush* b, const RectF& r, float rad) { GraphicsPath p; AddRound(p, r, rad); g.FillPath(b, &p); }
static void FillRound(Graphics& g, Color c, const RectF& r, float rad) { SolidBrush b(c); FillRound(g, &b, r, rad); }

static void Txt(Graphics& g, const wstring& s, RectF r, TFont* f, const Color& c,
                StringAlignment ha = StringAlignmentNear, StringAlignment va = StringAlignmentCenter) {
    if (s.empty() || !gTextSurf || !gTextSurf->dc || !TextTarget()) return;
    Matrix m; g.GetTransform(&m);   // Direct2D doesn't know about g's offset
    r.Offset(m.OffsetX(), m.OffsetY());
    // the text's box, in whole pixels and clipped to the surface; D2D only copies this much in and out
    RECT bx = { (LONG)floorf(r.X), (LONG)floorf(r.Y), (LONG)ceilf(r.GetRight()), (LONG)ceilf(r.GetBottom()) };
    bx.left = std::max(bx.left, 0L); bx.top = std::max(bx.top, 0L);
    bx.right = std::min(bx.right, (LONG)gTextSurf->w); bx.bottom = std::min(bx.bottom, (LONG)gTextSurf->h);
    if (bx.right <= bx.left || bx.bottom <= bx.top) return;
    IDWriteTextLayout* l = Layout(s, f, roundf(r.Width), roundf(r.Height));
    if (!l) return;
    l->SetTextAlignment(ha == StringAlignmentCenter ? DWRITE_TEXT_ALIGNMENT_CENTER : ha == StringAlignmentFar ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    l->SetParagraphAlignment(va == StringAlignmentCenter ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : va == StringAlignmentFar ? DWRITE_PARAGRAPH_ALIGNMENT_FAR : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    // centring can leave the line at a half pixel; snap its top to the pixel grid so the baseline is crisp
    DWRITE_TEXT_METRICS tm = {};
    float oy = roundf(r.Y);
    if (SUCCEEDED(l->GetMetrics(&tm))) oy += roundf(tm.top) - tm.top;
    g.Flush(FlushIntentionSync);   // GDI+ must finish what is under the text first
    if (FAILED(gTextRT->BindDC(gTextSurf->dc, &bx))) { l->Release(); return; }
    gTextRT->BeginDraw();
    gTextBrush->SetColor(D2D1::ColorF(c.GetR() / 255.f, c.GetG() / 255.f, c.GetB() / 255.f, c.GetA() / 255.f));
    gTextRT->DrawTextLayout(D2D1::Point2F(roundf(r.X) - bx.left, oy - bx.top), l, gTextBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    if (gTextRT->EndDraw() == D2DERR_RECREATE_TARGET) { SafeRelease(gTextBrush); SafeRelease(gTextRT); }
    l->Release();
}
static float TextWidth(const wstring& s, TFont* f) {
    IDWriteTextLayout* l = Layout(s, f, 100000.f, 1000.f);
    if (!l) return 0;
    DWRITE_TEXT_METRICS tm = {};
    l->GetMetrics(&tm);
    l->Release();
    return ceilf(tm.widthIncludingTrailingWhitespace);
}
static float TextWidth(Graphics&, const wstring& s, TFont* f) { return TextWidth(s, f); }

// ------------------------------------------------------------------ vector icons (Fluent UI System Icons)
static GraphicsPath* gIcoPaths[I_COUNT];
// The generated path data only uses absolute M, L, H, V, C and Z (checked by tools\gen-icons.ps1).
static GraphicsPath* IcoPath(int id) {
    if (gIcoPaths[id]) return gIcoPaths[id];
    auto* p = new GraphicsPath(FillModeWinding);
    const char* s = kIcoPath[id];
    float cx = 0, cy = 0, sx = 0, sy = 0;
    char cmd = 0;
    auto num = [&](float& v) {
        while (*s == ' ' || *s == ',') s++;
        if (!*s || !(isdigit((unsigned char)*s) || *s == '-' || *s == '.')) return false;
        char* e;
        v = strtof(s, &e);
        s = e;
        return true;
    };
    for (;;) {
        while (*s == ' ') s++;
        if (!*s) break;
        if (isalpha((unsigned char)*s)) cmd = *s++;
        float x, y, x1, y1, x2, y2;
        if (cmd == 'M') { if (!num(x) || !num(y)) break; p->StartFigure(); cx = sx = x; cy = sy = y; cmd = 'L'; }
        else if (cmd == 'L') { if (!num(x) || !num(y)) break; p->AddLine(cx, cy, x, y); cx = x; cy = y; }
        else if (cmd == 'H') { if (!num(x)) break; p->AddLine(cx, cy, x, cy); cx = x; }
        else if (cmd == 'V') { if (!num(y)) break; p->AddLine(cx, cy, cx, y); cy = y; }
        else if (cmd == 'C') { if (!num(x1) || !num(y1) || !num(x2) || !num(y2) || !num(x) || !num(y)) break; p->AddBezier(cx, cy, x1, y1, x2, y2, x, y); cx = x; cy = y; }
        else if (cmd == 'Z') { p->CloseFigure(); cx = sx; cy = sy; cmd = 0; }
        else break;
    }
    return gIcoPaths[id] = p;
}
// box should sit on whole pixels: the icons are drawn on a 20px grid and are crispest at 20px multiples
static void DrawIco(Graphics& g, int id, const RectF& box, const Color& c) {
    GraphicsPath* p = IcoPath(id)->Clone();
    Matrix m(box.Width / 20.f, 0, 0, box.Height / 20.f, box.X, box.Y);
    p->Transform(&m);
    SolidBrush b(c);
    g.FillPath(&b, p);
    delete p;
}
static RectF IcoBox(float cx, float cy, float size) { return RectF(R(cx - size / 2), R(cy - size / 2), size, size); }
static int SignalIco(int q) { return q >= 75 ? I_Wifi1 : q >= 50 ? I_Wifi2 : q >= 25 ? I_Wifi3 : I_Wifi4; }
// Wi-Fi bars the Windows way: the full fan faint, the current strength on top
static void DrawSignal(Graphics& g, int quality, const RectF& box, const Color& c) {
    DrawIco(g, I_Wifi1, box, Color((BYTE)(c.GetA() * 0.32f), c.GetR(), c.GetG(), c.GetB()));
    DrawIco(g, SignalIco(quality), box, c);
}

// ------------------------------------------------------------------ bitmaps
static Bitmap* FromHBITMAP(HBITMAP hb) {
    BITMAP bm;
    if (!GetObjectW(hb, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmHeight == 0) return nullptr;
    int w = bm.bmWidth, h = abs(bm.bmHeight);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    vector<BYTE> px((size_t)w * h * 4);
    HDC dc = GetDC(nullptr);
    int ok = GetDIBits(dc, hb, 0, h, px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (!ok) return nullptr;
    bool anyAlpha = false, straight = false;
    for (size_t i = 0; i < px.size(); i += 4) {
        BYTE a = px[i + 3];
        if (a) anyAlpha = true;
        if (px[i] > a || px[i + 1] > a || px[i + 2] > a) straight = true;
    }
    if (!anyAlpha) for (size_t i = 0; i < px.size(); i += 4) px[i + 3] = 255;
    else if (straight)
        for (size_t i = 0; i < px.size(); i += 4) {
            unsigned a = px[i + 3];
            px[i] = (BYTE)(px[i] * a / 255); px[i + 1] = (BYTE)(px[i + 1] * a / 255); px[i + 2] = (BYTE)(px[i + 2] * a / 255);
        }
    Bitmap* b = new Bitmap(w, h, PixelFormat32bppPARGB);
    BitmapData d; Rect r(0, 0, w, h);
    if (b->LockBits(&r, ImageLockModeWrite, PixelFormat32bppPARGB, &d) == Ok) {
        for (int y = 0; y < h; y++) memcpy((BYTE*)d.Scan0 + (size_t)y * d.Stride, px.data() + (size_t)y * w * 4, (size_t)w * 4);
        b->UnlockBits(&d);
    }
    return b;
}
static Bitmap* FromHICON(HICON hi) {
    ICONINFO ii;
    if (!hi || !GetIconInfo(hi, &ii)) return nullptr;
    Bitmap* b = ii.hbmColor ? FromHBITMAP(ii.hbmColor) : nullptr;
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return b;
}
// Asks the shell for the icon at exactly the size we draw it, so Windows picks the right frame
// (a hand-drawn 48px one for 44px, the 256px one for larger) instead of us rescaling twice.
static Bitmap* ShellIcon(const wstring& parsing, int px, bool allowThumb = false) {
    IShellItemImageFactory* f = nullptr;
    if (FAILED(SHCreateItemFromParsingName(parsing.c_str(), nullptr, IID_PPV_ARGS(&f)))) return nullptr;
    HBITMAP hb = nullptr; SIZE sz = { px, px };
    HRESULT hr = E_FAIL;
    if (allowThumb) hr = f->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_INCACHEONLY, &hb);
    if (FAILED(hr)) hr = f->GetImage(sz, SIIGBF_ICONONLY, &hb);
    Bitmap* out = nullptr;
    if (SUCCEEDED(hr) && hb) { out = FromHBITMAP(hb); DeleteObject(hb); }
    f->Release();
    return out;
}
static Bitmap* TrashBitmap(bool full, int px) {
    SHSTOCKICONINFO si = { sizeof si };
    if (FAILED(SHGetStockIconInfo(full ? SIID_RECYCLERFULL : SIID_RECYCLER, SHGSI_ICONLOCATION, &si))) return nullptr;
    HICON hi = nullptr;
    Bitmap* b = nullptr;
    if (SHDefExtractIconW(si.szPath, si.iIcon, 0, &hi, nullptr, MAKELONG(px, px)) == S_OK && hi) { b = FromHICON(hi); DestroyIcon(hi); }
    return b;
}

// Packaged (Store / MSIX) apps: the shell hands out the "plated" tile, the logo on a solid square, which nothing
// else in the dock looks like. The taskbar uses the transparent altform-unplated (or lightunplated) art instead.
static const PROPERTYKEY PK_PackageInstallPath = { { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } }, 15 };
static const PROPERTYKEY PK_TileSmallLogoPath = { { 0x86D40B4D, 0x9069, 0x443C, { 0x81, 0x9A, 0x2A, 0x54, 0x09, 0x0D, 0xCC, 0xEC } }, 2 };
static Bitmap* UnplatedIcon(const wstring& parsing, int px) {
    IShellItem2* si = nullptr;
    if (FAILED(SHCreateItemFromParsingName(parsing.c_str(), nullptr, IID_PPV_ARGS(&si)))) return nullptr;
    wstring logo, root;
    PWSTR s;
    if (SUCCEEDED(si->GetString(PK_TileSmallLogoPath, &s))) { logo = s; CoTaskMemFree(s); }
    if (SUCCEEDED(si->GetString(PK_PackageInstallPath, &s))) { root = s; CoTaskMemFree(s); }
    si->Release();
    if (logo.empty()) return nullptr;
    if (PathIsRelativeW(logo.c_str())) { if (root.empty()) return nullptr; logo = root + L"\\" + logo; }
    size_t slash = logo.find_last_of(L"\\/"), dot = logo.rfind(L'.');
    if (slash == wstring::npos || dot == wstring::npos || dot < slash) return nullptr;
    wstring dir = logo.substr(0, slash + 1), stem = logo.substr(slash + 1, dot - slash - 1);
    // e.g. Square44x44Logo.targetsize-48_altform-unplated.png; take the smallest frame >= px, else the largest
    auto pick = [&](const wchar_t* form) {
        wstring best; int bestN = 0;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + stem + L".*" + form + L"*.png").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return best;
        do {
            const wchar_t* t = wcsstr(fd.cFileName, L"targetsize-");
            if (!t) continue;
            int n = _wtoi(t + 11);
            if (n <= 0) continue;
            bool better = best.empty() || (n >= px ? (bestN < px || n < bestN) : (bestN < px && n > bestN));
            if (better) { best = dir + fd.cFileName; bestN = n; }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return best;
    };
    wstring file = gDark ? L"" : pick(L"altform-lightunplated");
    if (file.empty()) file = pick(L"altform-unplated");
    if (file.empty()) return nullptr;
    Bitmap src(file.c_str());
    if (src.GetLastStatus() != Ok || !src.GetWidth()) return nullptr;
    Bitmap* b = new Bitmap(px, px, PixelFormat32bppPARGB);
    Graphics g(b);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.DrawImage(&src, Rect(0, 0, px, px), 0, 0, (INT)src.GetWidth(), (INT)src.GetHeight(), UnitPixel);
    return b;
}

// Bounding box of the visible art (alpha > 20)
static bool ArtBox(Bitmap* b, Rect& box) {
    int w = (int)b->GetWidth(), h = (int)b->GetHeight(), x0 = w, y0 = h, x1 = -1, y1 = -1;
    BitmapData d; Rect r(0, 0, w, h);
    if (b->LockBits(&r, ImageLockModeRead, PixelFormat32bppPARGB, &d) != Ok) return false;
    for (int y = 0; y < h; y++) {
        const BYTE* row = (const BYTE*)d.Scan0 + (size_t)y * d.Stride;
        for (int x = 0; x < w; x++) if (row[x * 4 + 3] > 20) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    }
    b->UnlockBits(&d);
    if (x1 < 0) return false;
    box = Rect(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    return true;
}

static Bitmap* LoadDockIcon(const wstring& src, int px) {
    if (src == L"trash:0" || src == L"trash:1") return TrashBitmap(src[6] == L'1', px);
    if (StartsWithI(src, kAppsFolder)) if (Bitmap* b = UnplatedIcon(src, px)) return b;
    return ShellIcon(src, px);
}

// Icons whose art runs edge to edge (Discord, Brave, ...) look bigger and heavier than Windows' own, which leave
// a margin. Those are fetched again a little smaller, so the shell still picks and scales the frame (no blur from
// us), and every dock icon is centred on its art, so narrow shapes aren't off-centre.
static const float kArtMax = 0.84f;   // art may fill at most this much of the icon box (matches the Start logo)
static Bitmap* FitIcon(const wstring& src, int px) {
    Bitmap* b = LoadDockIcon(src, px);
    if (!b || px < 24) return b;   // small list icons stay as they are
    Rect a;
    if (!ArtBox(b, a)) return b;
    int span = std::max(a.Width, a.Height), limit = (int)floorf(px * kArtMax);
    if (span > limit) {
        int inner = (int)floorf(px * (float)limit / span);
        Bitmap* s = inner >= 16 ? LoadDockIcon(src, inner) : nullptr;
        Rect sa;
        if (s && ArtBox(s, sa)) { delete b; b = s; a = sa; }
        else delete s;
    }
    int ox = (px - a.Width) / 2 - a.X, oy = (px - a.Height) / 2 - a.Y;
    if (!ox && !oy && (int)b->GetWidth() == px && (int)b->GetHeight() == px) return b;
    Bitmap* out = new Bitmap(px, px, PixelFormat32bppPARGB);
    {
        Graphics g(out);
        g.Clear(Color(0, 0, 0, 0));
        g.DrawImage(b, Rect(ox, oy, (INT)b->GetWidth(), (INT)b->GetHeight()), 0, 0, (INT)b->GetWidth(), (INT)b->GetHeight(), UnitPixel);
    }
    delete b;
    return out;
}

static std::map<wstring, Bitmap*> gIconCache;   // "px|source"
static Bitmap* CachedIcon(const wstring& src, int px) {
    wstring k = std::to_wstring(px) + L"|" + src;
    auto it = gIconCache.find(k);
    if (it != gIconCache.end()) return it->second;
    Bitmap* b = FitIcon(src, px);
    gIconCache[k] = b;
    return b;
}

// Draws pixel-for-pixel when the bitmap already has the target size (no resampling blur).
static void DrawBitmapAt(Graphics& g, Bitmap* b, float cx, float cy, float size, bool dim = false) {
    float bw = (float)b->GetWidth(), bh = (float)b->GetHeight();
    float k = std::min(size / bw, size / bh);
    ImageAttributes ia;
    ColorMatrix cm = { { { 0.68f, 0, 0, 0, 0 }, { 0, 0.68f, 0, 0, 0 }, { 0, 0, 0.68f, 0, 0 }, { 0, 0, 0, 1, 0 }, { 0, 0, 0, 0, 1 } } };
    if (dim) ia.SetColorMatrix(&cm);
    if (fabsf(k - 1) < 0.01f) {
        int x = (int)lroundf(cx - bw / 2), y = (int)lroundf(cy - bh / 2);
        g.SetInterpolationMode(InterpolationModeNearestNeighbor);
        g.DrawImage(b, Rect(x, y, (INT)bw, (INT)bh), 0, 0, (INT)bw, (INT)bh, UnitPixel, dim ? &ia : nullptr);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    } else {
        float w = bw * k, h = bh * k;
        g.DrawImage(b, RectF(cx - w / 2, cy - h / 2, w, h), 0, 0, bw, bh, UnitPixel, dim ? &ia : nullptr);
    }
}

static int gTrashState = -1;
static void RefreshTrash() {
    SHQUERYRBINFO q = { sizeof q };
    gTrashState = SUCCEEDED(SHQueryRecycleBinW(nullptr, &q)) && q.i64NumItems > 0;
}

// ------------------------------------------------------------------ app identity
static wstring DisplayName(const wstring& parsing) {
    IShellItem* si; wstring r;
    if (SUCCEEDED(SHCreateItemFromParsingName(parsing.c_str(), nullptr, IID_PPV_ARGS(&si)))) {
        PWSTR n;
        if (SUCCEEDED(si->GetDisplayName(SIGDN_NORMALDISPLAY, &n))) { r = n; CoTaskMemFree(n); }
        si->Release();
    }
    return r;
}
static wstring ExeDescription(const wstring& exe) {
    IShellItem2* si; wstring r;
    if (SUCCEEDED(SHCreateItemFromParsingName(exe.c_str(), nullptr, IID_PPV_ARGS(&si)))) {
        PWSTR n;
        if (SUCCEEDED(si->GetString(PK_FileDescription, &n))) { r = n; CoTaskMemFree(n); }
        si->Release();
    }
    if (r.empty()) { r = PathFindFileNameW(exe.c_str()); size_t d = r.rfind(L'.'); if (d != wstring::npos) r.resize(d); }
    return r;
}

struct PinInfo { bool ok = false, folder = false; wstring aumid, target, name, path; };
static std::map<wstring, PinInfo> gPinCache;

static void ReadShortcut(const wstring& lnk, PinInfo& p) {
    IShellLinkW* sl;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return;
    IPersistFile* pf;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
        if (SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ))) {
            wchar_t t[MAX_PATH] = {};
            if (SUCCEEDED(sl->GetPath(t, MAX_PATH, nullptr, 0)) && *t) p.target = t;
            IPropertyStore* ps;
            if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&ps)))) {
                PROPVARIANT v; PropVariantInit(&v);
                if (SUCCEEDED(ps->GetValue(PK_AppUserModelId, &v)) && v.vt == VT_LPWSTR && v.pwszVal) p.aumid = v.pwszVal;
                PropVariantClear(&v);
                ps->Release();
            }
        }
        pf->Release();
    }
    sl->Release();
}

static const PinInfo& ResolvePin(const wstring& pin) {
    auto f = gPinCache.find(pin);
    if (f != gPinCache.end()) return f->second;
    PinInfo p; p.path = pin;
    if (StartsWithI(pin, kAppsFolder)) {
        p.aumid = pin.substr(wcslen(kAppsFolder));
        p.name = DisplayName(pin);
        p.ok = !p.name.empty();
    } else if (GetFileAttributesW(pin.c_str()) != INVALID_FILE_ATTRIBUTES) {
        p.ok = true;
        if (IsDir(pin)) p.folder = true;
        else if (HasExt(pin, L".lnk")) {
            ReadShortcut(pin, p);
            if (!p.target.empty() && IsDir(p.target)) { p.folder = true; p.path = p.target; }
        } else p.target = pin;
        p.name = HasExt(pin, L".exe") ? ExeDescription(pin) : DisplayName(pin);
    }
    return gPinCache[pin] = p;
}

struct WinInfo { wstring aumid, exe; DWORD pid = 0; };
static std::map<HWND, WinInfo> gWinCache;

static wstring ProcessPath(DWORD pid) {
    wstring r;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t b[MAX_PATH * 2]; DWORD n = ARRAYSIZE(b);
        if (QueryFullProcessImageNameW(p, 0, b, &n)) r = b;
        CloseHandle(p);
    }
    return r;
}
static wstring ProcessAumid(DWORD pid) {
    wstring r;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t b[APPLICATION_USER_MODEL_ID_MAX_LENGTH]; UINT32 n = ARRAYSIZE(b);
        if (GetApplicationUserModelId(p, &n, b) == ERROR_SUCCESS) r = b;
        CloseHandle(p);
    }
    return r;
}
static BOOL CALLBACK FindCoreWindow(HWND h, LPARAM lp) {
    wchar_t c[64];
    GetClassNameW(h, c, 64);
    if (!wcscmp(c, L"Windows.UI.Core.CoreWindow")) { *(HWND*)lp = h; return FALSE; }
    return TRUE;
}
static WinInfo GetWinInfo(HWND h) {
    auto f = gWinCache.find(h);
    if (f != gWinCache.end()) return f->second;
    WinInfo w;
    IPropertyStore* ps;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(&ps)))) {
        PROPVARIANT v; PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PK_AppUserModelId, &v)) && v.vt == VT_LPWSTR && v.pwszVal) w.aumid = v.pwszVal;
        PropVariantClear(&v);
        ps->Release();
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    bool cacheable = true;
    wchar_t c[64];
    GetClassNameW(h, c, 64);
    if (!wcscmp(c, L"ApplicationFrameWindow")) {
        // UWP: the frame belongs to ApplicationFrameHost; the app lives in the hosted CoreWindow
        HWND core = nullptr;
        EnumChildWindows(h, FindCoreWindow, (LPARAM)&core);
        if (core) GetWindowThreadProcessId(core, &pid); else cacheable = false;
    }
    w.pid = pid;
    w.exe = ProcessPath(pid);
    if (w.aumid.empty()) w.aumid = ProcessAumid(pid);
    if (cacheable) gWinCache[h] = w;
    return w;
}

static bool IsTaskWindow(HWND h) {
    if (!IsWindowVisible(h)) return false;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (!(ex & WS_EX_APPWINDOW)) {
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        if (GetWindow(h, GW_OWNER)) return false;
    }
    int cloaked = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    if (cloaked) return false;
    if (GetWindowTextLengthW(h) == 0) return false;
    wchar_t c[64];
    GetClassNameW(h, c, 64);
    if (!wcscmp(c, L"Progman") || !wcscmp(c, L"WorkerW") || !wcscmp(c, L"Shell_TrayWnd") || !wcscmp(c, L"Windows.UI.Core.CoreWindow")) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid != gSelfPid;
}

static std::map<DWORD, DWORD> gParents;
static bool gParentsValid;
static DWORD ParentPid(DWORD pid) {
    if (!gParentsValid) {
        gParents.clear();
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W pe = { sizeof pe };
        if (s != INVALID_HANDLE_VALUE) {
            if (Process32FirstW(s, &pe)) do gParents[pe.th32ProcessID] = pe.th32ParentProcessID; while (Process32NextW(s, &pe));
            CloseHandle(s);
        }
        gParentsValid = true;
    }
    auto f = gParents.find(pid);
    return f == gParents.end() ? 0 : f->second;
}

// ------------------------------------------------------------------ model
enum Kind { KStart, KApp, KSep, KFolder, KTrash, KNet, KBt, KSound, KTray, KClock };
static bool IsCtl(Kind k) { return k >= KNet && k <= KTray; }
struct Item {
    Kind kind = KApp;
    int pin = -1;
    wstring key, aumid, exe, launch, name, iconSrc;
    Bitmap* fallback = nullptr;   // icon from the window itself, when the shell has none
    vector<HWND> wins;
    bool active = false, attention = false;
    float pos = 0, len = 0, hit0 = 0, hit1 = 0, zoom = 1;   // along the dock, from its start (top or left)
    double bounce = 0;
    int order = 0;
};
static vector<Item> gItems;
static std::set<HWND> gAttention;

struct AppMeta { wstring name, launch, iconSrc; Bitmap* fallback = nullptr; };
static std::map<wstring, AppMeta> gMeta;
static std::map<wstring, Bitmap*> gWndIcons;   // owned fallbacks

static const AppMeta& MetaFor(const WinInfo& w, HWND sample, const wstring& key) {
    auto f = gMeta.find(key);
    if (f != gMeta.end()) return f->second;
    AppMeta m;
    if (!w.aumid.empty()) {
        wstring p = kAppsFolder + w.aumid;
        wstring n = DisplayName(p);
        if (!n.empty()) { m.name = n; m.launch = p; m.iconSrc = p; }
    }
    if (m.launch.empty() && !w.exe.empty()) { m.launch = w.exe; m.name = ExeDescription(w.exe); m.iconSrc = w.exe; }
    if (m.iconSrc.empty() || !CachedIcon(m.iconSrc, 32)) {
        DWORD_PTR r = 0;
        SendMessageTimeoutW(sample, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 60, &r);
        HICON hi = r ? (HICON)r : (HICON)GetClassLongPtrW(sample, GCLP_HICON);
        if (Bitmap* b = FromHICON(hi)) { m.fallback = b; gWndIcons[key] = b; m.iconSrc.clear(); }
    }
    if (m.name.empty()) { wchar_t t[256]; GetWindowTextW(sample, t, 256); m.name = t; }
    return gMeta[key] = m;
}

// Same exe, or the same file name below the pinned exe's folder: Squirrel apps (Discord, Slack...)
// pin a stub like Discord\Discord.exe but run from Discord\app-1.2.3\Discord.exe.
static bool SameAppExe(const wstring& pinned, const wstring& exe) {
    if (pinned.empty() || exe.empty()) return false;
    if (EqI(pinned, exe)) return true;
    const wchar_t* pf = PathFindFileNameW(pinned.c_str());
    if (_wcsicmp(pf, PathFindFileNameW(exe.c_str()))) return false;
    wstring dir(pinned.c_str(), pf - pinned.c_str());
    return dir.size() > 3 && StartsWithI(exe, dir.c_str());
}

static int MatchPinned(const WinInfo& w, size_t pinnedEnd) {
    for (size_t i = 0; i < pinnedEnd; i++) {
        const Item& it = gItems[i];
        if (it.kind != KApp) continue;
        if (EqI(it.aumid, w.aumid)) return (int)i;
        // same exe only counts when the AUMIDs don't disagree (keeps browser PWAs separate)
        if (SameAppExe(it.exe, w.exe) && (it.aumid.empty() || w.aumid.empty())) return (int)i;
    }
    // helper processes (e.g. steamwebhelper.exe) belong to the app that started them
    DWORD pid = w.pid;
    for (int depth = 0; depth < 2; depth++) {
        pid = ParentPid(pid);
        if (!pid) break;
        wstring pe = ProcessPath(pid);
        if (pe.empty() || StartsWithI(pe, L"C:\\Windows\\")) break;
        for (size_t i = 0; i < pinnedEnd; i++)
            if (gItems[i].kind == KApp && EqI(gItems[i].exe, pe)) return (int)i;
    }
    return -1;
}

static BOOL CALLBACK EnumTop(HWND h, LPARAM lp) {
    if (IsTaskWindow(h)) ((vector<HWND>*)lp)->push_back(h);
    return TRUE;
}

static void Layout();
static int BasePx();
static int ZoomPx();

static void RebuildModel() {
    vector<Item> old;
    old.swap(gItems);
    gParentsValid = false;
    auto add = [&](Item it) {
        for (auto& o : old)
            if (o.kind == it.kind && o.key == it.key) { it.zoom = o.zoom; it.bounce = o.bounce; break; }
        gItems.push_back(std::move(it));
    };
    { Item s; s.kind = KStart; s.key = L"start"; s.name = L"Start"; add(s); }
    for (int i = 0; i < (int)gCfg.pins.size(); i++) {
        const PinInfo& p = ResolvePin(gCfg.pins[i]);
        if (!p.ok || p.folder) continue;
        Item it; it.kind = KApp; it.pin = i; it.key = L"pin:" + gCfg.pins[i];
        it.aumid = p.aumid; it.exe = p.target; it.launch = gCfg.pins[i]; it.name = p.name; it.iconSrc = gCfg.pins[i];
        add(it);
    }
    size_t pinnedEnd = gItems.size();

    vector<HWND> wins;
    EnumWindows(EnumTop, (LPARAM)&wins);
    for (auto it = gWinCache.begin(); it != gWinCache.end();) it = IsWindow(it->first) ? std::next(it) : gWinCache.erase(it);
    vector<Item> running;
    for (HWND h : wins) {
        WinInfo w = GetWinInfo(h);
        int m = MatchPinned(w, pinnedEnd);
        if (m >= 0) { gItems[m].wins.push_back(h); continue; }
        wstring key = w.aumid.empty() ? w.exe : w.aumid;
        if (key.empty()) continue;
        CharLowerBuffW(&key[0], (DWORD)key.size());
        key = L"run:" + key;
        auto r = std::find_if(running.begin(), running.end(), [&](const Item& x) { return x.key == key; });
        if (r == running.end()) {
            const AppMeta& am = MetaFor(w, h, key);
            Item it; it.kind = KApp; it.key = key; it.aumid = w.aumid; it.exe = w.exe;
            it.launch = am.launch; it.name = am.name; it.iconSrc = am.iconSrc; it.fallback = am.fallback;
            running.push_back(it);
            r = running.end() - 1;
        }
        r->wins.push_back(h);
    }
    for (auto& it : running) {
        it.order = INT_MAX;
        for (size_t k = 0; k < old.size(); k++) if (old[k].key == it.key) { it.order = (int)k; break; }
    }
    std::stable_sort(running.begin(), running.end(), [](const Item& a, const Item& b) { return a.order < b.order; });
    if (!running.empty()) {
        Item s; s.kind = KSep; s.key = L"sep:run"; add(s);
        for (auto& it : running) add(it);
    }
    { Item s; s.kind = KSep; s.key = L"sep:stacks"; add(s); }
    for (int i = 0; i < (int)gCfg.pins.size(); i++) {
        const PinInfo& p = ResolvePin(gCfg.pins[i]);
        if (!p.ok || !p.folder) continue;
        Item it; it.kind = KFolder; it.pin = i; it.key = L"pin:" + gCfg.pins[i];
        it.launch = p.path; it.name = p.name; it.iconSrc = p.path;
        add(it);
    }
    { Item t; t.kind = KTrash; t.key = L"trash"; t.name = L"Recycle Bin"; t.iconSrc = gTrashState > 0 ? L"trash:1" : L"trash:0"; add(t); }
    { Item s; s.kind = KSep; s.key = L"sep:controls"; add(s); }
    { Item c; c.kind = KNet; c.key = L"net"; add(c); }
    { Item c; c.kind = KBt; c.key = L"bt"; add(c); }
    { Item c; c.kind = KSound; c.key = L"sound"; add(c); }
    { Item c; c.kind = KTray; c.key = L"tray"; add(c); }
    { Item c; c.kind = KClock; c.key = L"clock"; add(c); }

    for (auto a = gAttention.begin(); a != gAttention.end();) a = IsWindow(*a) ? std::next(a) : gAttention.erase(a);
    HWND fg = GetForegroundWindow();
    HWND fgRoot = fg ? GetAncestor(fg, GA_ROOTOWNER) : nullptr;
    for (auto& it : gItems)
        for (HWND h : it.wins) {
            if (h == fg || h == fgRoot) it.active = true;
            if (gAttention.count(h)) it.attention = true;
        }
    Layout();
    // warm both sizes now so the first hover never stalls on an icon extraction
    for (auto& it : gItems)
        if (!it.iconSrc.empty()) { CachedIcon(it.iconSrc, BasePx()); if (gCfg.hoverZoom > 100) CachedIcon(it.iconSrc, ZoomPx()); }
}

// ------------------------------------------------------------------ screens
// One dock serves every screen: each has its own invisible trigger strip on the chosen edge, and the dock comes out
// on the screen whose strip was pushed. So extra screens cost one tiny window each, not another dock.
struct Screen {
    HMONITOR mon = nullptr;
    RECT rc = {};
    float dpi = 1, scale = 1;   // scale: dpi times the chosen size
    bool inner = false;   // another screen continues past the dock's edge, so the pointer doesn't stop there
    HWND edge = nullptr;  // trigger strip
};
static vector<Screen> gScreens;   // the primary one first; only that one when "Show on every screen" is off
static int gCur;                  // the screen the dock is on, or was last
static HWND MakeEdge(int screen);
static void DestroyEdge(HWND h);

static BOOL CALLBACK AddScreen(HMONITOR m, HDC, LPRECT, LPARAM lp) {
    auto& v = *(vector<Screen>*)lp;
    MONITORINFO mi = { sizeof mi };
    if (!GetMonitorInfoW(m, &mi)) return TRUE;
    bool primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    if (!primary && !gCfg.allScreens) return TRUE;
    Screen s;
    s.mon = m; s.rc = mi.rcMonitor;
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    s.dpi = dx / 96.f;
    s.scale = s.dpi * gCfg.size / 100.f;
    v.insert(primary ? v.begin() : v.end(), s);
    return TRUE;
}
static vector<Screen> ReadScreens() {
    vector<Screen> v;
    EnumDisplayMonitors(nullptr, nullptr, AddScreen, (LPARAM)&v);
    return v;
}
static void SelectScreen(int i) {
    gCur = i;
    gMon = gScreens[i].rc;
    gScale = gScreens[i].scale;
    gDpi = gScreens[i].dpi;
}
static bool ScreensChanged() {
    vector<Screen> now = ReadScreens();
    if (now.empty()) return false;
    return !std::equal(now.begin(), now.end(), gScreens.begin(), gScreens.end(),
                       [](const Screen& a, const Screen& b) { return EqualRect(&a.rc, &b.rc) && a.scale == b.scale; });
}
static void UpdateScreens() {
    vector<Screen> now = ReadScreens();
    if (now.empty()) return;   // every display is off or reconnecting: keep what we know until Windows reports again
    HMONITOR cur = gCur < (int)gScreens.size() ? gScreens[gCur].mon : nullptr;
    int sel = 0;
    for (int i = 0; i < (int)now.size(); i++) {
        now[i].edge = i < (int)gScreens.size() ? gScreens[i].edge : MakeEdge(i);
        if (now[i].mon == cur) sel = i;
    }
    for (size_t i = now.size(); i < gScreens.size(); i++) DestroyEdge(gScreens[i].edge);
    gScreens.swap(now);
    SelectScreen(sel);
}
static int ScreenOf(HMONITOR m) {   // -1: a screen the dock doesn't serve
    for (int i = 0; i < (int)gScreens.size(); i++) if (gScreens[i].mon == m) return i;
    return -1;
}
static int CursorScreen() {
    POINT pt; GetCursorPos(&pt);
    return std::max(0, ScreenOf(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)));
}

// ------------------------------------------------------------------ layout
static float gIcon, gTile, gMargin, gPanelW, gPanelH;   // gIcon: the icon box, gTile: the square it sits in
static RECT gPanelScr;   // panel rect on screen when fully shown
static RECT gLayerScr;   // the drawing layer around it: room for the shadow, labels and bouncing icons
static int BasePx() { return (int)gIcon; }
static int ZoomPx() { return (int)lroundf(gIcon * gCfg.hoverZoom / 100.f); }
static float PanelRadius() { return GlassRadius(); }

static float EdgeSpace(const Screen& s) { return (float)AlongLength(s.rc, gCfg.edge) - 24 * s.scale; }   // longest dock that fits

// The clock's two lines. AM/PM is left out when `maxW` is given and it would crowd the panel's sides.
static void ClockText(const SYSTEMTIME& st, float maxW, wstring& time, wstring& date) {
    wchar_t t[32] = {}, d[32] = {};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, t, 32);
    if (maxW > 0 && TextWidth(t, BodyStrong()) > maxW) GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS | TIME_NOTIMEMARKER, &st, nullptr, t, 32);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd d", d, 32, nullptr);
    time = t; date = d;
}
// Along the top or bottom the clock is as wide as its longest text, so the dock doesn't change size as time passes.
static float ClockWidth() {
    float w = 0;
    for (WORD day = 20; day < 27; day++) {   // every weekday, with two-digit dates and hours
        SYSTEMTIME st = {};
        st.wYear = 2026; st.wMonth = 9; st.wDay = day; st.wHour = day % 2 ? 10 : 22; st.wMinute = 58;
        wstring t, d;
        ClockText(st, 0, t, d);
        w = std::max({ w, TextWidth(t, BodyStrong()), TextWidth(d, Small()) });
    }
    return R(w + S(8));
}

static void PlaceEdges(float naturalLen) {   // naturalLen: the dock's unshrunk length at 100% scale
    for (Screen& s : gScreens) {
        int len = (int)(std::min(naturalLen * s.scale, EdgeSpace(s)) + 48 * s.scale);
        RECT beyond = BoxAtEdge(s.rc, gCfg.edge, -1, 1, len);
        s.inner = MonitorFromRect(&beyond, MONITOR_DEFAULTTONULL) != nullptr;
        // an outer edge stops the pointer, so 1 px is enough; between two screens it needs something to land on
        RECT r = BoxAtEdge(s.rc, gCfg.edge, 0, s.inner ? std::max(2, (int)(3 * s.scale)) : 1, len);
        SetWindowPos(s.edge, HWND_TOPMOST, r.left, r.top, Width(r), Height(r), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

static void Layout() {
    const bool column = IsColumn(gCfg.edge);
    float k = 1, pad = 0, len = 0, natural = 0;
    for (int pass = 0; pass < 2; pass++) {
        gIcon = R(S(theme::kIcon) * k);
        gTile = R(S(theme::kTile) * k);
        pad = R(S(theme::kPad) * k);
        const float gap = R(S(theme::kGap) * k);
        float at = pad;
        for (size_t i = 0; i < gItems.size(); i++) {
            Item& it = gItems[i];
            it.len = it.kind == KSep ? R(S(theme::kSep) * k) : it.kind == KClock && !column ? ClockWidth() : gTile;
            if (i) {
                gItems[i - 1].hit1 = at + gap / 2;
                at += gap;
                it.hit0 = at - gap / 2;
            } else it.hit0 = 0;
            it.pos = at;
            at += it.len;
        }
        len = R(at + pad);
        if (!gItems.empty()) gItems.back().hit1 = len;
        if (!pass) natural = len / gScale;
        float avail = EdgeSpace(gScreens[gCur]);
        if (len <= avail || pass) break;
        k = avail / len * 0.99f;   // too many items: shrink rather than overflow (a little more, for the rounding)
    }
    gMargin = R(S(theme::kMargin));
    gPanelScr = BoxAtEdge(gMon, gCfg.edge, (int)gMargin, (int)(gTile + 2 * pad), (int)len);
    gPanelW = (float)Width(gPanelScr);
    gPanelH = (float)Height(gPanelScr);
    // labels open away from the edge: beside a column they need their full width, over a row only their height,
    // but there they can also stick out past the ends of the dock
    gLayerScr = gPanelScr;
    Grow(gLayerScr, gCfg.edge, (int)gMargin);
    Grow(gLayerScr, Opposite(gCfg.edge), (int)S(column ? 320.f : 56.f));
    GrowAlong(gLayerScr, gCfg.edge, (int)S(column ? 20.f : 150.f));
    PlaceEdges(natural);
}
// the panel's corner inside the layer
static PointF PanelOrigin() { return PointF((float)(gPanelScr.left - gLayerScr.left), (float)(gPanelScr.top - gLayerScr.top)); }
static PointF ItemCentre(const Item& it, const PointF& panel) {
    float mid = it.pos + it.len / 2;
    return IsColumn(gCfg.edge) ? PointF(panel.X + gPanelW / 2, panel.Y + mid) : PointF(panel.X + mid, panel.Y + gPanelH / 2);
}
static int ItemMidOnScreen(const Item& it) { return AlongStart(gPanelScr, gCfg.edge) + (int)lroundf(it.pos + it.len / 2); }
// p moved towards the dock's screen edge (away from it when by < 0)
static PointF TowardsEdge(PointF p, float by) {
    (IsColumn(gCfg.edge) ? p.X : p.Y) += OutSign(gCfg.edge) * by;
    return p;
}
// A box centred on c, given its size along the dock and its size across it
static RectF AlignedBox(const PointF& c, float along, float across) {
    float w = IsColumn(gCfg.edge) ? across : along, h = IsColumn(gCfg.edge) ? along : across;
    return RectF(c.X - w / 2, c.Y - h / 2, w, h);
}

// ------------------------------------------------------------------ state
static bool gVisible, gFrameOn, gDirty, gTracking, gMenuOpen, gDragging, gShowPending, gSticky, gEntered;
static bool gByStart, gStartFocused, gFastHide;   // shown by Start/Search; which then had focus; hiding in a quick slide
static float gSlide = 0, gSlideTarget = 0;
static double gLastFrame, gLastInside, gPeekUntil;
static int gHover = -1, gPressed = -1, gShowScreen;   // gShowScreen: whose strip started the pending show
static vector<wstring> gDragFiles;

static NetState gNet;
static AudioState gAud;
static vector<WifiNetwork> gNets;
static vector<AudioDevice> gDevs;
static bool gNetStale = true, gAudStale = true;

static void Kick();
static void ClosePopup();

static float EaseOut(float t) { return 1 - powf(1 - t, 4); }
static POINT SlideBy() {   // how far the dock still is from its place, towards its edge
    float depth = IsColumn(gCfg.edge) ? gPanelW : gPanelH;
    int d = OutSign(gCfg.edge) * (int)lroundf((1 - EaseOut(gSlide)) * (depth + gMargin + S(18)));
    return IsColumn(gCfg.edge) ? POINT{ d, 0 } : POINT{ 0, d };
}

static float ZoomTarget(int i) {
    const Item& it = gItems[i];
    if (gCfg.hoverZoom <= 100 || i != gHover || gPressed == i) return 1;
    if (it.kind != KApp && it.kind != KStart && it.kind != KFolder && it.kind != KTrash) return 1;
    return gCfg.hoverZoom / 100.f;   // only the icon under the mouse; neighbours stay put
}

static void FreshStatus() {
    if (gNetStale) { gNet = NetGet(); gNetStale = false; }
    if (gAudStale) { gAud = AudioGet(); gAudStale = false; }
}

// ------------------------------------------------------------------ dock rendering
static Surface gDockSurf;

// GDI+ has no colour-emoji fallback: emoji in window titles would draw as empty boxes, so drop them.
static wstring CleanText(const wstring& s) {
    wstring r;
    for (wchar_t c : s) {
        if ((c >= 0xD800 && c <= 0xDFFF) || c == 0xFE0F || c == 0x200D || c == 0x20E3) continue;
        r += c;
    }
    size_t a = r.find_first_not_of(L" \u2022\u00B7|-");
    if (a == wstring::npos) return s;
    r.erase(0, a);
    while (!r.empty() && r.back() == L' ') r.pop_back();
    return r;
}

static wstring Plural(size_t n, const wchar_t* one, const wchar_t* many) { return std::to_wstring(n) + L" " + (n == 1 ? one : many); }
static wstring Speed(unsigned long long bps) {
    if (bps >= 1000000000ULL) return std::to_wstring(bps / 1000000000ULL) + L" Gbps";
    if (bps >= 1000000ULL) return std::to_wstring(bps / 1000000ULL) + L" Mbps";
    return L"";
}
static size_t VisibleTrayCount() {
    size_t n = 0;
    for (auto& t : TrayIcons()) if (!t.hidden) n++;
    return n;
}

static wstring LabelFor(const Item& it) {
    switch (it.kind) {
    case KStart: return L"Start";
    case KApp: return it.wins.size() > 1 ? it.name + L"  \u00B7  " + Plural(it.wins.size(), L"window", L"windows") : it.name;
    case KFolder: return it.name;
    case KTrash: return gTrashState ? L"Recycle Bin" : L"Recycle Bin (empty)";
    case KNet:
        if (gNet.ethernetUp) return L"Ethernet  \u00B7  connected";
        if (!gNet.hasWifi) return gNet.hasEthernet ? L"Ethernet  \u00B7  cable unplugged" : L"No network";
        if (!gNet.wifiOn) return L"Wi-Fi is off";
        return gNet.wifiConnected ? L"Wi-Fi  \u00B7  " + gNet.ssid : L"Wi-Fi  \u00B7  not connected";
    case KBt: { int b = RadioGet(RADIO_BT); return b == 1 ? L"Bluetooth on" : b == 0 ? L"Bluetooth off" : L"Bluetooth"; }
    case KSound:
        if (!gAud.ok) return L"No audio device";
        return gAud.muted ? L"Muted" : L"Volume " + std::to_wstring((int)lroundf(gAud.volume * 100)) + L"%  \u00B7  scroll to change";
    case KTray: return L"Background apps  \u00B7  " + std::to_wstring(VisibleTrayCount());
    case KClock: {
        SYSTEMTIME st; GetLocalTime(&st);
        wchar_t d[96] = {};
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &st, nullptr, d, 96, nullptr);
        return d;
    }
    default: return L"";
    }
}

static void DrawStartLogo(Graphics& g, float cx, float cy, float size, bool dim) {
    float L = R(size * 0.72f), gap = R(std::max(1.f, L * 0.07f)), q = (L - gap) / 2;
    float x0 = R(cx - L / 2), y0 = R(cy - L / 2);
    LinearGradientBrush br(PointF(x0, y0), PointF(x0 + L, y0 + L),
                           dim ? Color(255, 40, 140, 210) : Color(255, 80, 205, 255),
                           dim ? Color(255, 0, 70, 160) : Color(255, 0, 103, 214));
    for (int k = 0; k < 4; k++) FillRound(g, &br, RectF(x0 + (k % 2) * (q + gap), y0 + (k / 2) * (q + gap), q, q), q * 0.12f);
}

static void DrawClock(Graphics& g, const PointF& c, float w) {
    SYSTEMTIME st; GetLocalTime(&st);
    wstring t, d;
    // in a column AM/PM only shows when it leaves room on each side; a row makes room for it
    ClockText(st, IsColumn(gCfg.edge) ? w - S(theme::kPad) : 0, t, d);
    Txt(g, t, RectF(c.X - w / 2, c.Y - S(18), w, S(theme::kBodyLine)), BodyStrong(), Text(), StringAlignmentCenter);
    Txt(g, d, RectF(c.X - w / 2, c.Y + S(1), w, S(theme::kSmallLine)), Small(), Text2(), StringAlignmentCenter);
}

static void DrawCtl(Graphics& g, const Item& it, float cx, float cy) {
    RectF box = IcoBox(cx, cy, R(gTile * theme::kGlyph / theme::kTile));
    Color on = Text(), off = Off();
    switch (it.kind) {
    case KNet:
        if (gNet.ethernetUp) DrawIco(g, I_Wired, box, on);
        else if (!gNet.hasWifi) DrawIco(g, gNet.hasEthernet ? I_Unplugged : I_WifiOff, box, off);
        else if (!gNet.wifiOn) DrawIco(g, I_WifiOff, box, off);
        else if (gNet.wifiConnected) DrawSignal(g, gNet.signal, box, on);
        else DrawIco(g, I_Wifi1, box, off);
        break;
    case KBt: { int b = RadioGet(RADIO_BT); DrawIco(g, b == 0 ? I_BtOff : I_Bt, box, b == 1 ? on : off); break; }
    case KSound: {
        int ico = !gAud.ok || gAud.muted ? I_SpkMute : gAud.volume < 0.01f ? I_Spk0 : gAud.volume < 0.5f ? I_Spk1 : I_Spk2;
        DrawIco(g, ico, box, gAud.ok && !gAud.muted ? on : off);
        break;
    }
    case KTray: {
        DrawIco(g, I_Apps, box, on);
        size_t n = VisibleTrayCount();
        if (n) {
            wstring s = std::to_wstring(n);
            TFont* f = SmallStrong();
            float h = S(16), w = std::max(S(18), TextWidth(g, s, f) + S(8));
            RectF b(R(cx + gTile / 2 - w), R(cy - gTile / 2), w, h);   // the tile's top right corner
            FillRound(g, Accent(), b, h / 2);
            Txt(g, s, b, f, C(gLook.onAccent), StringAlignmentCenter, StringAlignmentCenter);
        }
        break;
    }
    default: break;
    }
}

static void DrawItem(Graphics& g, int i, const PointF& panel) {
    Item& it = gItems[i];
    const bool column = IsColumn(gCfg.edge);
    PointF c = ItemCentre(it, panel);
    float cx = c.X, cy = c.Y, base = gIcon;
    if (it.kind == KSep) {
        Pen p(C(gLook.line), R(S(1)));
        float half = R(gTile * theme::kSepLine / theme::kTile) / 2;
        if (column) { float y = R(cy) + 0.5f; g.DrawLine(&p, cx - half, y, cx + half, y); }
        else { float x = R(cx) + 0.5f; g.DrawLine(&p, x, cy - half, x, cy + half); }
        return;
    }
    // one tile behind whatever is pointed at, and behind the app in front
    const bool hover = i == gHover, lit = it.kind == KApp && it.active;
    if (hover || lit) {
        RectF b = AlignedBox(c, it.len, gTile);
        b.X = R(b.X); b.Y = R(b.Y);
        FillRound(g, hover && (lit || i == gPressed) ? C(gLook.press) : Hover(), b, theme::Inner(PanelRadius(), S(theme::kPad)));
    }
    if (it.kind == KClock) { DrawClock(g, c, column ? gPanelW : it.len); return; }
    if (IsCtl(it.kind)) { DrawCtl(g, it, cx, cy); return; }
    float sz = base * it.zoom;
    if (it.bounce > 0) {
        float t = (float)(Now() - it.bounce);
        if (t < 1.6f) { PointF b = TowardsEdge(c, -S(14) * fabsf(sinf(t * 3.14159f / 0.4f)) * (1 - t / 1.6f)); cx = b.X; cy = b.Y; }
    }
    bool dim = i == gPressed && i == gHover;
    if (it.kind == KStart) DrawStartLogo(g, cx, cy, sz, dim);
    else {
        int want = sz > base + 0.5f ? ZoomPx() : BasePx();
        Bitmap* b = it.iconSrc.empty() ? nullptr : CachedIcon(it.iconSrc, want);
        if (!b) b = it.fallback;
        if (b) DrawBitmapAt(g, b, cx, cy, sz, dim);
        else {
            RectF t(cx - sz * 0.44f, cy - sz * 0.44f, sz * 0.88f, sz * 0.88f);
            FillRound(g, Accent(), t, t.Width * 0.22f);
            Txt(g, it.name.substr(0, 1), t, GetFont(1, t.Width * 0.5f), C(gLook.onAccent), StringAlignmentCenter, StringAlignmentCenter);
        }
    }
    if ((it.kind == KApp && !it.wins.empty()) || it.attention) {
        const float d = S(theme::kMark);
        PointF m = TowardsEdge(c, (column ? gPanelW : gPanelH) / 2 - d);   // between the icon and the screen edge
        SolidBrush b(it.attention ? C(theme::kAttention) : it.active ? Accent() : Text());
        if (it.active) FillRound(g, &b, AlignedBox(m, S(theme::kMarkLong), d), d / 2);
        else g.FillEllipse(&b, AlignedBox(m, d, d));
    }
}

static wstring gPopKey;
static int gPopKind;   // 0 none, 1 window previews, 2 folder stack, 3 control centre, 4 background apps, 5 appearance

// macOS-style tooltip: rounded bubble with a small arrow pointing at the icon
static void DrawLabel(Graphics& g, int i, const PointF& panel) {
    const Item& it = gItems[i];
    wstring s = LabelFor(it);
    if (s.empty()) return;
    const Edge e = gCfg.edge;
    TFont* f = Body();
    float w = R(std::min(TextWidth(g, s, f) + S(2 * theme::kCardPad), S(300))), h = R(S(32)), a = S(6), rad = GlassRadius(), d = rad * 2;
    PointF c = ItemCentre(it, panel);
    c.X = R(c.X); c.Y = R(c.Y);
    // clear of the panel, and of the icon when it is magnified past the panel's side
    float reach = std::max((IsColumn(e) ? gPanelW : gPanelH) / 2, gIcon * std::max(1.f, it.zoom) / 2) + S(10);
    PointF mid = TowardsEdge(c, -(reach + (IsColumn(e) ? w : h) / 2));
    RectF b(R(mid.X - w / 2), R(mid.Y - h / 2), w, h);
    if (!IsColumn(e)) {   // near the ends of the dock: stay on this screen, the arrow still points at the icon
        float lo = gMon.left - gLayerScr.left + S(8), hi = gMon.right - gLayerScr.left - S(8) - w;
        b.X = R(std::max(lo, std::min(b.X, hi)));
    }
    float r = b.GetRight(), o = b.GetBottom();
    GraphicsPath p;   // clockwise from the top left corner, with the arrow in the side that faces the dock
    p.AddArc(b.X, b.Y, d, d, 180, 90);
    if (e == Edge::Top) { PointF t[] = { { c.X - a, b.Y }, { c.X, b.Y - a }, { c.X + a, b.Y } }; p.AddLines(t, 3); }
    p.AddArc(r - d, b.Y, d, d, 270, 90);
    if (e == Edge::Right) { PointF t[] = { { r, c.Y - a }, { r + a, c.Y }, { r, c.Y + a } }; p.AddLines(t, 3); }
    p.AddArc(r - d, o - d, d, d, 0, 90);
    if (e == Edge::Bottom) { PointF t[] = { { c.X + a, o }, { c.X, o + a }, { c.X - a, o } }; p.AddLines(t, 3); }
    p.AddArc(b.X, o - d, d, d, 90, 90);
    if (e == Edge::Left) { PointF t[] = { { b.X, c.Y + a }, { b.X - a, c.Y }, { b.X, c.Y - a } }; p.AddLines(t, 3); }
    p.CloseFigure();
    SolidBrush bg(C(gLook.surface));
    g.FillPath(&bg, &p);
    Pen bd(C(gLook.rim), S(1));
    g.DrawPath(&bd, &p);
    Txt(g, s, RectF(b.X + S(theme::kInset), b.Y, w - S(2 * theme::kInset), h), f, Text(), StringAlignmentCenter, StringAlignmentCenter);
}

// soft shadow outside a rounded panel plus a hairline rim (it also hides the stair-steps of the glass region)
static void DrawPanelFrame(Graphics& g, const RectF& pr, float rad) {
    for (int k = 4; k >= 1; k--) {
        float e = S(k * 1.6f);
        RectF sr = pr; sr.Inflate(e, e);
        sr.Offset(IsColumn(gCfg.edge) ? -S(1) * OutSign(gCfg.edge) : 0.f, S(1.5f));   // falls down and away from the screen edge
        GraphicsPath p(FillModeAlternate);
        AddRound(p, sr, rad + e);
        AddRound(p, pr, rad);
        SolidBrush b(Color(gLook.shadow, 0, 0, 0));
        g.FillPath(&b, &p);
    }
    RectF outer = pr; outer.Inflate(S(0.5f), S(0.5f));
    GraphicsPath po; AddRound(po, outer, rad + S(0.5f));
    Pen pOut(C(gLook.edge), S(1));
    g.DrawPath(&pOut, &po);
    RectF inner = pr; inner.Inflate(-S(0.5f), -S(0.5f));
    GraphicsPath pi; AddRound(pi, inner, rad - S(0.5f));
    Pen pIn(C(gLook.rim), S(1));
    g.DrawPath(&pIn, &pi);
}

// Shows the painted layer at its current slide position. Between two screens the part that has slid past the edge
// is cut off, otherwise the dock would travel across the neighbouring screen.
static void PresentDock() {
    POINT by = SlideBy();
    RECT at = gLayerScr;
    OffsetRect(&at, by.x, by.y);
    RECT part = { 0, 0, Width(at), Height(at) };
    if (gScreens[gCur].inner) {
        int past = -DepthOf(at, gMon, gCfg.edge);
        if (past > 0) { Grow(part, gCfg.edge, -past); Grow(at, gCfg.edge, -past); }
    }
    gDockSurf.Present(gDock, at.left, at.top, part);
}

static void RenderDock() {
    if (gItems.empty()) return;
    int lw = Width(gLayerScr), lh = Height(gLayerScr);
    gDockSurf.Ensure(lw, lh);
    {
        Bitmap bm(lw, lh, lw * 4, PixelFormat32bppPARGB, gDockSurf.bits);
        Graphics g(&bm);
        gTextSurf = &gDockSurf;
        g.Clear(Color(0, 0, 0, 0));
        Prep(g);
        PointF panel = PanelOrigin();
        // nearly invisible fill so the panel and the gap to the screen edge receive the mouse
        SolidBrush hit(Color(1, 0, 0, 0));
        RECT hr = { (LONG)panel.X, (LONG)panel.Y, (LONG)(panel.X + gPanelW), (LONG)(panel.Y + gPanelH) };
        InflateRect(&hr, (int)S(6), (int)S(6));
        Side(hr, gCfg.edge) = Side(RECT{ 0, 0, lw, lh }, gCfg.edge);
        g.FillRectangle(&hit, (INT)hr.left, (INT)hr.top, Width(hr), Height(hr));
        DrawPanelFrame(g, RectF(panel.X, panel.Y, gPanelW, gPanelH), PanelRadius());
        for (int i = 0; i < (int)gItems.size(); i++) if (i != gHover) DrawItem(g, i, panel);
        if (gHover >= 0 && gHover < (int)gItems.size()) DrawItem(g, gHover, panel);   // the magnified one on top
        if (gHover >= 0 && gHover < (int)gItems.size() && !gMenuOpen && !(gPopKind && gPopKey == gItems[gHover].key))
            DrawLabel(g, gHover, panel);
        g.Flush(FlushIntentionSync);
        gTextSurf = nullptr;
    }
    PresentDock();
}

static void PlaceDock() {
    POINT by = SlideBy();
    RECT glass = gPanelScr;
    OffsetRect(&glass, by.x, by.y);
    if (gScreens[gCur].inner) {   // cut off at the edge, see PresentDock
        int past = -DepthOf(glass, gMon, gCfg.edge), depth = IsColumn(gCfg.edge) ? Width(glass) : Height(glass);
        if (past > 0) Grow(glass, gCfg.edge, -std::min(past, depth));
        if (gDockSurf.w == Width(gLayerScr) && gDockSurf.h == Height(gLayerScr)) PresentDock(); else RenderDock();
        SetWindowPos(gDock, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOMOVE);
        SetWindowPos(gDockGlass, gDock, glass.left, glass.top, Width(glass), Height(glass), SWP_NOACTIVATE);
        return;
    }
    HDWP d = BeginDeferWindowPos(2);
    d = DeferWindowPos(d, gDock, HWND_TOPMOST, gLayerScr.left + by.x, gLayerScr.top + by.y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE);
    d = DeferWindowPos(d, gDockGlass, gDock, glass.left, glass.top, Width(glass), Height(glass), SWP_NOACTIVATE);
    EndDeferWindowPos(d);
}

static int HitScreen(int x, int y) {
    POINT by = SlideBy();
    RECT r = gPanelScr;
    OffsetRect(&r, by.x, by.y);
    POINT pt = { x, y };
    RECT zone = r;   // a little slack towards the screen, and all the way to the edge
    Grow(zone, Opposite(gCfg.edge), (int)S(10));
    Grow(zone, gCfg.edge, (int)gMargin);
    if (!PtInRect(&zone, pt)) return -1;
    float at = (float)((IsColumn(gCfg.edge) ? y : x) - AlongStart(r, gCfg.edge));
    for (int i = 0; i < (int)gItems.size(); i++)
        if (at >= gItems[i].hit0 && at < gItems[i].hit1) return gItems[i].kind == KSep ? -1 : i;
    return -1;
}
static int HitMouse(HWND h, LPARAM l) {   // for messages with client coordinates
    POINT pt = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
    ClientToScreen(h, &pt);
    return HitScreen(pt.x, pt.y);
}

// ------------------------------------------------------------------ popups
struct PopRow {
    HWND h = nullptr;
    wstring text, sub, path;
    Bitmap* icon = nullptr;
    bool ownIcon = false;
    RectF rc, thumb, close;
    HTHUMBNAIL th = nullptr;
};
static Surface gPopSurf;
static vector<PopRow> gPopRows;
static int gPopHover = -1;
static bool gPopHoverClose, gPopTracking;
static RECT gPopRect;
static float gPopW, gPopH;
static double gPopOpened, gPopClosed;   // when it started to slide in (0: in place), and when the last one closed
static vector<RectF> gCards;       // the boxes behind groups of rows, found while measuring
static double gPopLastIn;

// hot regions of the control centre and the background-apps panel
enum HotId { H_NONE, H_WIFI_TOGGLE, H_WIFI_OPEN, H_WIFI_NET, H_WIFI_MORE, H_ETH, H_BT_TOGGLE, H_BT_OPEN, H_MUTE, H_SLIDER, H_DEV, H_SOUND_OPEN, H_TRAY, H_LOOK };
struct Hot { RectF r; int id, arg; };
static vector<Hot> gHots;
static int gHotId, gHotArg;
static bool gSliderDrag;
static RectF gSliderTrack;
static vector<size_t> gTrayView;
static std::map<HICON, Bitmap*> gTrayBmps;

static bool HotIs(int id, int arg = 0) { return gHotId == id && gHotArg == arg; }
static const Hot* HotAt(float x, float y) {
    for (auto& h : gHots) if (h.r.Contains(x, y)) return &h;
    return nullptr;
}
static void ClearTrayBmps() { for (auto& kv : gTrayBmps) delete kv.second; gTrayBmps.clear(); }

static void ClearPopRows() {
    for (auto& r : gPopRows) {
        if (r.th) DwmUnregisterThumbnail(r.th);
        if (r.ownIcon) delete r.icon;
    }
    gPopRows.clear();
}
static void ClosePopup() {
    if (!gPopKind) return;
    gPopClosed = Now();
    ClearPopRows();
    gCards.clear();
    ShowWindow(gPop, SW_HIDE);
    ShowWindow(gPopGlass, SW_HIDE);
    gPopKind = 0; gPopKey.clear(); gPopHover = -1;
    gHots.clear(); gHotId = gHotArg = 0;
    gPopOpened = 0;
    if (gSliderDrag) { gSliderDrag = false; ReleaseCapture(); }
    KillTimer(gDock, T_POPCHECK);
    gPopSurf.Free();
    ClearTrayBmps();
    Kick();
}

static void CircleButton(Graphics& g, const RectF& r, bool on, int ico, bool hover) {
    SolidBrush b(on ? Accent() : hover ? C(gLook.press) : Hover());
    g.FillEllipse(&b, r);
    DrawIco(g, ico, IcoBox(r.X + r.Width / 2, r.Y + r.Height / 2, R(S(18))), on ? C(gLook.onAccent) : Text());
}
static void Toggle(Graphics& g, const RectF& r, bool on, bool hover) {
    GraphicsPath p; AddRound(p, r, r.Height / 2);
    float cy = r.Y + r.Height / 2;
    if (on) {
        SolidBrush b(Accent()); g.FillPath(&b, &p);
        float d = r.Height - S(hover ? 6.f : 8.f);
        SolidBrush k(C(gLook.onAccent)); g.FillEllipse(&k, r.GetRight() - S(4) - d - (hover ? 0.f : S(1)), cy - d / 2, d, d);
    } else {
        if (hover) { SolidBrush hb(Hover()); g.FillPath(&hb, &p); }
        Pen pen(Text2(), S(1)); g.DrawPath(&pen, &p);
        float d = r.Height - S(hover ? 8.f : 10.f);
        SolidBrush k(Text2()); g.FillEllipse(&k, r.X + S(5) - (hover ? S(1) : 0.f), cy - d / 2, d, d);
    }
}

// Lays out a panel as cards of rows. Every row has the same three columns: a lead (round button, icon or tick),
// text, and something at the right end, so all text in all panels starts on one line.
struct PanelLayout {
    Graphics* g;   // null while only measuring
    float y, x0, x1, tx, top = 0;
    explicit PanelLayout(Graphics* gp) : g(gp) {
        gHots.clear();
        if (!g) gCards.clear();
        gPopW = R(S(theme::kPanelWidth));
        y = S(theme::kPanelPad);
        x0 = S(theme::kPanelPad + theme::kCardPad);
        x1 = gPopW - x0;
        tx = x0 + S(theme::kLead + theme::kCardPad);
    }
    float LeadX() const { return x0 + S(theme::kLead) / 2; }
    void Begin() { top = y; y += S(theme::kInset); }
    void End() {
        y += S(theme::kInset);
        const float pad = S(theme::kPanelPad);
        if (!g) gCards.push_back(RectF(pad, top, gPopW - 2 * pad, y - top));
        y += pad;
    }
    void Finish() { gPopH = R(y); }
    RectF Row(float h) const { float x = S(theme::kPanelPad + theme::kInset); return RectF(x, y, gPopW - 2 * x, h); }
    bool Hit(const RectF& r, int id, int arg = 0) { gHots.push_back({ r, id, arg }); return HotIs(id, arg); }
    bool HitRow(float h, int id, int arg = 0) {
        RectF r = Row(h);
        bool on = Hit(r, id, arg);
        if (on && g) FillRound(*g, Hover(), r, RowRadius());
        return on;
    }
    void Heading(const wstring& s, const wstring& right = L"") {
        const float h = S(32);
        if (g) {
            Txt(*g, s, RectF(x0, y, x1 - x0, h), BodyStrong(), Text());
            if (!right.empty()) Txt(*g, right, RectF(x0, y, x1 - x0, h), Small(), Text2(), StringAlignmentFar);
        }
        y += h + S(theme::kInset);
    }
};

// One function lays out and paints the control centre, so hit areas always match what is drawn.
static void PaintControl(Graphics* gp) {
    PanelLayout p(gp);
    const float row = S(theme::kRow), tall = S(theme::kRowTall);
    const int bt = RadioGet(RADIO_BT);
    // up to six networks and six devices, fewer when the screen is too short for them at this size
    int nets = gNet.hasWifi && gNet.wifiOn ? std::clamp((int)gNets.size(), 1, 6) : 0, devs = std::min((int)gDevs.size(), 6);
    {
        const int talls = gNet.hasWifi + gNet.hasEthernet + (bt != -1) + 1, cards = gNet.hasWifi + (gNet.hasEthernet || bt != -1) + 1;
        const int room = Height(gMon) - 2 * (int)gMargin - (IsColumn(gCfg.edge) ? 0 : (int)(gPanelH + gMargin));
        const int links = 1 + (nets > 0);
        const int fit = (int)((room - S(theme::kPanelPad) - talls * tall - cards * S(theme::kPanelPad + 2 * theme::kInset)) / row) - links;
        while (nets + devs > fit && (nets > 1 || devs > 1)) if (nets > devs) nets--; else devs--;
    }
    auto header = [&](int ico, bool on, const wstring& title, const wstring& sub, int openId, int toggleId, int toggleState) {
        RectF tg(p.x1 - S(40), p.y + (tall - S(20)) / 2, S(40), S(20)), open = p.Row(tall);
        if (toggleId) open.Width = tg.X - S(theme::kPanelPad) - open.X;
        bool ho = p.Hit(open, openId);
        bool ht = toggleId && toggleState >= 0 && p.Hit(RectF(tg.X - S(6), p.y, tg.Width + S(12), tall), toggleId);
        if (gp) {
            if (ho) FillRound(*gp, Hover(), open, RowRadius());
            const float d = S(theme::kLead);
            CircleButton(*gp, RectF(p.x0, p.y + (tall - d) / 2, d, d), on, ico, false);
            float tw = (toggleId ? tg.X - S(theme::kCardPad) : p.x1) - p.tx, y = p.y + (tall - S(theme::kBodyLine + theme::kSmallLine)) / 2;
            Txt(*gp, title, RectF(p.tx, y, tw, S(theme::kBodyLine)), BodyStrong(), Text());
            Txt(*gp, sub, RectF(p.tx, y + S(theme::kBodyLine), tw, S(theme::kSmallLine)), Small(), Text2());
            if (toggleId && toggleState >= 0) Toggle(*gp, tg, toggleState == 1, ht);
        }
        p.y += tall;
    };
    auto link = [&](const wchar_t* s, int id) {
        p.HitRow(row, id);
        if (gp) Txt(*gp, s, RectF(p.tx, p.y, p.x1 - p.tx, row), Body(), Accent());
        p.y += row;
    };

    if (gNet.hasWifi) {
        p.Begin();
        header(gNet.wifiOn ? I_Wifi1 : I_WifiOff, gNet.wifiOn, L"Wi-Fi",
               !gNet.wifiOn ? L"Off" : gNet.wifiConnected ? gNet.ssid : L"Not connected", H_WIFI_OPEN, H_WIFI_TOGGLE, gNet.wifiOn ? 1 : 0);
        if (gNet.wifiOn) {
            const int n = std::min((int)gNets.size(), nets);
            for (int i = 0; i < n; i++) {
                const WifiNetwork& w = gNets[i];
                p.HitRow(row, H_WIFI_NET, i);
                if (gp) {
                    const float cy = p.y + row / 2;
                    DrawSignal(*gp, w.signal, IcoBox(p.LeadX(), cy, R(S(theme::kGlyph))), Text());
                    Txt(*gp, w.ssid, RectF(p.tx, p.y, p.x1 - p.tx - S(48), row), Body(), Text());
                    if (w.secure) DrawIco(*gp, I_Lock, IcoBox(p.x1 - S(36), cy, R(S(16))), Off());
                    if (w.connected) DrawIco(*gp, I_Check, IcoBox(p.x1 - S(10), cy, R(S(theme::kGlyph))), Accent());
                }
                p.y += row;
            }
            if (!n) { if (gp) Txt(*gp, L"Looking for networks\u2026", RectF(p.tx, p.y, p.x1 - p.tx, row), Body(), Text2()); p.y += row; }
            link(L"More Wi-Fi settings", H_WIFI_MORE);
        }
        p.End();
    }
    if (gNet.hasEthernet || bt != -1) {
        p.Begin();
        if (gNet.hasEthernet) {
            wstring sp = Speed(gNet.ethernetSpeed);
            header(gNet.ethernetUp ? I_Wired : I_Unplugged, gNet.ethernetUp, L"Ethernet",
                   gNet.ethernetUp ? (sp.empty() ? L"Connected" : L"Connected  \u00B7  " + sp) : L"Cable unplugged", H_ETH, 0, -1);
        }
        if (bt != -1) header(bt == 0 ? I_BtOff : I_Bt, bt == 1, L"Bluetooth", bt == 1 ? L"On" : bt == 0 ? L"Off" : L"\u2026", H_BT_OPEN, H_BT_TOGGLE, bt);
        p.End();
    }

    // sound
    p.Begin();
    {
        const float d = S(theme::kLead), cy = p.y + tall / 2;
        RectF mute(p.x0, cy - d / 2, d, d);
        bool hm = p.Hit(mute, H_MUTE);
        float tw = p.x1 - S(44) - p.tx;
        gSliderTrack = RectF(p.tx, cy - S(2), tw, S(4));
        bool hs = p.Hit(RectF(p.tx - S(10), p.y, tw + S(20), tall), H_SLIDER) || gSliderDrag;
        if (gp) {
            Graphics& g = *gp;
            int ico = !gAud.ok || gAud.muted ? I_SpkMute : gAud.volume < 0.01f ? I_Spk0 : gAud.volume < 0.5f ? I_Spk1 : I_Spk2;
            CircleButton(g, mute, false, ico, hm);
            float v = gAud.ok ? gAud.volume : 0;
            FillRound(g, C(gLook.track), gSliderTrack, S(2));
            if (gAud.ok && !gAud.muted) FillRound(g, Accent(), RectF(p.tx, cy - S(2), std::max(S(4), tw * v), S(4)), S(2));
            float kx = p.tx + tw * v, kd = S(18), id = hs ? S(12) : S(10);
            SolidBrush kb(C(gLook.surface));
            g.FillEllipse(&kb, kx - kd / 2, cy - kd / 2, kd, kd);
            Pen kp(C(gLook.track), S(1)); g.DrawEllipse(&kp, kx - kd / 2, cy - kd / 2, kd, kd);
            SolidBrush ki(gAud.muted ? Off() : Accent()); g.FillEllipse(&ki, kx - id / 2, cy - id / 2, id, id);
            Txt(g, gAud.ok ? std::to_wstring((int)lroundf(v * 100)) : L"\u2013", RectF(p.x1 - S(34), p.y, S(34), tall), Body(), Text2(), StringAlignmentFar);
        }
        p.y += tall;
    }
    for (int i = 0; i < devs; i++) {
        p.HitRow(row, H_DEV, i);
        if (gp) {
            if (gDevs[i].isDefault) DrawIco(*gp, I_Check, IcoBox(p.LeadX(), p.y + row / 2, R(S(theme::kGlyph))), Accent());
            Txt(*gp, gDevs[i].name, RectF(p.tx, p.y, p.x1 - p.tx, row), Body(), gDevs[i].isDefault ? Text() : Text2());
        }
        p.y += row;
    }
    link(L"Sound settings", H_SOUND_OPEN);
    p.End();
    p.Finish();
}

static wstring TrayName(const TrayIcon& t) {
    wstring s = t.tip;
    size_t nl = s.find_first_of(L"\r\n");
    if (nl != wstring::npos) s.resize(nl);
    s = CleanText(s);
    if (!s.empty()) return s;
    DWORD pid = 0;
    GetWindowThreadProcessId(t.hwnd, &pid);
    wstring exe = ProcessPath(pid);
    return exe.empty() ? L"App" : ExeDescription(exe);
}

static void PaintTray(Graphics* gp) {
    PanelLayout p(gp);
    auto& icons = TrayIcons();
    gTrayView.clear();
    for (size_t i = 0; i < icons.size(); i++) if (!icons[i].hidden) gTrayView.push_back(i);
    const float row = S(theme::kRow);
    p.Heading(L"Background apps", std::to_wstring(gTrayView.size()));
    p.Begin();
    for (size_t k = 0; k < gTrayView.size(); k++) {
        const TrayIcon& t = icons[gTrayView[k]];
        p.HitRow(row, H_TRAY, (int)k);
        if (gp) {
            Bitmap*& b = gTrayBmps[t.icon];
            if (!b && t.icon) b = FromHICON(t.icon);
            if (b) DrawBitmapAt(*gp, b, p.LeadX(), p.y + row / 2, R(S(16)));
            Txt(*gp, TrayName(t), RectF(p.tx, p.y, p.x1 - p.tx, row), Body(), Text());
        }
        p.y += row;
    }
    if (gTrayView.empty()) {
        if (gp) Txt(*gp, L"Nothing is running in the background", RectF(p.x0, p.y, p.x1 - p.x0, row), Body(), Text2());
        p.y += row;
    }
    p.End();
    const float line = S(theme::kSmallLine);
    if (gp) Txt(*gp, L"Right-click an app for its own menu", RectF(p.x0, p.y, p.x1 - p.x0, line), Small(), Text2());
    p.y += line + S(theme::kPanelPad);
    p.Finish();
}

// ---- the appearance panel: one row of choices per setting
static const Edge kEdgeOrder[] = { Edge::Left, Edge::Right, Edge::Top, Edge::Bottom };
static const int kSizes[] = { 85, 100, 115, 130, 150 };
static vector<wstring> gFontChoices;   // "" is the Windows font
static void FindFontChoices() {        // only fonts this PC has
    gFontChoices = { L"" };
    for (auto f : { L"Aptos", L"Bahnschrift", L"Calibri", L"Verdana" })
        if (gFontChoices.size() < 4 && HasFont(f)) gFontChoices.push_back(f);
    bool listed = false;
    for (auto& f : gFontChoices) listed = listed || f == gCfg.font;
    if (!listed) { if (gFontChoices.size() == 4) gFontChoices.pop_back(); gFontChoices.push_back(gCfg.font); }   // typed into the settings file
}
struct LookGroup {
    const wchar_t* title;
    int (*count)();
    wstring (*name)(int);
    bool (*on)(int);
    void (*pick)(Config&, int);
    bool colours = false;   // show each choice in its own accent
};
static const LookGroup kLookGroups[] = {
    { L"Material", [] { return (int)ARRAYSIZE(theme::kMaterialNames); }, [](int k) { return wstring(theme::kMaterialNames[k]); },
      [](int k) { return (int)gCfg.material == k; }, [](Config& c, int k) { c.material = (theme::Material)k; } },
    { L"Colours", [] { return 3; }, [](int k) { return wstring(k == 0 ? L"Windows" : k == 1 ? L"Dark" : L"Light"); },
      [](int k) { return gCfg.theme == k; }, [](Config& c, int k) { c.theme = k; } },
    { L"Accent", [] { return (int)ARRAYSIZE(theme::kAccents); }, [](int k) { return wstring(theme::kAccents[k].name); },
      [](int k) { return EqI(gCfg.accent, theme::kAccents[k].name); }, [](Config& c, int k) { c.accent = theme::kAccents[k].name; }, true },
    { L"Size", [] { return (int)ARRAYSIZE(kSizes); }, [](int k) { return std::to_wstring(kSizes[k]) + L"%"; },
      [](int k) { return gCfg.size == kSizes[k]; }, [](Config& c, int k) { c.size = kSizes[k]; } },
    { L"Font", [] { return (int)gFontChoices.size(); }, [](int k) { return gFontChoices[k].empty() ? wstring(L"Windows") : gFontChoices[k]; },
      [](int k) { return gCfg.font == gFontChoices[k]; }, [](Config& c, int k) { c.font = gFontChoices[k]; } },
    { L"Position", [] { return 4; }, [](int k) { return wstring(kEdgeNames[(int)kEdgeOrder[k]]); },
      [](int k) { return gCfg.edge == kEdgeOrder[k]; }, [](Config& c, int k) { c.edge = kEdgeOrder[k]; } },
};
static void PaintLook(Graphics* gp) {
    PanelLayout p(gp);
    p.Heading(L"Appearance");
    p.Begin();
    p.y += S(theme::kInset);
    const float h = S(32), line = S(theme::kSmallLine), rad = CardRadius();
    for (int k = 0; k < (int)ARRAYSIZE(kLookGroups); k++) {
        const LookGroup& grp = kLookGroups[k];
        if (gp) Txt(*gp, grp.title, RectF(p.x0, p.y, p.x1 - p.x0, line), Small(), Text2());
        p.y += line + S(4);
        RectF track(p.x0, p.y, p.x1 - p.x0, h);
        if (gp) FillRound(*gp, C(gLook.card), track, rad);
        const int n = grp.count();
        for (int i = 0; i < n; i++) {
            float a = R(track.X + track.Width * i / n), b = R(track.X + track.Width * (i + 1) / n);
            RectF r(a, p.y, b - a, h);
            bool hot = p.Hit(r, H_LOOK, k * 16 + i);
            if (!gp) continue;
            bool on = grp.on(i);
            if (on || hot) FillRound(*gp, on ? Accent() : Hover(), r, rad);
            Color ink = on ? C(gLook.onAccent) : grp.colours ? C(theme::ReadableAccent(AccentBase(grp.name(i)), gDark)) : Text();
            Txt(*gp, grp.name(i), r, grp.colours ? SmallStrong() : Small(), ink, StringAlignmentCenter, StringAlignmentCenter);
        }
        p.y += h + S(theme::kCardPad);
    }
    p.y -= S(theme::kInset);
    p.End();
    p.Finish();
}

static void PaintPanel(Graphics* gp);
static int PopMargin() { return (int)ceilf(S(10)); }   // room around a popup for its shadow
static POINT PopSlideBy() {   // how far an opening popup still is from its place, towards the dock
    if (!gPopOpened) return { 0, 0 };
    float t = std::clamp((float)(Now() - gPopOpened) / theme::kPanelIn, 0.f, 1.f);
    int d = OutSign(gCfg.edge) * (int)lroundf((1 - EaseOut(t)) * S(theme::kPanelTravel));
    return IsColumn(gCfg.edge) ? POINT{ d, 0 } : POINT{ 0, d };
}
static void RenderPopup() {
    const int w = (int)gPopW, h = (int)gPopH, m = PopMargin();
    gPopSurf.Ensure(w + 2 * m, h + 2 * m);
    {
        Bitmap bm(gPopSurf.w, gPopSurf.h, gPopSurf.w * 4, PixelFormat32bppPARGB, gPopSurf.bits);
        Graphics g(&bm);
        gTextSurf = &gPopSurf;
        g.Clear(Color(0, 0, 0, 0));
        Prep(g);
        g.TranslateTransform((float)m, (float)m);
        const RectF panel(0, 0, (float)w, (float)h);
        FillRound(g, Color(1, 0, 0, 0), panel, GlassRadius());   // fully clear pixels would let the mouse through
        DrawPanelFrame(g, panel, GlassRadius());
        for (auto& c : gCards) FillRound(g, C(gLook.card), c, CardRadius());
        if (gPopKind >= 3) PaintPanel(&g);
        else for (int k = 0; k < (int)gPopRows.size(); k++) {
            PopRow& r = gPopRows[k];
            bool hov = k == gPopHover;
            const float cy = r.rc.Y + r.rc.Height / 2, in = S(theme::kCardPad);
            if (gPopKind == 1) {
                if (hov) {
                    GraphicsPath p; AddRound(p, r.rc, CardRadius());
                    p.AddRectangle(r.thumb);   // hole: keep the live thumbnail untinted
                    p.SetFillMode(FillModeAlternate);
                    SolidBrush hb(Hover());
                    g.FillPath(&hb, &p);
                }
                const float titleH = S(theme::kRow), mid = r.rc.Y + titleH / 2;
                float tx = r.rc.X + S(theme::kPanelPad);
                if (r.icon) { DrawBitmapAt(g, r.icon, tx + S(8), mid, S(16)); tx += S(24); }
                Txt(g, r.text, RectF(tx, r.rc.Y, r.close.X - S(4) - tx, titleH), Body(), Text());
                if (!r.th) {
                    FillRound(g, C(gLook.card), r.thumb, CardRadius());
                    Txt(g, L"No preview", r.thumb, Small(), Text2(), StringAlignmentCenter, StringAlignmentCenter);
                }
                if (hov) {
                    if (gPopHoverClose) FillRound(g, C(theme::kClose), r.close, CardRadius());
                    DrawIco(g, I_Dismiss, IcoBox(r.close.X + r.close.Width / 2, r.close.Y + r.close.Height / 2, R(S(16))),
                            gPopHoverClose ? C(theme::kWhite) : Text());
                }
            } else if (k == 0) {
                RectF btn(r.rc.GetRight() - S(96), r.rc.Y + S(4), S(96), r.rc.Height - S(8));
                Txt(g, r.text, RectF(r.rc.X + in, r.rc.Y, btn.X - r.rc.X - in, r.rc.Height), BodyStrong(), Text());
                if (hov) FillRound(g, Hover(), btn, CardRadius());
                Txt(g, L"Open folder", btn, Small(), Accent(), StringAlignmentCenter, StringAlignmentCenter);
            } else {
                if (hov && !r.path.empty()) { RectF b = r.rc; b.Inflate(-S(theme::kInset), -S(2)); FillRound(g, Hover(), b, RowRadius()); }
                const float lead = S(theme::kLead), tx = r.path.empty() ? r.rc.X + in : r.rc.X + 2 * in + lead, right = r.rc.GetRight() - in;
                if (r.icon) DrawBitmapAt(g, r.icon, r.rc.X + in + lead / 2, cy, lead);
                float sw = r.sub.empty() ? 0 : S(48);
                Txt(g, r.text, RectF(tx, r.rc.Y, right - tx - sw, r.rc.Height), Body(), r.path.empty() ? Text2() : Text());
                if (sw) Txt(g, r.sub, RectF(right - sw, r.rc.Y, sw, r.rc.Height), Small(), Text2(), StringAlignmentFar);
            }
        }
        g.Flush(FlushIntentionSync);
        gTextSurf = nullptr;
    }
    const POINT by = PopSlideBy();
    gPopSurf.Present(gPop, gPopRect.left - m + by.x, gPopRect.top - m + by.y);
}

// Moves both popup windows to where they are in the opening slide
static void PlacePopup() {
    const POINT by = PopSlideBy();
    const int m = PopMargin();
    HDWP d = BeginDeferWindowPos(2);
    d = DeferWindowPos(d, gPop, HWND_TOPMOST, gPopRect.left - m + by.x, gPopRect.top - m + by.y, 0, 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_SHOWWINDOW);
    d = DeferWindowPos(d, gPopGlass, gPop, gPopRect.left + by.x, gPopRect.top + by.y, Width(gPopRect), Height(gPopRect), SWP_NOACTIVATE | SWP_SHOWWINDOW);
    EndDeferWindowPos(d);
}

static void ShowPopupAt(int itemIndex, bool slide = true) {
    int w = (int)gPopW, h = (int)gPopH;
    gPopRect = BoxBeside(gPanelScr, gCfg.edge, (int)gMargin, w, h, ItemMidOnScreen(gItems[itemIndex]), gMon, (int)gMargin);
    // it doesn't slide when it replaces one that was just open: a refresh, or moving along the icons
    gPopOpened = slide && Now() - gPopClosed > 0.3 ? Now() : 0;
    RenderPopup();
    PlacePopup();
    for (auto& r : gPopRows) {
        if (!r.th) continue;
        DWM_THUMBNAIL_PROPERTIES p = {};
        p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        p.rcDestination = { (LONG)r.thumb.X, (LONG)r.thumb.Y, (LONG)r.thumb.GetRight(), (LONG)r.thumb.GetBottom() };
        p.fVisible = TRUE; p.opacity = 255; p.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(r.th, &p);
    }
    gPopLastIn = Now();
    SetTimer(gDock, T_POPCHECK, 100, nullptr);
    Kick();
}

static int FindItem(const wstring& key) {
    for (int i = 0; i < (int)gItems.size(); i++) if (gItems[i].key == key) return i;
    return -1;
}

static void OpenPreview(int i, bool force = false) {
    const Item& it = gItems[i];
    if (it.wins.empty() || gMenuOpen) return;
    if (!force && gPopKind == 1 && gPopKey == it.key) return;
    ClosePopup();
    gPopKind = 1; gPopKey = it.key; gPopHover = -1;
    Bitmap* icon = it.iconSrc.empty() ? it.fallback : CachedIcon(it.iconSrc, (int)R(S(16)));
    const float pad = S(theme::kPanelPad), in = S(theme::kPanelPad), gap = pad;
    const float cardW = S(250), titleH = S(theme::kRow), maxTh = S(140);
    // the cards run the same way as the dock: stacked beside a column, side by side over a row
    const bool column = IsColumn(gCfg.edge);
    float maxLen = AlongLength(gMon, gCfg.edge) - S(40), at = pad, rowH = 0;
    for (HWND h : it.wins) {
        PopRow r; r.h = h; r.icon = icon;
        wchar_t t[256] = {};
        GetWindowTextW(h, t, 256);
        r.text = CleanText(t);
        float thW = cardW - 2 * in, thH = thW * 10 / 16.f;
        if (SUCCEEDED(DwmRegisterThumbnail(gPopGlass, h, &r.th))) {
            SIZE s;
            if (SUCCEEDED(DwmQueryThumbnailSourceSize(r.th, &s)) && s.cx > 0 && s.cy > 0) {
                float ar = (float)s.cx / s.cy;
                thH = thW / ar;
                if (thH > maxTh) { thH = maxTh; thW = thH * ar; }
            }
        } else r.th = nullptr;
        float cardH = titleH + thH + in, step = column ? cardH : cardW;
        if (at + step + pad > maxLen && !gPopRows.empty()) { if (r.th) DwmUnregisterThumbnail(r.th); break; }
        float x = column ? pad : at, y = column ? at : pad;
        r.rc = RectF(x, y, cardW, cardH);
        r.thumb = RectF(R(x + (cardW - thW) / 2), R(y + titleH), R(thW), R(thH));
        r.close = RectF(x + cardW - S(36), y + S(6), S(28), S(28));
        at += step + gap;
        rowH = std::max(rowH, cardH);
        gPopRows.push_back(r);
    }
    if (!column) for (auto& r : gPopRows) { r.thumb.Y = R(r.thumb.Y + (rowH - r.rc.Height) / 2); r.rc.Height = rowH; }   // one height per row
    float len = at - gap + pad;
    gPopW = R(column ? cardW + 2 * pad : len);
    gPopH = R(column ? len : rowH + 2 * pad);
    ShowPopupAt(i);
}

static wstring Ago(ULONGLONG ft) {
    FILETIME nf; GetSystemTimeAsFileTime(&nf);
    ULONGLONG now = ((ULONGLONG)nf.dwHighDateTime << 32) | nf.dwLowDateTime;
    long long s = now > ft ? (long long)((now - ft) / 10000000ULL) : 0;
    if (s < 60) return L"now";
    if (s < 3600) return std::to_wstring(s / 60) + L" min";
    if (s < 86400) return std::to_wstring(s / 3600) + L" h";
    if (s < 86400 * 30) return std::to_wstring(s / 86400) + L" d";
    return std::to_wstring(s / (86400 * 30)) + L" mo";
}

static void OpenStack(int i) {
    const Item& it = gItems[i];
    ClosePopup();
    gPopKind = 2; gPopKey = it.key; gPopHover = -1;
    struct F { ULONGLONG t; wstring name; };
    vector<F> files;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((it.launch + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            ULONGLONG w = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            ULONGLONG c = ((ULONGLONG)fd.ftCreationTime.dwHighDateTime << 32) | fd.ftCreationTime.dwLowDateTime;
            files.push_back({ std::max(w, c), fd.cFileName });
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    size_t n = std::min<size_t>(files.size(), 12);
    std::partial_sort(files.begin(), files.begin() + n, files.end(), [](const F& a, const F& b) { return a.t > b.t; });
    const float pad = S(theme::kPanelPad), w = R(S(theme::kPanelWidth)), rowH = S(48);
    PopRow head; head.text = it.name; head.path = it.launch; head.rc = RectF(pad, pad, w - 2 * pad, S(theme::kRow));
    gPopRows.push_back(head);
    const float top = head.rc.GetBottom() + pad;
    float y = top;
    for (size_t k = 0; k < n; k++) {
        PopRow r; r.text = files[k].name; r.path = it.launch + L"\\" + files[k].name; r.sub = Ago(files[k].t);
        r.icon = ShellIcon(r.path, (int)R(S(32)), true); r.ownIcon = true;
        r.rc = RectF(pad, y, w - 2 * pad, rowH);
        y += rowH;
        gPopRows.push_back(r);
    }
    if (!n) { PopRow r; r.text = L"Nothing here yet"; r.rc = RectF(pad, y, w - 2 * pad, rowH); y += rowH; gPopRows.push_back(r); }
    gCards.push_back(RectF(pad, top, w - 2 * pad, y - top));
    gPopW = w;
    gPopH = R(y + pad);
    ShowPopupAt(i);
}

static bool IsPanel() { return gPopKind >= 3; }
static void PaintPanel(Graphics* gp) {
    if (gPopKind == 3) PaintControl(gp); else if (gPopKind == 4) PaintTray(gp); else PaintLook(gp);
}
// control centre (kind 3), background apps (kind 4) and appearance (kind 5)
static void OpenPanel(int kind, int i) {
    ClosePopup();
    gPopKind = kind; gPopKey = gItems[i].key;
    if (kind == 3) {
        gNet = NetGet(); gNetStale = false;
        gAud = AudioGet(); gAudStale = false;
        gNets = WifiNetworks();
        gDevs = AudioDevices();
        WifiScan();
    } else if (kind == 5) FindFontChoices();
    PaintPanel(nullptr);
    ShowPopupAt(i);
}
static void RefreshPanel() {
    if (!IsPanel()) return;
    int i = FindItem(gPopKey);
    if (i < 0) { ClosePopup(); return; }
    PaintPanel(nullptr);
    float w = gPopW, h = gPopH;
    if ((int)w != gPopRect.right - gPopRect.left || (int)h != gPopRect.bottom - gPopRect.top) ShowPopupAt(i, false);
    else RenderPopup();
}

static void RefreshPopup() {
    if (gPopKind == 1) {
        int i = FindItem(gPopKey);
        if (i < 0 || gItems[i].wins.empty()) { ClosePopup(); return; }
        OpenPreview(i, true);
    } else RefreshPanel();
}

static int PopHit(float x, float y) {
    for (int k = 0; k < (int)gPopRows.size(); k++) if (gPopRows[k].rc.Contains(x, y)) return k;
    return -1;
}

// ------------------------------------------------------------------ attention notch (visible while hidden)
// OLED-safe: the notch pulses a few times when a window first asks for attention, then goes away, so no static
// colour sits on the screen edge. The dock keeps the attention dot. The pulse timer only runs while the notch shows.
static Surface gNotchSurf;
static bool gNotchPending;   // a window asked for attention and the notch hasn't pulsed for it yet
static double gNotchStart;
static POINT gNotchPos;
static const double NOTCH_PULSE = 1.4, NOTCH_PULSES = 3;   // seconds per pulse, pulses
static void HideNotch() { KillTimer(gNotch, 1); ShowWindow(gNotch, SW_HIDE); }
static LRESULT CALLBACK NotchProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m != WM_TIMER) return DefWindowProcW(h, m, w, l);
    double t = Now() - gNotchStart;
    if (t >= NOTCH_PULSE * NOTCH_PULSES) { gNotchPending = false; HideNotch(); return 0; }
    float a = 0.5f - 0.5f * cosf((float)(t / NOTCH_PULSE) * 6.2831853f);   // 0 -> 1 -> 0 each pulse
    gNotchSurf.Present(gNotch, gNotchPos.x, gNotchPos.y, (BYTE)(255 * a));
    return 0;
}
static void UpdateNotch() {
    if (gVisible || gAttention.empty() || !gNotchPending) { HideNotch(); return; }
    SelectScreen(CursorScreen());   // where the user is
    RebuildModel();
    const Item* hit = nullptr;
    for (auto& it : gItems) if (it.attention) { hit = &it; break; }
    if (!hit) { ShowWindow(gNotch, SW_HIDE); return; }
    const Edge e = gCfg.edge;
    int depth = (int)S(12), len = (int)S(44);
    RECT at = BoxAtEdge(gMon, e, 0, depth, len);
    int shift = ItemMidOnScreen(*hit) - (AlongStart(at, e) + len / 2);
    OffsetRect(&at, IsColumn(e) ? 0 : shift, IsColumn(e) ? shift : 0);
    int w = Width(at), h = Height(at);
    gNotchSurf.Ensure(w, h);
    // a bar growing out of the screen edge; its far end runs past the edge so only the inner corners look round
    auto bar = [&](float deep, float inset, float past) {
        float a = len - 2 * inset;
        switch (e) {
        case Edge::Right: return RectF(w - deep, inset, deep + past, a);
        case Edge::Left: return RectF(-past, inset, deep + past, a);
        case Edge::Top: return RectF(inset, -past, a, deep + past);
        default: return RectF(inset, h - deep, a, deep + past);
        }
    };
    {
        Bitmap bm(w, h, w * 4, PixelFormat32bppPARGB, gNotchSurf.bits);
        Graphics g(&bm);
        g.Clear(Color(0, 0, 0, 0));
        Prep(g);
        for (int k = 3; k >= 1; k--) {
            SolidBrush gl(Color((BYTE)(40 * (4 - k)), theme::kAttention.r, theme::kAttention.g, theme::kAttention.b));
            float ww = S(5) + k * S(2.2f);
            FillRound(g, &gl, bar(ww, S(2) + k * S(1.5f), S(6)), ww / 2);
        }
        FillRound(g, C(theme::kAttention), bar(S(5.5f), S(6), S(5.5f)), S(2.5f));
    }
    gNotchPos = { at.left, at.top };
    gNotchSurf.Present(gNotch, gNotchPos.x, gNotchPos.y, 0);
    SetWindowPos(gNotch, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    gNotchStart = Now();
    SetTimer(gNotch, 1, 30, nullptr);
}

// ------------------------------------------------------------------ show / hide / animation
static bool ShellFlyoutFocused();
static void TakeDown() {   // the dock is off screen: stop everything that only runs while it is out
    ClosePopup();
    ShowWindow(gDock, SW_HIDE);
    ShowWindow(gDockGlass, SW_HIDE);
    gVisible = false;
    gSlide = gSlideTarget = 0;
    gHover = gPressed = -1;
    KillTimer(gDock, T_HIDECHECK);
    KillTimer(gDock, T_TICK);
    KillTimer(gDock, T_HOVERPOP);
    gFrameOn = false;
    for (auto& it : gItems) it.zoom = 1;
    gDockSurf.Free();   // ~2 MB we don't need while hidden
}
// Frames are paced by DwmFlush in the message loop (one per display refresh) and only while something moves.
static void Frame() {
    double now = Now();
    float dt = (float)std::min(0.05, now - gLastFrame);
    gLastFrame = now;
    bool more = false, redraw = gDirty;
    if (gSlide != gSlideTarget) {
        float step = dt / (gSlideTarget > gSlide ? theme::kDockIn : gFastHide ? theme::kDockOutFast : theme::kDockOut);
        gSlide = gSlideTarget > gSlide ? std::min(1.f, gSlide + step) : std::max(0.f, gSlide - step);
        if (gSlide == 0 && gSlideTarget == 0) {
            TakeDown();
            UpdateNotch();
            SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);   // give idle pages back to Windows
            return;
        }
        PlaceDock();
        if (gSlide != gSlideTarget) more = true;
    }
    if (gPopOpened) {
        if (now - gPopOpened >= theme::kPanelIn) gPopOpened = 0; else more = true;
        PlacePopup();
    }
    if (gVisible) {
        float k = 1 - expf(-dt / 0.05f);
        for (int i = 0; i < (int)gItems.size(); i++) {
            float t = ZoomTarget(i), &z = gItems[i].zoom;
            if (fabsf(t - z) > 0.004f) { z += (t - z) * k; more = redraw = true; }
            else if (z != t) { z = t; redraw = true; }
        }
        for (auto& it : gItems)
            if (it.bounce > 0) {
                double t = now - it.bounce;
                if (t > 1.6 || (!it.wins.empty() && t > 0.8)) it.bounce = 0; else more = true;
                redraw = true;
            }
        if (redraw) { RenderDock(); gDirty = false; }
    }
    if (!more) gFrameOn = false;
}

static void Kick() {
    gDirty = true;
    if (!gFrameOn) { gFrameOn = true; gLastFrame = Now(); }
}

static void Show(int screen, bool sticky = false) {
    KillTimer(gDock, T_SHOW);
    if (gVisible && screen != gCur) TakeDown();   // it was out on another screen
    gShowPending = false;
    gSticky = sticky;
    gByStart = gStartFocused = gFastHide = false;
    gEntered = false;
    gLastInside = Now();
    if (gVisible) { gSlideTarget = 1; Kick(); return; }
    TrayReclaim();
    RadioStart();
    FreshStatus();
    RefreshTrash();
    SelectScreen(screen);
    RebuildModel();
    gSlide = 0; gSlideTarget = 1;
    RenderDock();
    PlaceDock();
    gNotchPending = false;   // the dock shows the attention dot itself
    HideNotch();
    ShowWindow(gDockGlass, SW_SHOWNOACTIVATE);
    ShowWindow(gDock, SW_SHOWNOACTIVATE);
    gVisible = true;
    SetTimer(gDock, T_HIDECHECK, 100, nullptr);
    SetTimer(gDock, T_TICK, 15000, nullptr);
    Kick();
}

static void Hide(bool fast = false) {
    if (!gVisible || gSlideTarget == 0) return;
    gFastHide = fast;
    ClosePopup();
    gSlideTarget = 0;
    gHover = gPressed = -1;
    Kick();
}

// 0 = no, 1 = a fullscreen window (video, F11 browser, borderless game) on that screen, 2 = exclusive fullscreen or presenting
static int FullscreenLevel(HMONITOR screen) {
    // Not QUNS_BUSY: Windows also reports it for any maximised frameless app (Discord, VS Code...)
    QUERY_USER_NOTIFICATION_STATE st;
    if (SUCCEEDED(SHQueryUserNotificationState(&st)) && (st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE)) return 2;
    HWND fg = GetForegroundWindow();
    if (!fg || IsZoomed(fg)) return 0;
    wchar_t c[64];
    GetClassNameW(fg, c, 64);
    if (!wcscmp(c, L"Progman") || !wcscmp(c, L"WorkerW") || !wcscmp(c, L"Shell_TrayWnd")) return 0;
    if ((GetWindowLongPtrW(fg, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return 0;
    RECT r; GetWindowRect(fg, &r);
    MONITORINFO mi = { sizeof mi };
    HMONITOR on = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (on != screen) return 0;
    GetMonitorInfoW(on, &mi);
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom ? 1 : 0;
}

static bool DockOutOn(int screen) { return gVisible && gSlideTarget == 1 && gCur == screen; }
static void OnEdgeHover(int screen) {
    if (screen >= (int)gScreens.size() || DockOutOn(screen) || (gShowPending && gShowScreen == screen) || gMenuOpen) return;
    int fs = FullscreenLevel(gScreens[screen].mon);
    if (fs == 2) return;
    int delay = fs ? std::max(gCfg.showDelay, 650) : gCfg.showDelay;   // like macOS: in fullscreen apps you push a little longer
    if (gScreens[screen].inner) delay = std::max(delay, 150);   // the pointer also crosses here on its way to the next screen
    if (delay <= 0) { Show(screen); return; }
    gShowPending = true;
    gShowScreen = screen;
    SetTimer(gDock, T_SHOW, delay, nullptr);
}

static void HideCheck() {
    POINT pt; GetCursorPos(&pt);
    double now = Now();
    RECT z = gPanelScr;
    Grow(z, Opposite(gCfg.edge), (int)S(14));
    Side(z, gCfg.edge) = Side(gMon, gCfg.edge);
    GrowAlong(z, gCfg.edge, (int)S(10));
    bool in = PtInRect(&z, pt) || (gPopKind && PtInRect(&gPopRect, pt));
    if (in) gEntered = true;
    bool fly = ShellFlyoutFocused();
    if (fly && gByStart) gStartFocused = true;
    if (gMenuOpen || gDragging || gSliderDrag || GetCapture() == gDock || (gSticky && !gEntered) || now < gPeekUntil || fly) in = true;
    if (in) gLastInside = now;
    else if (gStartFocused && !gEntered) Hide(true);   // Start brought it out and has closed: leave with it, no linger
    else if ((now - gLastInside) * 1000 >= gCfg.hideDelay) Hide();
}

static void RecomputeHover() {
    int old = gHover;
    gHover = -1;
    if (gVisible) {
        POINT pt; GetCursorPos(&pt);
        if (WindowFromPoint(pt) == gDock) gHover = HitScreen(pt.x, pt.y);
    }
    if (gHover != old) gPressed = -1;
}

// ------------------------------------------------------------------ actions
static void SendKeys(std::initializer_list<WORD> keys) {
    vector<INPUT> in;
    for (WORD k : keys) { INPUT i = {}; i.type = INPUT_KEYBOARD; i.ki.wVk = k; in.push_back(i); }
    for (auto it = keys.end(); it != keys.begin();) { --it; INPUT i = {}; i.type = INPUT_KEYBOARD; i.ki.wVk = *it; i.ki.dwFlags = KEYEVENTF_KEYUP; in.push_back(i); }
    SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
}

static void Activate(HWND h) {
    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    if (!SetForegroundWindow(h)) SwitchToThisWindow(h, TRUE);
}

static void Launch(Item& it, const wstring& params = L"", const wchar_t* verb = nullptr) {
    if (it.launch.empty()) return;
    // ShellExecute can show a dialog and run messages meanwhile, which may rebuild gItems: don't touch `it` after it
    wstring launch = it.launch;
    it.bounce = Now();
    Kick();
    if (StartsWithI(launch, kAppsFolder)) Open(L"explorer.exe", launch.c_str());
    else if (verb) ShellExecuteW(nullptr, verb, launch.c_str(), params.empty() ? nullptr : params.c_str(), nullptr, SW_SHOWNORMAL);
    else Open(launch.c_str(), params.empty() ? nullptr : params.c_str());
}

static void AppClick(int i, bool newInstance) {
    Item& it = gItems[i];
    ClosePopup();
    if (it.wins.empty() || newInstance) { Launch(it); return; }
    HWND fg = GetForegroundWindow();
    HWND fgRoot = fg ? GetAncestor(fg, GA_ROOTOWNER) : nullptr;
    bool owns = std::find(it.wins.begin(), it.wins.end(), fg) != it.wins.end() || std::find(it.wins.begin(), it.wins.end(), fgRoot) != it.wins.end();
    if (!owns) Activate(it.wins[0]);                                   // most recently used window
    else if (it.wins.size() == 1) ShowWindowAsync(it.wins[0], SW_MINIMIZE);
    else Activate(it.wins.back());                                     // cycle through the app's windows
}

static bool ShellFlyoutFocused();
static void OnClick(int i, bool shift) {
    if (i < 0 || i >= (int)gItems.size()) return;
    Item& it = gItems[i];
    // Start, Search and Quick Settings sit above every topmost window, so a dock popup would open under them.
    // The dock never takes focus, so the flyout still has it: Esc closes it first, as a click on the taskbar would.
    if (it.kind != KStart && it.kind != KClock && ShellFlyoutFocused()) SendKeys({ VK_ESCAPE });
    bool same = gPopKey == it.key;
    switch (it.kind) {
    case KStart: ClosePopup(); SendKeys({ VK_LWIN }); break;
    case KApp: AppClick(i, shift); break;
    case KFolder: if (gPopKind == 2 && same) ClosePopup(); else OpenStack(i); break;
    case KTrash: Open(L"explorer.exe", L"shell:RecycleBinFolder"); break;
    case KNet: case KBt: case KSound:
        if (gPopKind == 3 && (same || FindItem(gPopKey) >= 0 && IsCtl(gItems[FindItem(gPopKey)].kind))) ClosePopup(); else OpenPanel(3, i);
        break;
    case KTray: if (gPopKind == 4) ClosePopup(); else OpenPanel(4, i); break;
    case KClock: ClosePopup(); SendKeys({ VK_LWIN, 'N' }); break;
    default: break;
    }
}

static void OnWheel(int i, int delta) {
    if (i < 0) return;
    if (gItems[i].kind == KSound) {
        FreshStatus();
        AudioSetVolume(gAud.volume + 0.02f * delta / WHEEL_DELTA);
    }
}

// ------------------------------------------------------------------ pins
static void Repin() {
    SaveConfig();
    RebuildModel();
    RecomputeHover();
    if (gVisible) { PlaceDock(); Kick(); }
}
static bool IsPinned(const wstring& s) {
    for (auto& p : gCfg.pins) if (EqI(p, s)) return true;
    return false;
}
static bool Pinnable(const wstring& f) { return HasExt(f, L".lnk") || HasExt(f, L".exe") || IsDir(f); }
static void PinFiles(const vector<wstring>& files) {
    bool changed = false;
    for (auto& f : files) if (Pinnable(f) && !IsPinned(f)) { gCfg.pins.push_back(f); changed = true; }
    if (changed) Repin();
}
static void MovePin(int pin, int dir) {
    bool folder = ResolvePin(gCfg.pins[pin]).folder;
    for (int j = pin + dir; j >= 0 && j < (int)gCfg.pins.size(); j += dir)
        if (ResolvePin(gCfg.pins[j]).folder == folder) { std::swap(gCfg.pins[pin], gCfg.pins[j]); Repin(); return; }
}

// ------------------------------------------------------------------ the Windows taskbar and the work area
static HWINEVENTHOOK gTbHook;
static vector<RECT> gWorkOrig;   // the work areas we replaced, one per screen
static ULONGLONG gWorkFixAt[4];

// Hides only the taskbars the dock stands in for: with "Show on every screen" off, other screens keep theirs.
static void ShowTray(bool hide) {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr));)
        if (h != TrayHostWindow()) ShowWindow(h, hide ? SW_HIDE : SW_SHOWNA);
    bool hide2 = hide && gCfg.allScreens;
    for (HWND s = nullptr; (s = FindWindowExW(nullptr, s, L"Shell_SecondaryTrayWnd", nullptr));) ShowWindow(s, hide2 ? SW_HIDE : SW_SHOWNA);
}
// With the hidden taskbar still reserving its strip, maximised windows would stop short of the edge.
static void ApplyWorkArea() {
    if (!gCfg.hideTaskbar) return;
    vector<MONITORINFO> fix;
    for (const Screen& s : gScreens) {
        MONITORINFO mi = { sizeof mi };
        if (GetMonitorInfoW(s.mon, &mi) && !EqualRect(&mi.rcWork, &mi.rcMonitor)) fix.push_back(mi);
    }
    if (fix.empty()) return;
    ULONGLONG now = GetTickCount64();
    if (now - gWorkFixAt[0] < 20000) { SetTimer(gDock, T_WORKAREA, 20000, nullptr); return; }   // Explorer keeps resetting it: back off, retry later
    memmove(gWorkFixAt, gWorkFixAt + 1, sizeof gWorkFixAt - sizeof gWorkFixAt[0]);
    gWorkFixAt[3] = now;
    for (MONITORINFO& mi : fix) {
        RECT both;
        bool known = std::any_of(gWorkOrig.begin(), gWorkOrig.end(), [&](const RECT& o) { return IntersectRect(&both, &o, &mi.rcMonitor); });
        if (!known) gWorkOrig.push_back(mi.rcWork);
        // Windows applies it to the screen the rectangle lies on. uiParam TRUE resizes maximised windows.
        // No SPIF_SENDCHANGE: that broadcast makes Explorer put its strip right back.
        SystemParametersInfoW(SPI_SETWORKAREA, TRUE, &mi.rcMonitor, 0);
    }
}
static void RestoreWorkArea() {
    vector<RECT> orig;
    orig.swap(gWorkOrig);
    for (RECT& r : orig) SystemParametersInfoW(SPI_SETWORKAREA, TRUE, &r, SPIF_SENDCHANGE);
}
static void CALLBACK TbEvent(HWINEVENTHOOK, DWORD, HWND h, LONG idObj, LONG idChild, DWORD, DWORD) {
    if (idObj != OBJID_WINDOW || idChild != CHILDID_SELF || !gCfg.hideTaskbar || h == TrayHostWindow()) return;
    wchar_t c[40];
    GetClassNameW(h, c, 40);
    if (!wcscmp(c, L"Shell_TrayWnd") || (gCfg.allScreens && !wcscmp(c, L"Shell_SecondaryTrayWnd"))) PostMessageW(gDock, WM_APP_HIDETB, 0, 0);
}
static wstring SelfPath();
// If Glide is killed it can't bring the taskbar back itself: GlideGuard.exe (guard.cpp) sleeps until this process
// ends and does it then. Started once, the first time the taskbar is hidden.
static void StartGuard() {
    static bool started;
    HANDLE self;
    if (started || !DuplicateHandle(GetCurrentProcess(), GetCurrentProcess(), GetCurrentProcess(), &self, SYNCHRONIZE, TRUE, 0)) return;
    wstring exe = SelfPath();
    exe = exe.substr(0, exe.find_last_of(L'\\') + 1) + L"GlideGuard.exe";
    wstring cmd = L"\"" + exe + L"\" " + std::to_wstring((ULONG_PTR)self);
    STARTUPINFOW si = { sizeof si };
    si.dwFlags = STARTF_FORCEOFFFEEDBACK;   // no busy cursor
    PROCESS_INFORMATION pi;
    if (CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        started = true;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(self);
}
static void ApplyTaskbar() {
    if (gTbHook) { UnhookWinEvent(gTbHook); gTbHook = nullptr; }
    if (!gCfg.hideTaskbar) { ShowTray(false); RestoreWorkArea(); return; }
    if (HWND tb = ExplorerTrayWindow()) {
        DWORD pid = 0;
        GetWindowThreadProcessId(tb, &pid);
        gTbHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, TbEvent, pid, 0, WINEVENT_OUTOFCONTEXT);
    }
    StartGuard();
    ShowTray(true);
    ApplyWorkArea();
}
// Windows places Start, Search, the notification centre and Quick Settings next to the (hidden) taskbar strip,
// which is narrower than the dock, so they open under it. While the dock is shown, slide them away from its edge by
// the difference, so they keep the gap from the dock that Windows gives them from the taskbar. Start is drawn inside
// a window as wide as the screen, so the test is where a window's side sits, not its size. Windows doesn't always
// re-place a flyout on the next open, so only windows still at Windows' own spot (within half the difference) move:
// repeated opens and Glide restarts can't walk them further. When the taskbar is on another edge than the dock,
// only a notification or Quick Settings panel that really lands on the dock is moved.
// Start and Search (the Win key, Win+S) also bring the hidden dock out, as they would the taskbar, and the dock
// stays while a shell flyout has focus. So the hooks stay on while the dock is hidden; they only wake on OS events.
static HWINEVENTHOOK gFlyHooks[3];
// 0 = not a shell flyout host, 1 = notification centre / Quick Settings, 2 = Start or Search
static int ShellFlyoutHost(DWORD pid) {   // not cached: Windows reuses pids, and the lookup takes microseconds
    wstring p = ProcessPath(pid);
    const wchar_t* n = PathFindFileNameW(p.c_str());
    return !_wcsicmp(n, L"StartMenuExperienceHost.exe") || !_wcsicmp(n, L"SearchHost.exe") ? 2
          : !_wcsicmp(n, L"ShellExperienceHost.exe") || !_wcsicmp(n, L"ShellHost.exe") ? 1 : 0;
}
static bool ShellFlyoutFocused() {
    DWORD pid = 0;
    HWND fg = GetForegroundWindow();
    return fg && GetWindowThreadProcessId(fg, &pid) && ShellFlyoutHost(pid);
}
// The taskbar on a screen and the edge it sits on. A hidden taskbar keeps its rect; the work area can't be trusted,
// since Glide resets it to the whole screen.
static bool TaskbarOn(const Screen& s, RECT& tb, Edge& e) {
    auto here = [&](HWND h) { return h && MonitorFromWindow(h, MONITOR_DEFAULTTONULL) == s.mon && GetWindowRect(h, &tb); };
    bool found = here(ExplorerTrayWindow());
    for (HWND h = nullptr; !found && (h = FindWindowExW(nullptr, h, L"Shell_SecondaryTrayWnd", nullptr));) found = here(h);
    if (!found) return false;
    bool column = Height(tb) > Width(tb);
    bool far_ = column ? tb.left + tb.right > s.rc.left + s.rc.right : tb.top + tb.bottom > s.rc.top + s.rc.bottom;
    e = column ? (far_ ? Edge::Right : Edge::Left) : (far_ ? Edge::Bottom : Edge::Top);
    return true;
}
static void CALLBACK FlyEvent(HWINEVENTHOOK, DWORD, HWND h, LONG idObj, LONG idChild, DWORD, DWORD) {
    if (idObj != OBJID_WINDOW || idChild != CHILDID_SELF || !h || GetAncestor(h, GA_ROOT) != h) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    int host = ShellFlyoutHost(pid);
    if (!host) return;
    RECT r;
    if (!GetWindowRect(h, &r)) return;
    int on = ScreenOf(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST));
    if (on < 0) return;   // that screen has its own taskbar
    const Screen& scr = gScreens[on];
    RECT tb;
    Edge te = gCfg.edge;
    bool hasBar = TaskbarOn(scr, tb, te);
    int barDepth = hasBar ? DepthOf(tb, scr.rc, te) + (IsColumn(te) ? Width(tb) : Height(tb)) : 0;
    // a window that also covers the taskbar is not a flyout Windows placed beside it
    if (hasBar && DepthOf(r, scr.rc, te) < barDepth) return;
    if (host == 2 && !DockOutOn(on) && FullscreenLevel(scr.mon) < 2) { Show(on); gByStart = true; }
    if (!gVisible || gCur != on) return;
    const Edge e = gCfg.edge;
    bool beside = hasBar && te == e;
    RECT both;
    if (!beside && (host == 2 || !IntersectRect(&both, &r, &gPanelScr))) return;
    int from = beside ? barDepth : 0;   // where Windows measured from
    int dx = (int)gMargin + (IsColumn(e) ? Width(gPanelScr) : Height(gPanelScr)) - from;   // how much deeper the dock reaches
    int gap = DepthOf(r, scr.rc, e) - from;
    if (dx <= 0 || gap < 0 || gap >= dx / 2) return;   // covered by the taskbar already, or already moved
    int by = -OutSign(e) * dx;
    SetWindowPos(h, nullptr, r.left + (IsColumn(e) ? by : 0), r.top + (IsColumn(e) ? 0 : by), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
// Focus moved (Start or Search closing): if they brought the dock out, check now instead of on the next 100 ms tick.
static void CALLBACK FgEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (gByStart && gVisible && gSlideTarget == 1) HideCheck();
}
static void FlyoutHook(bool on) {
    for (int i = 0; i < 3; i++) {
        if (gFlyHooks[i]) { UnhookWinEvent(gFlyHooks[i]); gFlyHooks[i] = nullptr; }
        if (i == 2) {
            if (on) gFlyHooks[2] = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, FgEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            continue;
        }
        DWORD ev = i ? EVENT_OBJECT_UNCLOAKED : EVENT_OBJECT_SHOW;
        if (on) gFlyHooks[i] = SetWinEventHook(ev, ev, nullptr, FlyEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
}
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS*) {
    ShowTray(false);   // never leave the user without a taskbar
    RestoreWorkArea();
    return EXCEPTION_CONTINUE_SEARCH;
}

// ------------------------------------------------------------------ autostart, Start menu entry, our tray icon
static wstring SelfPath() { wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH); return exe; }
static bool AutoStartOn() {
    wchar_t b[MAX_PATH * 2]; DWORD sz = sizeof b;
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kApp, RRF_RT_REG_SZ, nullptr, b, &sz) == ERROR_SUCCESS;
}
static void SetAutoStart(bool on) {
    if (on) {
        wstring v = L"\"" + SelfPath() + L"\"";
        RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kApp, REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kApp);
}
// A Start menu entry, so Glide can be found and started again like any installed app.
static void EnsureStartMenuEntry() {
    wstring lnk = KnownFolder(FOLDERID_Programs) + L"\\Glide.lnk", exe = SelfPath();
    IShellLinkW* sl;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl)))) return;
    IPersistFile* pf;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) {
        wchar_t cur[MAX_PATH] = {};
        if (FAILED(pf->Load(lnk.c_str(), STGM_READ)) || FAILED(sl->GetPath(cur, MAX_PATH, nullptr, 0)) || _wcsicmp(cur, exe.c_str())) {
            wstring dir = exe.substr(0, exe.find_last_of(L'\\'));
            sl->SetPath(exe.c_str());
            sl->SetWorkingDirectory(dir.c_str());
            sl->SetDescription(L"Glide \u2014 the dock that glides in from the edge of your screen");
            pf->Save(lnk.c_str(), TRUE);
        }
        pf->Release();
    }
    sl->Release();
}

static HICON gSmallIcon;
static void AddOwnTrayIcon() {
    NOTIFYICONDATAW n = { sizeof n };
    n.hWnd = gDock; n.uID = 1;
    n.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    n.uCallbackMessage = WM_APP_TRAYICON;
    n.hIcon = gSmallIcon;
    wcscpy_s(n.szTip, L"Glide");
    if (!Shell_NotifyIconW(NIM_ADD, &n)) Shell_NotifyIconW(NIM_MODIFY, &n);
    n.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &n);
}
static void RemoveOwnTrayIcon() {
    NOTIFYICONDATAW n = { sizeof n };
    n.hWnd = gDock; n.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &n);
}

// ------------------------------------------------------------------ context menus
static vector<wstring> RecentDocs(const wstring& aumid) {
    vector<wstring> out;
    if (aumid.empty()) return out;
    IApplicationDocumentLists* dl;
    if (FAILED(CoCreateInstance(CLSID_ApplicationDocumentLists, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dl)))) return out;
    IObjectArray* arr;
    if (SUCCEEDED(dl->SetAppID(aumid.c_str())) && SUCCEEDED(dl->GetList(ADLT_RECENT, 10, IID_PPV_ARGS(&arr)))) {
        UINT n = 0;
        arr->GetCount(&n);
        for (UINT k = 0; k < n && out.size() < 8; k++) {
            IShellItem* si;
            if (SUCCEEDED(arr->GetAt(k, IID_PPV_ARGS(&si)))) {
                PWSTR p;
                if (SUCCEEDED(si->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out.push_back(p); CoTaskMemFree(p); }
                si->Release();
            }
        }
        arr->Release();
    }
    dl->Release();
    return out;
}

enum {
    C_OPEN = 1, C_NEW, C_ADMIN, C_PIN, C_UNPIN, C_UP, C_DOWN, C_LOCATION, C_CLOSE, C_EMPTYBIN, C_WINX, C_TASKMGR, C_SETTINGS,
    C_DATETIME, C_SOUND, C_NETWORK, C_BLUETOOTH, C_SHOWFILE, C_TASKBARSET, C_KILL,
    C_ZOOM = 40, C_PREVIEWS, C_HIDETB, C_AUTOSTART, C_LOOK, C_EDIT, C_RELOAD, C_QUIT, C_ALLSCREENS,
    C_RECENT_BASE = 100
};

static void ReloadAll();

// The menus are ordinary Win32 popup menus (keyboard, submenus and dismissal come for free) with owner-drawn
// rows, in the same colours, text and corners as the panels (theme.h), minus the blur, which Windows doesn't give menus.
// Rows are only measured and painted while a menu is open; nothing is kept afterwards.
struct MenuRow { wstring text; HMENU sub = nullptr; bool sep = false, header = false, checked = false, disabled = false, gutter = false; };
static std::deque<MenuRow> gMenuRows;
static Surface gMenuSurf;
static HBRUSH gMenuBrush;
static COLORREF MenuBg() { return RGB(gLook.surface.r, gLook.surface.g, gLook.surface.b); }
static void OwnerDrawMenu(HMENU m) {
    int n = GetMenuItemCount(m);
    bool gutter = false;
    for (int k = 0; k < n; k++) if (GetMenuState(m, k, MF_BYPOSITION) & MF_CHECKED) gutter = true;
    for (int k = 0; k < n; k++) {
        wchar_t buf[512] = {};
        MENUITEMINFOW mi = { sizeof mi };
        mi.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_SUBMENU | MIIM_ID | MIIM_STRING;
        mi.dwTypeData = buf; mi.cch = ARRAYSIZE(buf) - 1;
        if (!GetMenuItemInfoW(m, k, TRUE, &mi)) continue;
        MenuRow& r = gMenuRows.emplace_back();
        r.text = buf; r.sub = mi.hSubMenu; r.gutter = gutter;
        r.sep = (mi.fType & MFT_SEPARATOR) != 0;
        r.checked = (mi.fState & MFS_CHECKED) != 0;
        r.disabled = (mi.fState & MFS_DISABLED) != 0;
        r.header = r.disabled && !mi.wID && !mi.hSubMenu && !r.sep;   // greyed, command-less rows are section titles
        MENUITEMINFOW od = { sizeof od };
        od.fMask = MIIM_FTYPE | MIIM_DATA;
        od.fType = (mi.fType & ~MFT_STRING) | MFT_OWNERDRAW;
        od.dwItemData = (ULONG_PTR)&r;
        SetMenuItemInfoW(m, k, TRUE, &od);
        if (r.sub) OwnerDrawMenu(r.sub);
    }
    // the frame around the rows (its top and bottom padding) in the same colour as the rows
    MENUINFO inf = { sizeof inf };
    inf.fMask = MIM_BACKGROUND;
    inf.hbrBack = gMenuBrush;
    SetMenuInfo(m, &inf);
}
static TFont* MenuFont(const MenuRow& r) { return r.header ? SmallStrong() : Body(); }
static void MeasureMenuRow(MEASUREITEMSTRUCT* mis) {
    auto* r = (MenuRow*)mis->itemData;
    if (!r) return;
    if (r->sep) { mis->itemWidth = 0; mis->itemHeight = (UINT)S(9.f); return; }
    float tw = TextWidth(r->text, MenuFont(*r));
    float w = S(16.f) + (r->gutter ? S(28.f) : 0.f) + tw + S(r->sub ? 44.f : 28.f);
    w = std::max(w, S(r->header ? 0.f : 180.f));
    // Windows adds a check-mark's width to every owner-drawn row; take it back so our padding is the padding
    mis->itemWidth = (UINT)std::max(1.f, w - (float)(GetSystemMetrics(SM_CXMENUCHECK) - 1));
    mis->itemHeight = (UINT)S(r->header ? 32.f : theme::kMenuRow);
}
static void DrawMenuRow(DRAWITEMSTRUCT* dis) {
    auto* r = (MenuRow*)dis->itemData;
    if (!r) return;
    RECT rc = dis->rcItem;
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    gMenuSurf.Ensure(w, h);
    {
        Bitmap bm(w, h, w * 4, PixelFormat32bppPARGB, gMenuSurf.bits);
        Graphics g(&bm);
        gTextSurf = &gMenuSurf;
        Prep(g);
        COLORREF bg = MenuBg();
        g.Clear(Color(255, GetRValue(bg), GetGValue(bg), GetBValue(bg)));
        if (r->sep) {
            SolidBrush line(C(gLook.line));
            g.FillRectangle(&line, 0, h / 2, w, std::max(1, (int)S(1)));
        } else {
            bool hot = (dis->itemState & ODS_SELECTED) && !r->disabled;
            if (hot) FillRound(g, Hover(), RectF(S(theme::kInset), 0, (float)w - S(2 * theme::kInset), (float)h), theme::Inner(GlassRadius(), S(theme::kInset)));
            Color fg = r->header ? Text2() : r->disabled ? Off() : Text();
            float x = S(16);
            if (r->gutter) {
                if (r->checked) {   // a Fluent-style tick, centred in the gutter
                    float cx = x + S(8.f), cy = h / 2.f;
                    Pen pen(fg, S(1.4f));
                    pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound); pen.SetLineJoin(LineJoinRound);
                    PointF pts[] = { { cx - S(5), cy + S(0.5f) }, { cx - S(1.5f), cy + S(4) }, { cx + S(5.5f), cy - S(4) } };
                    g.DrawLines(&pen, pts, 3);
                }
                x += S(28);
            }
            float right = (float)w - S(r->sub ? 36.f : 16.f);
            Txt(g, r->text, RectF(x, 0, right - x, (float)h), MenuFont(*r), fg);
            if (r->sub) {   // our own chevron; the system's is clipped away below
                float cx = (float)w - S(20.f), cy = h / 2.f;
                Pen pen(r->disabled ? Off() : Text2(), S(1.2f));
                pen.SetStartCap(LineCapRound); pen.SetEndCap(LineCapRound); pen.SetLineJoin(LineJoinRound);
                PointF pts[] = { { cx - S(2), cy - S(4) }, { cx + S(2), cy }, { cx - S(2), cy + S(4) } };
                g.DrawLines(&pen, pts, 3);
            }
        }
        g.Flush(FlushIntentionSync);
        gTextSurf = nullptr;
    }
    BitBlt(dis->hDC, rc.left, rc.top, w, h, gMenuSurf.dc, 0, 0, SRCCOPY);
    // Windows paints a submenu arrow after we return; keep it off our row
    ExcludeClipRect(dis->hDC, rc.left, rc.top, rc.right, rc.bottom);
}

// An owner-drawn menu window draws a 1 px light grey classic frame around the rows; paint it in the rows'
// colour instead (on screen and in the WM_PRINT copy Windows uses for the fade-in). DWM adds its own subtle rim.
static void PaintMenuFrame(HWND h, HDC dc) {
    if (!gMenuBrush) return;
    RECT wr, cr;
    GetWindowRect(h, &wr);
    GetClientRect(h, &cr);
    MapWindowPoints(h, nullptr, (POINT*)&cr, 2);
    OffsetRect(&cr, -wr.left, -wr.top);
    OffsetRect(&wr, -wr.left, -wr.top);
    int saved = SaveDC(dc);
    ExcludeClipRect(dc, cr.left, cr.top, cr.right, cr.bottom);
    FillRect(dc, &wr, gMenuBrush);
    RestoreDC(dc, saved);
}
static LRESULT CALLBACK MenuWndSub(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    switch (m) {
    case WM_CREATE: {   // Windows 11 only rounds menus that aren't owner-drawn; round ours like the system's
        DWM_WINDOW_CORNER_PREFERENCE cp = DWMWCP_ROUND;
        DwmSetWindowAttribute(h, DWMWA_WINDOW_CORNER_PREFERENCE, &cp, sizeof cp);
        break;
    }
    case WM_NCPAINT: {
        LRESULT r = DefSubclassProc(h, m, w, l);
        if (HDC dc = GetWindowDC(h)) { PaintMenuFrame(h, dc); ReleaseDC(h, dc); }
        return r;
    }
    case WM_PRINT: {
        LRESULT r = DefSubclassProc(h, m, w, l);
        if (l & PRF_NONCLIENT) PaintMenuFrame(h, (HDC)w);
        return r;
    }
    case WM_NCDESTROY: RemoveWindowSubclass(h, MenuWndSub, id); break;
    }
    return DefSubclassProc(h, m, w, l);
}

// Subclass each menu window as it is created, before it shows. A CBT hook, because Windows doesn't pass a menu
// window's WM_CREATE to call-window hooks. It lives only while a menu is open, on this thread.
static LRESULT CALLBACK MenuWndHook(int code, WPARAM w, LPARAM l) {
    wchar_t cls[16];
    if (code == HCBT_CREATEWND && GetClassNameW((HWND)w, cls, ARRAYSIZE(cls)) && !wcscmp(cls, L"#32768"))
        SetWindowSubclass((HWND)w, MenuWndSub, 1, 0);
    return CallNextHookEx(nullptr, code, w, l);
}

// Windows closes a popup menu on an outside click, Alt+Tab or the Win key only if its owner is the foreground
// window. An open Start, Search or notification centre can refuse that to the dock and is drawn above every
// normal topmost window, so the menu would open behind it and never close. Close the flyout first.
// Returns the window to hand the focus back to afterwards.
static HWND MenuTakeFocus() {
    if (ShellFlyoutFocused()) {
        SendKeys({ VK_ESCAPE });
        for (int k = 0; k < 40 && (!GetForegroundWindow() || ShellFlyoutFocused()); k++) Sleep(10);
    }
    HWND prev = ShellFlyoutFocused() ? nullptr : GetForegroundWindow();
    SetForegroundWindow(gDock);
    return prev;
}
// Safety nets for a menu whose owner isn't, or is no longer, the foreground window. Both live only while a menu is open.
static void CALLBACK MenuFgEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    HWND fg = GetForegroundWindow();   // events arrive late: ask where the focus is now
    if (fg && fg != gDock) EndMenu();
}
static LRESULT CALLBACK MenuMouseHook(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && (w == WM_LBUTTONDOWN || w == WM_RBUTTONDOWN || w == WM_MBUTTONDOWN)) {
        HWND at = WindowFromPoint(((MSLLHOOKSTRUCT*)l)->pt);
        if (!at || GetWindowThreadProcessId(at, nullptr) != GetCurrentThreadId()) EndMenu();
    }
    return CallNextHookEx(nullptr, code, w, l);
}

static int RunMenu(HMENU m) {
    POINT pt; GetCursorPos(&pt);
    gMenuBrush = CreateSolidBrush(MenuBg());
    OwnerDrawMenu(m);
    gMenuOpen = true;
    KillTimer(gDock, T_HOVERPOP);
    Kick();
    RenderDock();
    HWND prev = MenuTakeFocus();
    // open clear of the dock with the same gap as its popups, never under it; Windows flips it to stay on screen
    const Edge e = gCfg.edge, in = Opposite(e);
    TPMPARAMS tp = { sizeof tp };
    tp.rcExclude = gPanelScr;
    Grow(tp.rcExclude, in, (int)S(12));
    LONG& at = IsColumn(e) ? pt.x : pt.y;
    at = OutSign(in) > 0 ? std::max(at, Side(tp.rcExclude, in)) : std::min(at, Side(tp.rcExclude, in));
    UINT align = e == Edge::Right ? TPM_RIGHTALIGN : e == Edge::Bottom ? TPM_BOTTOMALIGN : 0;   // 0: right of and below the point
    align |= IsColumn(e) ? TPM_HORIZONTAL : TPM_VERTICAL;
    HHOOK hook = SetWindowsHookExW(WH_CBT, MenuWndHook, nullptr, GetCurrentThreadId());
    HWINEVENTHOOK fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, MenuFgEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    HHOOK mouse = GetForegroundWindow() == gDock ? nullptr : SetWindowsHookExW(WH_MOUSE_LL, MenuMouseHook, gInst, 0);
    int cmd = (int)TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | align, pt.x, pt.y, gDock, &tp);
    if (mouse) UnhookWindowsHookEx(mouse);
    if (fgHook) UnhookWinEvent(fgHook);
    if (hook) UnhookWindowsHookEx(hook);
    PostMessageW(gDock, WM_NULL, 0, 0);
    gMenuRows.clear();
    gMenuSurf.Free();
    DeleteObject(gMenuBrush);
    gMenuBrush = nullptr;
    gMenuOpen = false;
    gLastInside = Now();
    if (prev && IsWindow(prev) && GetForegroundWindow() == gDock) SetForegroundWindow(prev);
    Kick();
    return cmd;
}

static void AppendSettings(HMENU s) {
    AppendMenuW(s, MF_STRING, C_LOOK, L"Appearance\u2026");   // position, theme, size, font and accent
    AppendMenuW(s, MF_STRING | (gCfg.hoverZoom > 100 ? MF_CHECKED : 0), C_ZOOM, L"Magnify on hover");
    AppendMenuW(s, MF_STRING | (gCfg.previews ? MF_CHECKED : 0), C_PREVIEWS, L"Window previews on hover");
    AppendMenuW(s, MF_STRING | (gCfg.hideTaskbar ? MF_CHECKED : 0), C_HIDETB, L"Hide the Windows taskbar");
    AppendMenuW(s, MF_STRING | (gCfg.allScreens ? MF_CHECKED : 0), C_ALLSCREENS, L"Show on every screen");
    AppendMenuW(s, MF_STRING | (AutoStartOn() ? MF_CHECKED : 0), C_AUTOSTART, L"Start with Windows");
    AppendMenuW(s, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(s, MF_STRING, C_EDIT, L"Edit settings file\u2026");
    AppendMenuW(s, MF_STRING, C_RELOAD, L"Reload settings");
    AppendMenuW(s, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(s, MF_STRING, C_QUIT, L"Quit Glide");
}
static void AppendGlideMenu(HMENU m) {
    HMENU s = CreatePopupMenu();
    AppendSettings(s);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_POPUP, (UINT_PTR)s, L"Glide");
}

// Switches to changed settings, redoing only what they affect.
static void UseConfig(const Config& next) {
    bool screens = next.allScreens != gCfg.allScreens, taskbar = screens || next.hideTaskbar != gCfg.hideTaskbar;
    bool moved = screens || next.edge != gCfg.edge;
    if (screens) { ShowTray(false); RestoreWorkArea(); }   // put every taskbar back, then hide the ones the dock now stands in for
    if (moved) TakeDown();   // from its old place, before anything is measured for the new one
    gCfg = next;
    ReloadAll();
    if (taskbar) ApplyTaskbar();
    if (moved) {
        gPeekUntil = Now() + 1.5;   // the pointer is still at the old place: stay long enough to be seen at the new one
        Show(gCur);
    }
}

// The appearance panel, beside the background-apps button. It stays a few seconds without the pointer, because a change
// can move it away from under it.
static void OpenLook() {
    if (!gVisible || gSlideTarget == 0) Show(gCur);
    int i = FindItem(L"tray");
    if (i < 0) return;
    OpenPanel(5, i);
    gPeekUntil = gPopLastIn = Now() + 3;
}
static void PickLook(int arg) {
    const LookGroup& grp = kLookGroups[arg / 16];
    Config next = gCfg;
    grp.pick(next, arg % 16);
    UseConfig(next);
    SaveConfig();
    OpenLook();
}

static bool HandleSettings(int cmd) {
    Config next = gCfg;
    switch (cmd) {
    case C_ZOOM: next.hoverZoom = next.hoverZoom > 100 ? 100 : 116; break;
    case C_PREVIEWS: next.previews = !next.previews; break;
    case C_HIDETB: next.hideTaskbar = !next.hideTaskbar; break;
    case C_ALLSCREENS: next.allScreens = !next.allScreens; break;
    case C_LOOK: OpenLook(); return true;
    case C_AUTOSTART: SetAutoStart(!AutoStartOn()); return true;
    case C_EDIT: Open(L"notepad.exe", (L"\"" + gCfgPath + L"\"").c_str()); return true;
    case C_RELOAD: {
        Config old = gCfg;
        LoadConfig();
        next = gCfg;
        gCfg = old;
        UseConfig(next);
        return true;
    }
    case C_QUIT: DestroyWindow(gDock); return true;
    default: return false;
    }
    UseConfig(next);
    SaveConfig();
    return true;
}

// right-click on Glide's own tray icon (in the background-apps panel)
static void GlideMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"Glide");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendSettings(m);
    int cmd = RunMenu(m);
    DestroyMenu(m);
    if (cmd) HandleSettings(cmd);
}

// ------------------------------------------------------------------ end task
// "End task" force-ends an app at once, like Task Manager's End task: every process running the app's exe
// (so apps hiding in the tray, e.g. Discord, are caught too), the processes behind its windows, and
// everything those started. Only built when the menu opens; nothing runs in the background.
static ULONGLONG ProcessStart(DWORD pid) {   // 0 when Windows won't say
    FILETIME c = {}, e, k, u;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) { GetProcessTimes(p, &c, &e, &k, &u); CloseHandle(p); }
    return ((ULONGLONG)c.dwHighDateTime << 32) | c.dwLowDateTime;
}
// A process keeps its parent's pid after the parent is gone, and Windows may give that pid to another program:
// only a process that started after `parent` can really be its child.
static bool IsChildOf(DWORD pid, DWORD parent) { ULONGLONG c = ProcessStart(pid), p = ProcessStart(parent); return c && p && c >= p; }
struct KillTarget { DWORD pid; wstring path; };
static bool NeverKill(const wstring& path) {
    static const wchar_t* shell[] = { L"explorer.exe", L"ApplicationFrameHost.exe", L"dwm.exe", L"csrss.exe", L"winlogon.exe",
        L"svchost.exe", L"lsass.exe", L"services.exe", L"smss.exe", L"wininit.exe", L"sihost.exe", L"ShellExperienceHost.exe",
        L"StartMenuExperienceHost.exe", L"SearchHost.exe", L"TextInputHost.exe" };
    const wchar_t* f = PathFindFileNameW(path.c_str());
    for (auto n : shell) if (!_wcsicmp(f, n)) return true;
    return false;
}
static vector<KillTarget> KillTargets(const Item& it) {
    vector<KillTarget> out;
    if (it.kind != KApp) return out;
    std::set<DWORD> roots;
    for (HWND h : it.wins) if (IsWindow(h)) { DWORD pid = GetWinInfo(h).pid; if (pid) roots.insert(pid); }
    std::map<DWORD, DWORD> parent;
    std::map<DWORD, wstring> name;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe = { sizeof pe };
    if (Process32FirstW(s, &pe)) do { parent[pe.th32ProcessID] = pe.th32ParentProcessID; name[pe.th32ProcessID] = pe.szExeFile; } while (Process32NextW(s, &pe));
    CloseHandle(s);
    if (!it.exe.empty()) {
        const wchar_t* f = PathFindFileNameW(it.exe.c_str());
        for (auto& [pid, n] : name)
            if (!_wcsicmp(n.c_str(), f) && SameAppExe(it.exe, ProcessPath(pid))) roots.insert(pid);
    }
    std::set<DWORD> all;
    for (DWORD r : roots) {
        if (r <= 4 || r == gSelfPid || !name.count(r)) continue;
        wstring path = ProcessPath(r);
        if (path.empty() || NeverKill(path)) continue;
        all.insert(r);
    }
    // children (helpers, renderers) go with their app; repeat until no new ones turn up. A child with
    // its own dock icon (a game started from Steam, a program started from a terminal) is a separate
    // app: it and whatever it started are left alone.
    std::set<DWORD> otherApps;
    vector<HWND> tops;
    EnumWindows(EnumTop, (LPARAM)&tops);
    for (HWND h : tops)
        if (std::find(it.wins.begin(), it.wins.end(), h) == it.wins.end()) { DWORD pid = GetWinInfo(h).pid; if (pid && !all.count(pid)) otherApps.insert(pid); }
    for (bool grew = true; grew;) {
        grew = false;
        for (auto& [pid, par] : parent)
            if (!all.count(pid) && all.count(par) && !otherApps.count(pid) && pid != gSelfPid && pid > 4 && IsChildOf(pid, par)) { all.insert(pid); grew = true; }
    }
    for (DWORD pid : all) {
        wstring path = ProcessPath(pid);
        if (!path.empty() && !NeverKill(path)) out.push_back({ pid, path });
    }
    return out;
}
static void KillTask(const vector<KillTarget>& targets) {
    for (auto& t : targets) {
        HANDLE p = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, t.pid);
        if (!p) continue;   // e.g. an elevated app: Windows won't let a normal process end it
        wchar_t b[MAX_PATH * 2]; DWORD n = ARRAYSIZE(b);
        // the menu may have stayed open a while: only end it if the pid still runs the same exe
        if (QueryFullProcessImageNameW(p, 0, b, &n) && EqI(t.path, b)) TerminateProcess(p, 1);
        CloseHandle(p);
    }
}

static void ContextMenu(int i) {
    ClosePopup();
    HMENU m = CreatePopupMenu();
    Item it;
    if (i >= 0 && i < (int)gItems.size()) it = gItems[i]; else it.kind = KSep;
    vector<wstring> recent;
    vector<KillTarget> kill;
    bool fileLaunch = !it.launch.empty() && !StartsWithI(it.launch, kAppsFolder);
    switch (it.kind) {
    case KApp:
        recent = RecentDocs(it.aumid);
        if (!recent.empty()) {
            AppendMenuW(m, MF_STRING | MF_GRAYED, 0, L"Recent");
            for (size_t k = 0; k < recent.size(); k++) AppendMenuW(m, MF_STRING, C_RECENT_BASE + k, PathFindFileNameW(recent[k].c_str()));
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(m, MF_STRING, C_NEW, it.wins.empty() ? L"Open" : L"New window");
        if (fileLaunch) AppendMenuW(m, MF_STRING, C_ADMIN, L"Run as administrator");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        if (it.pin >= 0) {
            AppendMenuW(m, MF_STRING, C_UNPIN, L"Remove from dock");
            AppendMenuW(m, MF_STRING, C_UP, IsColumn(gCfg.edge) ? L"Move up" : L"Move left");
            AppendMenuW(m, MF_STRING, C_DOWN, IsColumn(gCfg.edge) ? L"Move down" : L"Move right");
        } else if (!it.launch.empty()) AppendMenuW(m, MF_STRING, C_PIN, L"Keep in dock");
        if (fileLaunch || !it.exe.empty()) AppendMenuW(m, MF_STRING, C_LOCATION, L"Open file location");
        if (!it.wins.empty()) {
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, C_CLOSE, it.wins.size() > 1 ? (L"Close all " + std::to_wstring(it.wins.size()) + L" windows").c_str() : L"Close window");
        }
        kill = KillTargets(it);
        if (!kill.empty()) {
            if (it.wins.empty()) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, C_KILL, L"End task");
        }
        break;
    case KFolder:
        AppendMenuW(m, MF_STRING, C_OPEN, L"Open folder");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, C_UNPIN, L"Remove from dock");
        AppendMenuW(m, MF_STRING, C_UP, IsColumn(gCfg.edge) ? L"Move up" : L"Move left");
        AppendMenuW(m, MF_STRING, C_DOWN, IsColumn(gCfg.edge) ? L"Move down" : L"Move right");
        break;
    case KTrash:
        AppendMenuW(m, MF_STRING, C_OPEN, L"Open");
        AppendMenuW(m, MF_STRING | (gTrashState ? 0 : MF_GRAYED), C_EMPTYBIN, L"Empty Recycle Bin\u2026");
        break;
    case KStart:
        AppendMenuW(m, MF_STRING, C_WINX, L"Power user menu");
        AppendMenuW(m, MF_STRING, C_TASKMGR, L"Task Manager");
        AppendMenuW(m, MF_STRING, C_SETTINGS, L"Settings");
        AppendMenuW(m, MF_STRING, C_TASKBARSET, L"Taskbar settings");
        break;
    case KNet: AppendMenuW(m, MF_STRING, C_NETWORK, L"Network settings"); break;
    case KBt: AppendMenuW(m, MF_STRING, C_BLUETOOTH, L"Bluetooth settings"); break;
    case KSound: AppendMenuW(m, MF_STRING, C_SOUND, L"Sound settings"); break;
    case KClock: AppendMenuW(m, MF_STRING, C_DATETIME, L"Date and time settings"); break;
    default: break;
    }
    AppendGlideMenu(m);
    int cmd = RunMenu(m);
    DestroyMenu(m);
    if (!cmd || HandleSettings(cmd)) return;

    int idx = FindItem(it.key);   // the model may have been rebuilt while the menu was open
    if (cmd >= C_RECENT_BASE && cmd < C_RECENT_BASE + (int)recent.size()) { Open(recent[cmd - C_RECENT_BASE].c_str()); return; }
    switch (cmd) {
    case C_NEW: if (idx >= 0) Launch(gItems[idx]); break;
    case C_ADMIN: if (idx >= 0) Launch(gItems[idx], L"", L"runas"); break;
    case C_OPEN:
        if (it.kind == KTrash) Open(L"explorer.exe", L"shell:RecycleBinFolder");
        else Open(it.launch.c_str());
        break;
    case C_PIN: if (!IsPinned(it.launch)) { gCfg.pins.push_back(it.launch); Repin(); } break;
    case C_UNPIN:
        if (it.pin >= 0 && it.pin < (int)gCfg.pins.size() && it.key == L"pin:" + gCfg.pins[it.pin]) { gCfg.pins.erase(gCfg.pins.begin() + it.pin); Repin(); }
        break;
    case C_UP: case C_DOWN:
        if (it.pin >= 0 && it.pin < (int)gCfg.pins.size() && it.key == L"pin:" + gCfg.pins[it.pin]) MovePin(it.pin, cmd == C_UP ? -1 : 1);
        break;
    case C_LOCATION: {
        wstring target = !it.exe.empty() ? it.exe : it.launch;
        Open(L"explorer.exe", (L"/select,\"" + target + L"\"").c_str());
        break;
    }
    case C_CLOSE: for (HWND h : it.wins) if (IsWindow(h)) PostMessageW(h, WM_CLOSE, 0, 0); break;
    case C_KILL: KillTask(kill); break;
    case C_EMPTYBIN: SHEmptyRecycleBinW(gDock, nullptr, 0); RefreshTrash(); Repin(); break;   // Windows asks for confirmation
    case C_WINX: SendKeys({ VK_LWIN, 'X' }); break;
    case C_TASKMGR: SendKeys({ VK_CONTROL, VK_SHIFT, VK_ESCAPE }); break;
    case C_SETTINGS: Open(L"ms-settings:"); break;
    case C_TASKBARSET: Open(L"ms-settings:taskbar"); break;
    case C_DATETIME: Open(L"ms-settings:dateandtime"); break;
    case C_SOUND: Open(L"ms-settings:sound"); break;
    case C_NETWORK: Open(L"ms-settings:network"); break;
    case C_BLUETOOTH: Open(L"ms-settings:bluetooth"); break;
    default: break;
    }
}

static void StackRowMenu(const PopRow& r) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, C_OPEN, L"Open");
    AppendMenuW(m, MF_STRING, C_SHOWFILE, L"Show in folder");
    wstring path = r.path;
    int cmd = RunMenu(m);
    DestroyMenu(m);
    if (cmd == C_OPEN) Open(path.c_str());
    else if (cmd == C_SHOWFILE) Open(L"explorer.exe", (L"/select,\"" + path + L"\"").c_str());
    if (cmd) ClosePopup();
}

// ------------------------------------------------------------------ control centre / tray clicks
static void SetVolumeFromX(float x) {
    float v = std::clamp((x - gSliderTrack.X) / gSliderTrack.Width, 0.f, 1.f);
    AudioSetVolume(v);
    gAud.volume = v;
    if (v > 0) gAud.muted = false;
    RenderPopup();
    Kick();
}

static void ClickHot(const Hot& h, bool right) {
    POINT pt; GetCursorPos(&pt);
    switch (h.id) {
    case H_WIFI_TOGGLE: RadioSet(RADIO_WIFI, !gNet.wifiOn); break;
    case H_WIFI_OPEN: case H_WIFI_MORE: ClosePopup(); Open(L"ms-settings:network-wifi"); break;
    case H_WIFI_NET:
        if (h.arg < (int)gNets.size()) {
            const WifiNetwork& w = gNets[h.arg];
            if (w.connected) WifiDisconnect();
            else if (!WifiConnect(w)) { ClosePopup(); Open(L"ms-availablenetworks:"); }   // new network: Windows asks for the password
        }
        break;
    case H_ETH: ClosePopup(); Open(L"ms-settings:network-ethernet"); break;
    case H_BT_TOGGLE: RadioSet(RADIO_BT, RadioGet(RADIO_BT) != 1); break;
    case H_BT_OPEN: ClosePopup(); Open(L"ms-settings:bluetooth"); break;
    case H_MUTE: AudioSetMute(!gAud.muted); gAud.muted = !gAud.muted; RenderPopup(); Kick(); break;
    case H_DEV:
        if (h.arg < (int)gDevs.size() && AudioSetDefault(gDevs[h.arg].id)) {
            for (size_t k = 0; k < gDevs.size(); k++) gDevs[k].isDefault = (int)k == h.arg;
            RenderPopup();
        }
        break;
    case H_SOUND_OPEN: ClosePopup(); Open(L"ms-settings:sound"); break;
    case H_LOOK: PickLook(h.arg); break;
    case H_TRAY: {
        auto& icons = TrayIcons();
        if (h.arg < (int)gTrayView.size() && gTrayView[h.arg] < icons.size()) {
            TrayIcon t = icons[gTrayView[h.arg]];
            if (!right) ClosePopup();
            TrayInvoke(t, right, pt);
        }
        break;
    }
    }
}

// ------------------------------------------------------------------ drag and drop
static vector<wstring> FilesFrom(IDataObject* d) {
    vector<wstring> v;
    FORMATETC fe = { CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM sm;
    if (SUCCEEDED(d->GetData(&fe, &sm))) {
        if (HDROP hd = (HDROP)GlobalLock(sm.hGlobal)) {
            UINT n = DragQueryFileW(hd, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < n; i++) { wchar_t p[MAX_PATH * 2]; if (DragQueryFileW(hd, i, p, ARRAYSIZE(p))) v.push_back(p); }
            GlobalUnlock(sm.hGlobal);
        }
        ReleaseStgMedium(&sm);
    }
    return v;
}
static DWORD DropEffectFor(int i) {
    if (gDragFiles.empty()) return DROPEFFECT_NONE;
    if (i >= 0 && gItems[i].kind == KApp) return StartsWithI(gItems[i].launch, kAppsFolder) || gItems[i].launch.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;
    if (i >= 0 && gItems[i].kind != KStart) return DROPEFFECT_NONE;
    for (auto& f : gDragFiles) if (Pinnable(f) && !IsPinned(f)) return DROPEFFECT_LINK;
    return DROPEFFECT_NONE;
}

struct DropTarget : IDropTarget {
    LONG ref = 1;
    int edge;   // the screen whose trigger strip this is, or -1 for the dock itself
    explicit DropTarget(int e) : edge(e) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** pp) override {
        if (riid == IID_IUnknown || riid == IID_IDropTarget) { *pp = this; AddRef(); return S_OK; }
        *pp = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&ref); }
    ULONG STDMETHODCALLTYPE Release() override { LONG r = InterlockedDecrement(&ref); if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* d, DWORD k, POINTL pt, DWORD* eff) override {
        if (edge >= 0) { if (!DockOutOn(edge) && edge < (int)gScreens.size()) Show(edge); *eff = DROPEFFECT_NONE; return S_OK; }
        gDragFiles = FilesFrom(d);
        gDragging = true;
        gHover = -2;
        return DragOver(k, pt, eff);
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* eff) override {
        if (edge >= 0) { *eff = DROPEFFECT_NONE; return S_OK; }
        int i = HitScreen(pt.x, pt.y);
        if (i != gHover) {
            gHover = i;
            KillTimer(gDock, T_DRAGACT);
            if (i >= 0 && gItems[i].kind == KApp && !gItems[i].wins.empty()) SetTimer(gDock, T_DRAGACT, 700, nullptr);
            Kick();
        }
        *eff = DropEffectFor(i);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (edge < 0) { gDragging = false; gHover = -1; KillTimer(gDock, T_DRAGACT); Kick(); }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* d, DWORD, POINTL pt, DWORD* eff) override {
        if (edge >= 0) { *eff = DROPEFFECT_NONE; return S_OK; }
        gDragging = false;
        KillTimer(gDock, T_DRAGACT);
        gDragFiles = FilesFrom(d);
        int i = HitScreen(pt.x, pt.y);
        *eff = DropEffectFor(i);
        if (*eff == DROPEFFECT_COPY) {
            wstring params;
            for (auto& f : gDragFiles) params += L"\"" + f + L"\" ";
            Launch(gItems[i], params);
        } else if (*eff == DROPEFFECT_LINK) PinFiles(gDragFiles);
        gDragFiles.clear();
        gHover = -1;
        Kick();
        return S_OK;
    }
};

// ------------------------------------------------------------------ reload
static void ReloadAll() {
    ClosePopup();
    LoadTheme();
    StyleGlass(gDockGlass);
    StyleGlass(gPopGlass);
    UpdateScreens();
    for (auto& kv : gIconCache) delete kv.second;
    gIconCache.clear();
    for (auto& kv : gWndIcons) delete kv.second;
    gWndIcons.clear();
    gMeta.clear();
    gPinCache.clear();
    ClearFonts();
    RefreshTrash();
    RebuildModel();
    RecomputeHover();
    if (gVisible) { PlaceDock(); Kick(); }
}

// ------------------------------------------------------------------ window procedures
static LRESULT CALLBACK GlassProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_DPICHANGED) return 0;   // moved to a screen with another scale: we already sized it for that one
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK EdgeProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: OnEdgeHover((int)GetWindowLongPtrW(h, GWLP_USERDATA)); return 0;
    case WM_DPICHANGED: return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK PopProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DPICHANGED) return 0;
    const bool panel = IsPanel();
    const float rim = (float)PopMargin();   // the window is larger than the panel, for its shadow
    float x = GET_X_LPARAM(l) - rim, y = GET_Y_LPARAM(l) - rim;
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        if (!gPopTracking) { TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); gPopTracking = true; }
        if (panel) {
            if (gSliderDrag) { SetVolumeFromX(x); return 0; }
            const Hot* ht = HotAt(x, y);
            int id = ht ? ht->id : 0, arg = ht ? ht->arg : 0;
            if (id != gHotId || arg != gHotArg) { gHotId = id; gHotArg = arg; RenderPopup(); }
            return 0;
        }
        int k = PopHit(x, y);
        bool c = k >= 0 && gPopKind == 1 && gPopRows[k].close.Contains(x, y);
        if (k != gPopHover || c != gPopHoverClose) { gPopHover = k; gPopHoverClose = c; RenderPopup(); }
        return 0;
    }
    case WM_MOUSELEAVE:
        gPopTracking = false;
        if (gPopKind && !gMenuOpen && !gSliderDrag) { gPopHover = -1; gPopHoverClose = false; gHotId = gHotArg = 0; RenderPopup(); }
        return 0;
    case WM_LBUTTONDOWN:
        if (panel) {
            const Hot* ht = HotAt(x, y);
            if (ht && ht->id == H_SLIDER) { gSliderDrag = true; SetCapture(h); SetVolumeFromX(x); }
        }
        return 0;
    case WM_LBUTTONUP: {
        if (panel) {
            if (gSliderDrag) { gSliderDrag = false; ReleaseCapture(); RenderPopup(); return 0; }
            if (const Hot* ht = HotAt(x, y)) { Hot copy = *ht; ClickHot(copy, false); }
            return 0;
        }
        int k = PopHit(x, y);
        if (k < 0) return 0;
        PopRow r = gPopRows[k];
        if (gPopKind == 1) {
            if (r.close.Contains(x, y)) PostMessageW(r.h, WM_CLOSE, 0, 0);
            else { Activate(r.h); ClosePopup(); }
        } else if (!r.path.empty()) {
            if (k == 0) Open(L"explorer.exe", (L"\"" + r.path + L"\"").c_str());
            else Open(r.path.c_str());
            ClosePopup();
        }
        return 0;
    }
    case WM_MBUTTONUP: {
        int k = PopHit(x, y);
        if (k >= 0 && gPopKind == 1) PostMessageW(gPopRows[k].h, WM_CLOSE, 0, 0);
        return 0;
    }
    case WM_RBUTTONUP: {
        if (panel) {
            if (const Hot* ht = HotAt(x, y)) if (ht->id == H_TRAY) { Hot copy = *ht; ClickHot(copy, true); }
            return 0;
        }
        int k = PopHit(x, y);
        if (k > 0 && gPopKind == 2 && !gPopRows[k].path.empty()) StackRowMenu(gPopRows[k]);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (gPopKind == 3) {
            POINT pt = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
            ScreenToClient(h, &pt);
            const Hot* ht = HotAt(pt.x - rim, pt.y - rim);
            if (ht && (ht->id == H_SLIDER || ht->id == H_MUTE)) {
                AudioSetVolume(gAud.volume + 0.02f * GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA);
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (gSliderDrag && (HWND)l != h) gSliderDrag = false;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static HWND gLastExplorerTray;

static LRESULT CALLBACK DockProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == gShellMsg && gShellMsg) {
        HWND win = (HWND)l;
        int code = (int)(w & 0x7FFF);
        if (w == HSHELL_FLASH) {
            if (gAttention.insert(win).second && !gVisible) { gNotchPending = true; UpdateNotch(); }
        } else if (code == HSHELL_WINDOWACTIVATED) {
            if (gAttention.erase(win) && !gVisible) UpdateNotch();
            for (const Screen& s : gScreens) SetWindowPos(s.edge, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        } else if (code == HSHELL_WINDOWDESTROYED) {
            gWinCache.erase(win);
            if (gAttention.erase(win) && !gVisible) UpdateNotch();
        }
        if (gVisible && (code == HSHELL_WINDOWCREATED || code == HSHELL_WINDOWDESTROYED || code == HSHELL_WINDOWACTIVATED || code == HSHELL_REDRAW || code == HSHELL_WINDOWREPLACED))
            SetTimer(h, T_REBUILD, 40, nullptr);   // coalesce bursts of shell events
        return 0;
    }
    if (m == gTaskbarCreated && gTaskbarCreated) {
        HWND ex = ExplorerTrayWindow();
        if (ex != gLastExplorerTray) { gLastExplorerTray = ex; TrayReclaim(); }   // Explorer restarted
        ApplyTaskbar();
        AddOwnTrayIcon();
        return 0;
    }
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MEASUREITEM:
        if (((MEASUREITEMSTRUCT*)l)->CtlType == ODT_MENU) { MeasureMenuRow((MEASUREITEMSTRUCT*)l); return TRUE; }
        break;
    case WM_DRAWITEM:
        if (((DRAWITEMSTRUCT*)l)->CtlType == ODT_MENU) { DrawMenuRow((DRAWITEMSTRUCT*)l); return TRUE; }
        break;
    case WM_TIMER:
        switch (w) {
        case T_SHOW: {
            KillTimer(h, T_SHOW);
            gShowPending = false;
            POINT pt; GetCursorPos(&pt);
            if (gShowScreen >= (int)gScreens.size()) break;   // that screen has just gone
            const Screen& s = gScreens[gShowScreen];
            RECT er; GetWindowRect(s.edge, &er);
            InflateRect(&er, 3, 3);
            if (PtInRect(&er, pt) && FullscreenLevel(s.mon) < 2) Show(gShowScreen);
            break;
        }
        case T_HIDECHECK: HideCheck(); break;
        case T_TICK: RefreshTrash(); Kick(); break;
        case T_HOVERPOP:
            KillTimer(h, T_HOVERPOP);
            if (gVisible && gHover >= 0 && gItems[gHover].kind == KApp && !gItems[gHover].wins.empty()) OpenPreview(gHover);
            break;
        case T_POPCHECK: {
            POINT pt; GetCursorPos(&pt);
            bool in = PtInRect(&gPopRect, pt) || gMenuOpen || gSliderDrag || (gHover >= 0 && gHover < (int)gItems.size() && gItems[gHover].key == gPopKey);
            if (in) gPopLastIn = Now();
            else if (Now() - gPopLastIn > (gPopKind == 1 ? 0.35 : 0.7)) ClosePopup();
            break;
        }
        case T_REBUILD:
            KillTimer(h, T_REBUILD);
            RebuildModel();
            RecomputeHover();
            RefreshPopup();
            if (gVisible) { PlaceDock(); Kick(); }
            break;
        case T_WORKAREA: KillTimer(h, T_WORKAREA); ApplyWorkArea(); break;
        case T_DRAGACT:
            KillTimer(h, T_DRAGACT);
            if (gDragging && gHover >= 0 && gHover < (int)gItems.size() && !gItems[gHover].wins.empty()) Activate(gItems[gHover].wins[0]);
            break;
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!gTracking) { TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); gTracking = true; }
        int i = HitMouse(h, l);
        if (i != gHover) {
            gHover = i;
            KillTimer(h, T_HOVERPOP);
            if (i >= 0 && gItems[i].kind == KApp && !gItems[i].wins.empty() && gCfg.previews) {
                if (gPopKind == 1) OpenPreview(i); else SetTimer(h, T_HOVERPOP, 420, nullptr);
            }
            Kick();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        gTracking = false;
        if (!gMenuOpen && !gDragging) { gHover = -1; KillTimer(h, T_HOVERPOP); Kick(); }
        return 0;
    case WM_LBUTTONDOWN:
        gPressed = HitMouse(h, l);
        SetCapture(h);
        Kick();
        return 0;
    case WM_LBUTTONUP: {
        ReleaseCapture();
        int i = HitMouse(h, l);
        int p = gPressed;
        gPressed = -1;
        if (i >= 0 && i == p) OnClick(i, (w & MK_SHIFT) != 0);
        Kick();
        return 0;
    }
    case WM_MBUTTONUP: {
        int i = HitMouse(h, l);
        if (i >= 0 && gItems[i].kind == KApp) Launch(gItems[i]);
        return 0;
    }
    case WM_RBUTTONUP: ContextMenu(HitMouse(h, l)); return 0;
    case WM_MOUSEWHEEL: {
        POINT pt = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        OnWheel(HitScreen(pt.x, pt.y), GET_WHEEL_DELTA_WPARAM(w));
        return 0;
    }
    case WM_HOTKEY:
        if (gVisible && gSlideTarget == 1) Hide(); else Show(CursorScreen(), true);
        return 0;
    case WM_APP_SHOW: Show(CursorScreen(), true); if (w) OpenLook(); return 0;
    case WM_APP_HIDETB: if (gCfg.hideTaskbar) { ShowTray(true); ApplyWorkArea(); } return 0;
    case WM_APP_SYS:
        switch (w) {
        case SYS_AUDIODEV:
            AudioRebind();
            if (gPopKind == 3) gDevs = AudioDevices();
            [[fallthrough]];
        case SYS_AUDIO:
            if (gVisible && !gSliderDrag) gAud = AudioGet(); else if (!gVisible) gAudStale = true;
            break;
        case SYS_NET: if (gVisible) gNet = NetGet(); else gNetStale = true; break;
        case SYS_WIFILIST: if (gPopKind == 3) gNets = WifiNetworks(); break;
        }
        if (gVisible) Kick();
        if (gPopKind == 3 && !gSliderDrag) RefreshPanel();
        return 0;
    case WM_APP_TRAY:
        ClearTrayBmps();
        if (gVisible) Kick();
        if (gPopKind == 4) RefreshPanel();
        return 0;
    case WM_APP_TRAYICON:
        if (LOWORD(l) == WM_CONTEXTMENU || LOWORD(l) == NIN_SELECT) PostMessageW(h, WM_APP_TRAYICON, 0, MAKELPARAM(WM_USER + 77, 0));
        else if (LOWORD(l) == WM_USER + 77) GlideMenu();   // posted: don't nest a menu inside the click
        return 0;
    case WM_SETTINGCHANGE:
        if (w == SPI_SETWORKAREA) { ApplyWorkArea(); return 0; }
        if (l && !wcscmp((const wchar_t*)l, L"ImmersiveColorSet")) ReloadAll();
        return 0;
    case WM_DPICHANGED:
        if (!ScreensChanged()) return 0;   // only the dock moving between screens with different scales
        [[fallthrough]];
    case WM_DISPLAYCHANGE: ReloadAll(); gWorkOrig.clear(); ApplyWorkArea(); return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION: if (w) { ShowTray(false); RestoreWorkArea(); } return 0;
    case WM_DESTROY: RevokeDragDrop(gDock); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

// ------------------------------------------------------------------ main
static HWND MakeWnd(const wchar_t* cls, DWORD ex) {
    return CreateWindowExW(ex | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, cls, kApp, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, gInst, nullptr);
}
static HWND MakeEdge(int screen) {
    HWND h = MakeWnd(L"GlideEdge", WS_EX_LAYERED);
    SetWindowLongPtrW(h, GWLP_USERDATA, screen);
    SetLayeredWindowAttributes(h, 0, 1, LWA_ALPHA);   // alpha 1: invisible but still receives the mouse
    auto* drop = new DropTarget(screen);
    RegisterDragDrop(h, drop);   // takes its own reference
    drop->Release();
    return h;
}
static void DestroyEdge(HWND h) { RevokeDragDrop(h); DestroyWindow(h); }
static void Register(const wchar_t* name, WNDPROC proc, HBRUSH bg = nullptr) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc; wc.hInstance = gInst; wc.lpszClassName = name;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = bg;
    wc.hIcon = LoadIconW(gInst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR cmd, int) {
    gInst = hi;
    gSelfPid = GetCurrentProcessId();
    bool quit = cmd && wcsstr(cmd, L"--quit"), look = cmd && wcsstr(cmd, L"--appearance");
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\Glide.Dock.Singleton");
    if (GetLastError() == ERROR_ALREADY_EXISTS || quit) {
        // second launch: show the running dock, open its appearance panel with --appearance, or close it cleanly with --quit
        if (HWND o = FindWindowW(L"GlideDock", nullptr)) PostMessageW(o, quit ? WM_CLOSE : WM_APP_SHOW, look, 0);
        return 0;
    }
    OleInitialize(nullptr);
    GdiplusStartupInput gsi;
    ULONG_PTR gtok;
    GdiplusStartup(&gtok, &gsi, nullptr);
    SetUnhandledExceptionFilter(CrashFilter);

    LoadConfig();
    LoadTheme();
    gSmallIcon = (HICON)LoadImageW(gInst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

    Register(L"GlideGlass", GlassProc, (HBRUSH)GetStockObject(BLACK_BRUSH));
    Register(L"GlideDock", DockProc);
    Register(L"GlidePop", PopProc);
    Register(L"GlideEdge", EdgeProc);
    Register(L"GlideNotch", NotchProc);
    gDockGlass = MakeWnd(L"GlideGlass", 0);
    gDock = MakeWnd(L"GlideDock", WS_EX_LAYERED);
    gPopGlass = MakeWnd(L"GlideGlass", 0);
    gPop = MakeWnd(L"GlidePop", WS_EX_LAYERED);
    gNotch = MakeWnd(L"GlideNotch", WS_EX_LAYERED | WS_EX_TRANSPARENT);
    StyleGlass(gDockGlass);
    StyleGlass(gPopGlass);
    UpdateScreens();

    RefreshTrash();
    RebuildModel();

    gShellMsg = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(gDock);
    gTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(gDock, gTaskbarCreated, MSGFLT_ALLOW, nullptr);
    RegisterHotKey(gDock, 1, MOD_WIN | MOD_NOREPEAT, VK_OEM_3);   // Win+` toggles the dock
    RegisterDragDrop(gDock, new DropTarget(-1));

    SysInit(gDock, WM_APP_SYS);
    gLastExplorerTray = ExplorerTrayWindow();
    TrayStart(gDock, WM_APP_TRAY);
    AddOwnTrayIcon();
    ApplyTaskbar();
    EnsureStartMenuEntry();
    FlyoutHook(true);

    gPeekUntil = Now() + 1.2;   // brief peek on start so you can see it's running
    Show(0);

    MSG msg;
    for (;;) {
        if (gFrameOn) {
            bool quitting = false;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { quitting = true; break; }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (quitting) break;
            if (gFrameOn) {
                double t0 = Now();
                Frame();
                if (gFrameOn) { DwmFlush(); if (Now() - t0 < 0.002) Sleep(1); }   // one frame per refresh
            }
        } else {
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    RemoveOwnTrayIcon();
    TrayStop();
    SysShutdown();
    for (const Screen& s : gScreens) DestroyEdge(s.edge);
    DeregisterShellHookWindow(gDock);
    if (gTbHook) UnhookWinEvent(gTbHook);
    FlyoutHook(false);
    ShowTray(false);
    RestoreWorkArea();
    ClearPopRows();
    ClearTrayBmps();
    for (auto& kv : gIconCache) delete kv.second;
    for (auto& kv : gWndIcons) delete kv.second;
    gIconCache.clear();
    gWndIcons.clear();
    for (auto& p : gIcoPaths) delete p;
    TextShutdown();
    GdiplusShutdown(gtok);
    OleUninitialize();
    ReleaseMutex(mtx);
    return 0;
}
