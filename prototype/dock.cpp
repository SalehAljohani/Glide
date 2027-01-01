// Prototype of Glide's dock panel on the Windows visual layer (Windows.UI.Composition) and Direct2D. It answers one
// question: what do real glass, any corner radius and motion run by Windows cost in CPU and memory? Not part of
// Glide: it only shows the pins and opens nothing, and it changes no settings. It uses Glide's window class and
// mutex on purpose, so tools\perf-check.ps1 can run it unchanged and it never runs beside the real dock.
//   Glide.exe [--edge right|left|top|bottom] [--light|--dark] [--radius N] [--warp] | --quit
// Sizes and colours are the approved design's, at 100%. The running dots are samples, not real state.
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellscalingapi.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <DispatcherQueue.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <windows.ui.composition.interop.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include "../src/edge.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "coremessaging.lib")
#pragma comment(lib, "windowsapp.lib")

using winrt::com_ptr;
using winrt::check_hresult;
using winrt::Windows::Foundation::TimeSpan;
using winrt::Windows::Foundation::Numerics::float2;
using winrt::Windows::Foundation::Numerics::float3;
namespace wuc = winrt::Windows::UI::Composition;
namespace abi = ABI::Windows::UI::Composition;

enum { T_HIDDEN = 1, T_CHECK };

static HWND gDock, gEdge;
static RECT gMon;
static Edge gSide = Edge::Right;
static float gScale = 1, gRadius = 16;
static bool gWarp, gDark = true, gShown, gTracking;
static double gLeftAt;
static int gHover = -1;
static float gTile, gIcon, gPad, gGap, gRoom, gInset;   // gRoom: space around the panel for the shadow
static float gW, gH, gX, gY;                            // the panel's size, and its place in the window
static SIZE gWin;
static std::vector<float> gTiles;                       // where each tile starts along the dock

static wuc::Compositor gComp{ nullptr };
static wuc::Desktop::DesktopWindowTarget gTarget{ nullptr };
static wuc::ContainerVisual gPanel{ nullptr };
static wuc::SpriteVisual gPlate{ nullptr };
static wuc::CompositionGraphicsDevice gGfx{ nullptr };
static com_ptr<ID2D1Factory1> gD2D;
static com_ptr<ID3D11Device> gD3D;
static com_ptr<IDWriteFactory> gDW;

static float S(float v) { return v * gScale; }
static double Now() { return GetTickCount64() / 1000.0; }
static TimeSpan Ms(int ms) { return std::chrono::milliseconds(ms); }

static std::vector<std::wstring> Pins() {
    std::vector<std::wstring> v;
    PWSTR p = nullptr;
    std::wstring ini;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) ini = std::wstring(p) + L"\\Glide\\glide.ini";
    CoTaskMemFree(p);
    int n = (int)GetPrivateProfileIntW(L"Pins", L"Count", 0, ini.c_str());
    for (int i = 1; i <= n && v.size() < 12; i++) {
        wchar_t b[2048];
        GetPrivateProfileStringW(L"Pins", (L"Pin" + std::to_wstring(i)).c_str(), L"", b, 2048, ini.c_str());
        if (*b) v.push_back(b);
    }
    if (v.size() < 2) v = { L"C:\\Windows\\explorer.exe", L"C:\\Windows\\System32\\notepad.exe", L"C:\\Windows\\System32\\charmap.exe", L"C:\\Windows\\System32\\cmd.exe" };
    return v;
}

static void CreateDevices() {
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3 };
    // single-threaded and without the driver's own worker threads: the dock draws rarely and little
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_SINGLETHREADED | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
    HRESULT hr = E_FAIL;
    if (!gWarp) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3, D3D11_SDK_VERSION, gD3D.put(), nullptr, nullptr);
    if (FAILED(hr)) check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags & ~D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                                                    levels, 3, D3D11_SDK_VERSION, gD3D.put(), nullptr, nullptr));
    check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, gD2D.put_void()));
    com_ptr<ID2D1Device> dev;
    check_hresult(gD2D->CreateDevice(gD3D.as<IDXGIDevice>().get(), dev.put()));
    check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(gDW.put_void())));
    com_ptr<abi::ICompositionGraphicsDevice> g;
    check_hresult(gComp.as<abi::ICompositorInterop>()->CreateGraphicsDevice(dev.get(), g.put()));
    gGfx = g.as<wuc::CompositionGraphicsDevice>();
}

// A visual of w x h pixels, painted once with Direct2D. Windows keeps and composes it from then on.
static wuc::SpriteVisual Painted(float w, float h, std::function<void(ID2D1DeviceContext*)> paint) {
    auto surf = gGfx.CreateDrawingSurface({ w, h }, winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
                                          winrt::Windows::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
    auto in = surf.as<abi::ICompositionDrawingSurfaceInterop>();
    com_ptr<ID2D1DeviceContext> dc;
    POINT off = {};
    check_hresult(in->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext), dc.put_void(), &off));
    dc->SetDpi(96, 96);
    dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    paint(dc.get());
    dc = nullptr;
    check_hresult(in->EndDraw());
    auto v = gComp.CreateSpriteVisual();
    v.Size({ w, h });
    v.Brush(gComp.CreateSurfaceBrush(surf));
    return v;
}

static void DrawIcon(ID2D1DeviceContext* dc, const std::wstring& path, float x, float y) {
    int px = (int)gIcon;
    HBITMAP hb = nullptr;
    com_ptr<IShellItemImageFactory> f;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, __uuidof(IShellItemImageFactory), f.put_void()))) f->GetImage({ px, px }, SIIGBF_ICONONLY, &hb);
    if (!hb) return;
    std::vector<BYTE> bits((size_t)px * px * 4);
    BITMAPINFO bi = {};
    bi.bmiHeader = { sizeof bi.bmiHeader, px, -px, 1, 32, BI_RGB };
    HDC screen = GetDC(nullptr);
    GetDIBits(screen, hb, 0, px, bits.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, screen);
    DeleteObject(hb);
    com_ptr<ID2D1Bitmap> b;
    auto p = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(px, px), bits.data(), px * 4, p, b.put()))) dc->DrawBitmap(b.get(), D2D1::RectF(x, y, x + px, y + px));
}

static void DrawLine(ID2D1DeviceContext* dc, const wchar_t* t, float size, DWRITE_FONT_WEIGHT weight, D2D1_RECT_F box, ID2D1Brush* b) {
    com_ptr<IDWriteTextFormat> f;
    check_hresult(gDW->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, S(size), L"", f.put()));
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    dc->DrawText(t, (UINT32)wcslen(t), f.get(), box, b);
}

static wuc::CompositionClip RoundClip(float w, float h, float r) {
    auto g = gComp.CreateRoundedRectangleGeometry();
    g.Size({ w, h });
    g.CornerRadius({ r, r });
    return gComp.CreateGeometricClip(g);
}

// A box in the window from a place along the dock and a distance from the panel's outer side, whichever edge it is on
static D2D1_RECT_F Box(float along, float depth, float length, float thick) {
    bool col = IsColumn(gSide);
    float across = OutSign(gSide) > 0 ? (col ? gW : gH) - depth - thick : depth;
    return col ? D2D1::RectF(gX + across, gY + along, gX + across + thick, gY + along + length)
               : D2D1::RectF(gX + along, gY + across, gX + along + length, gY + across + thick);
}

static void Build() {
    auto pins = Pins();
    bool col = IsColumn(gSide);
    gTile = roundf(S(40)); gIcon = roundf(S(32)); gPad = roundf(S(6)); gGap = roundf(S(4)); gInset = roundf(S(8)); gRoom = roundf(S(28));
    float line = std::max(1.f, roundf(S(1))), clock = roundf(S(col ? 40 : 60)), deep = gTile + 2 * gPad;

    // along the dock: Start, a line, the pins, a line, the clock
    float at = gPad, sep1, sep2, clockAt;
    gTiles = { at };
    at += gTile + 2 * gGap; sep1 = at; at += line + 2 * gGap;
    for (size_t i = 0; i < pins.size(); i++) { gTiles.push_back(at); at += gTile + gGap; }
    at += gGap; sep2 = at; at += line + 2 * gGap;
    clockAt = at; at += clock + gPad;
    gW = col ? deep : at;
    gH = col ? at : deep;

    // the window ends at the screen's edge, so nothing spills onto a monitor beside it
    gX = gSide == Edge::Left ? gInset : gRoom;
    gY = gSide == Edge::Top ? gInset : gRoom;
    gWin = { (LONG)(gW + (col ? gInset + gRoom : 2 * gRoom)), (LONG)(gH + (col ? 2 * gRoom : gInset + gRoom)) };
    float2 win{ (float)gWin.cx, (float)gWin.cy };

    gPanel = gComp.CreateContainerVisual();
    gPanel.Size(win);
    auto root = gComp.CreateContainerVisual();
    root.Children().InsertAtTop(gPanel);
    gTarget.Root(root);
    float r = std::min(S(gRadius), deep / 2), inner = std::max(0.f, r - gPad);

    // glass: Windows blurs what is behind the window; a tint on top; both cut to any corner radius we like
    auto glass = gComp.CreateContainerVisual();
    glass.Size({ gW, gH });
    glass.Offset({ gX, gY, 0 });
    glass.Clip(RoundClip(gW, gH, r));
    auto blur = gComp.CreateSpriteVisual();
    blur.Size({ gW, gH });
    blur.Brush(gComp.CreateHostBackdropBrush());
    auto tint = gComp.CreateSpriteVisual();
    tint.Size({ gW, gH });
    tint.Brush(gComp.CreateColorBrush(gDark ? winrt::Windows::UI::Color{ 153, 20, 20, 34 } : winrt::Windows::UI::Color{ 158, 250, 248, 252 }));
    glass.Children().InsertAtTop(blur);
    glass.Children().InsertAtTop(tint);

    gPlate = gComp.CreateSpriteVisual();   // behind the icon under the mouse
    gPlate.Size({ gTile, gTile });
    gPlate.Clip(RoundClip(gTile, gTile, inner));
    gPlate.Brush(gComp.CreateColorBrush(gDark ? winrt::Windows::UI::Color{ 36, 255, 255, 255 } : winrt::Windows::UI::Color{ 23, 0, 0, 0 }));
    gPlate.Opacity(0);

    // everything that stands still is one picture, painted once
    auto picture = Painted(win.x, win.y, [&](ID2D1DeviceContext* dc) {
        com_ptr<ID2D1SolidColorBrush> b;
        check_hresult(dc->CreateSolidColorBrush(D2D1::ColorF(0, 0), b.put()));
        auto panel = [&](float out, float down) {
            return D2D1::RoundedRect(D2D1::RectF(gX - out, gY - out + down, gX + gW + out, gY + gH + out + down), r + out, r + out);
        };
        int n = (int)S(22);
        b->SetColor(D2D1::ColorF(0, 0, 0, 0.27f));   // it sits lower than the panel, so its middle shows below it
        dc->FillRoundedRectangle(panel(0, S(4)), b.get());
        for (int k = 1; k <= n; k++) {
            float t = 1 - (float)k / (n + 1);
            b->SetColor(D2D1::ColorF(0, 0, 0, 0.3f * t * t));
            dc->DrawRoundedRectangle(panel(k - 0.5f, S(4)), b.get(), 1.f);
        }
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);   // no shadow under the glass
        b->SetColor(D2D1::ColorF(0, 0, 0, 0));
        dc->FillRoundedRectangle(panel(0, 0), b.get());
        dc->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        b->SetColor(D2D1::ColorF(1, 1, 1, gDark ? 0.3f : 0.85f));
        dc->DrawRoundedRectangle(panel(-0.5f, 0), b.get(), 1.f);

        b->SetColor(gDark ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.12f));
        for (float s : { sep1, sep2 }) dc->FillRectangle(Box(s, (deep - S(24)) / 2, line, S(24)), b.get());

        // Start
        D2D1_RECT_F t0 = Box(gTiles[0], gPad, gTile, gTile);
        float lx = roundf((t0.left + t0.right) / 2 - S(13)), ly = roundf((t0.top + t0.bottom) / 2 - S(13)), q = roundf(S(12)), step = roundf(S(14));
        D2D1_GRADIENT_STOP stops[] = { { 0, D2D1::ColorF(0x50cdff) }, { 1, D2D1::ColorF(0x0067d6) } };
        com_ptr<ID2D1GradientStopCollection> sc;
        com_ptr<ID2D1LinearGradientBrush> lg;
        check_hresult(dc->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, sc.put()));
        check_hresult(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ lx, ly }, { lx + step + q, ly + step + q }), sc.get(), lg.put()));
        for (int i = 0; i < 4; i++) {
            float x = lx + (i & 1) * step, y = ly + (i >> 1) * step;
            dc->FillRectangle(D2D1::RectF(x, y, x + q, y + q), lg.get());
        }

        auto text = gDark ? D2D1::ColorF(1, 1, 1) : D2D1::ColorF(0x16161a);
        for (size_t i = 0; i < pins.size(); i++) {
            D2D1_RECT_F t = Box(gTiles[i + 1], gPad, gTile, gTile);
            float m = roundf((gTile - gIcon) / 2);
            DrawIcon(dc, pins[i], t.left + m, t.top + m);
            if (i != 1 && i != 2) continue;
            bool active = i == 2;   // sample marks: one app open, one in use
            float len = S(active ? 16.f : 4.f), thick = S(active ? 3.f : 4.f);
            b->SetColor(active ? D2D1::ColorF(gDark ? 0x7cc5df : 0x1b6c89) : text);
            dc->FillRoundedRectangle(D2D1::RoundedRect(Box(gTiles[i + 1] + (gTile - len) / 2, S(2), len, thick), S(1.5f), S(1.5f)), b.get());
        }

        SYSTEMTIME st; GetLocalTime(&st);
        wchar_t hm[32] = {}, day[32] = {};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS | TIME_NOTIMEMARKER, &st, nullptr, hm, 32);
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd d", day, 32, nullptr);
        D2D1_RECT_F c = Box(clockAt, gPad, clock, gTile);
        float mid = (c.top + c.bottom) / 2 + S(2);
        dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        b->SetColor(text);
        DrawLine(dc, hm, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, D2D1::RectF(c.left, mid - S(18), c.right, mid), b.get());
        text.a = gDark ? 0.8f : 0.78f;
        b->SetColor(text);
        DrawLine(dc, day, 12, DWRITE_FONT_WEIGHT_NORMAL, D2D1::RectF(c.left, mid, c.right, mid + S(14)), b.get());
    });

    gPanel.Children().InsertAtTop(glass);
    gPanel.Children().InsertAtTop(gPlate);
    gPanel.Children().InsertAtTop(picture);
    float away = OutSign(gSide) * (deep + gInset + gRoom);   // starts outside its window
    gPanel.Offset(col ? float3{ away, 0, 0 } : float3{ 0, away, 0 });
    if (auto dx = gD3D.try_as<IDXGIDevice3>()) dx->Trim();   // give back what was only needed to draw
}

// Windows runs the slide itself: this thread sets it up once and sleeps.
static void Slide(bool in) {
    auto a = gComp.CreateScalarKeyFrameAnimation();
    float away = OutSign(gSide) * (gTile + 2 * gPad + gInset + gRoom);
    a.InsertKeyFrame(1, in ? 0.f : away, gComp.CreateCubicBezierEasingFunction(in ? float2{ 0.1f, 0.9f } : float2{ 0.7f, 0 }, in ? float2{ 0.2f, 1 } : float2{ 1, 0.5f }));
    a.Duration(Ms(in ? 260 : 180));
    gPanel.StartAnimation(IsColumn(gSide) ? L"Offset.X" : L"Offset.Y", a);
}
static void Hover(int i) {
    if (i == gHover) return;
    if (i >= 0) {
        D2D1_RECT_F t = Box(gTiles[i], gPad, gTile, gTile);
        gPlate.Offset({ t.left, t.top, 0 });
    }
    auto a = gComp.CreateScalarKeyFrameAnimation();
    a.InsertKeyFrame(1, i >= 0 ? 1.f : 0.f);
    a.Duration(Ms(120));
    gPlate.StartAnimation(L"Opacity", a);
    gHover = i;
}
static int TileAt(float x, float y) {
    for (size_t i = 0; i < gTiles.size(); i++) {
        D2D1_RECT_F t = Box(gTiles[i], gPad, gTile, gTile);
        if (x >= t.left && x < t.right && y >= t.top && y < t.bottom) return (int)i;
    }
    return -1;
}
static void Show() {
    KillTimer(gDock, T_HIDDEN);
    gShown = true;
    gLeftAt = Now() + 1.2;
    ShowWindow(gDock, SW_SHOWNOACTIVATE);
    Slide(true);
    SetTimer(gDock, T_CHECK, 100, nullptr);
}
static void Hide() {
    gShown = false;
    Hover(-1);
    KillTimer(gDock, T_CHECK);
    Slide(false);
    SetTimer(gDock, T_HIDDEN, 200, nullptr);
}

static LRESULT CALLBACK DockProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static bool sticky;
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_HOTKEY: if (gShown) Hide(); else { Show(); sticky = true; } return 0;
    case WM_MOUSEMOVE: {
        if (!gTracking) { TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); gTracking = true; }
        Hover(TileAt((float)GET_X_LPARAM(l), (float)GET_Y_LPARAM(l)));
        return 0;
    }
    case WM_MOUSELEAVE: gTracking = false; Hover(-1); return 0;
    case WM_TIMER:
        if (w == T_HIDDEN) { KillTimer(h, T_HIDDEN); if (!gShown) ShowWindow(h, SW_HIDE); }
        else if (w == T_CHECK) {
            POINT p; GetCursorPos(&p);
            RECT r; GetWindowRect(h, &r);
            if (PtInRect(&r, p)) { gLeftAt = std::max(gLeftAt, Now()); sticky = false; }
            else if (!sticky && Now() - gLeftAt > 0.35) Hide();
        }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static LRESULT CALLBACK EdgeProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_MOUSEMOVE && !gShown) { Show(); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR line, int) {
    wchar_t env[256] = {};   // perf-check.ps1 starts us without arguments, so they can also come from here
    GetEnvironmentVariableW(L"GLIDE_PROTOTYPE", env, 256);
    std::wstring args = std::wstring(line) + L" " + env;
    const wchar_t* cmd = args.c_str();
    bool quit = wcsstr(cmd, L"--quit") != nullptr;
    gWarp = wcsstr(cmd, L"--warp") != nullptr;
    if (auto e = wcsstr(cmd, L"--edge ")) for (Edge k : { Edge::Right, Edge::Left, Edge::Top, Edge::Bottom })
        if (!_wcsnicmp(e + 7, kEdgeNames[(int)k], wcslen(kEdgeNames[(int)k]))) gSide = k;
    if (auto r = wcsstr(cmd, L"--radius ")) gRadius = (float)std::clamp(_wtoi(r + 9), 0, 60);
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\Glide.Dock.Singleton");
    if (quit || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (quit) if (HWND o = FindWindowW(L"GlideDock", nullptr)) PostMessageW(o, WM_CLOSE, 0, 0);
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        HMONITOR mon = MonitorFromPoint({ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = { sizeof mi };
        GetMonitorInfoW(mon, &mi);
        gMon = mi.rcMonitor;
        UINT dx = 96, dy = 96;
        GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
        gScale = dx / 96.f;
        DWORD light = 0, sz = sizeof light;
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &sz);
        gDark = wcsstr(cmd, L"--dark") || (!light && !wcsstr(cmd, L"--light"));

        WNDCLASSW wc = {};
        wc.hInstance = inst; wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpfnWndProc = DockProc; wc.lpszClassName = L"GlideDock"; RegisterClassW(&wc);
        wc.lpfnWndProc = EdgeProc; wc.lpszClassName = L"GlideEdge"; RegisterClassW(&wc);
        const DWORD ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE;
        gDock = CreateWindowExW(ex | WS_EX_NOREDIRECTIONBITMAP, L"GlideDock", L"Glide prototype", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
        winrt::check_bool(gDock != nullptr);
        BOOL yes = TRUE;
        check_hresult(DwmSetWindowAttribute(gDock, DWMWA_USE_HOSTBACKDROPBRUSH, &yes, sizeof yes));

        DispatcherQueueOptions o = { sizeof o, DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE };
        winrt::Windows::System::DispatcherQueueController q{ nullptr };
        check_hresult(CreateDispatcherQueueController(o, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(q))));
        gComp = wuc::Compositor();
        check_hresult(gComp.as<abi::Desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(
            gDock, TRUE, reinterpret_cast<abi::Desktop::IDesktopWindowTarget**>(winrt::put_abi(gTarget))));
        CreateDevices();
        Build();
        RECT at = BoxAtEdge(gMon, gSide, 0, IsColumn(gSide) ? gWin.cx : gWin.cy, IsColumn(gSide) ? gWin.cy : gWin.cx);
        SetWindowPos(gDock, HWND_TOPMOST, at.left, at.top, gWin.cx, gWin.cy, SWP_NOACTIVATE);
        RECT strip = at;
        Side(strip, Opposite(gSide)) = Side(strip, gSide) - OutSign(gSide);
        gEdge = CreateWindowExW(ex | WS_EX_LAYERED, L"GlideEdge", L"", WS_POPUP, strip.left, strip.top, Width(strip), Height(strip), nullptr, nullptr, inst, nullptr);
        SetLayeredWindowAttributes(gEdge, 0, 1, LWA_ALPHA);
        ShowWindow(gEdge, SW_SHOWNOACTIVATE);
        Show();
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        gPlate = nullptr; gPanel = nullptr; gTarget = nullptr; gGfx = nullptr; gComp = nullptr;
    } catch (winrt::hresult_error const& e) {
        wchar_t b[64]; swprintf_s(b, L"Glide prototype failed: 0x%08X\n", (unsigned)e.code());
        OutputDebugStringW(b);
        return (int)e.code();
    }
    ReleaseMutex(mtx);
    return 0;
}
