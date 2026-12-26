#include "toast.h"
#include "resource.h"
#include <objidl.h>
#include <algorithm>

// gdiplus.h expects min/max, which NOMINMAX removes
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "gdi32.lib")

using namespace Gdiplus;

namespace {

constexpr int      kHeight    = 108;   // fixed by the card layout
constexpr UINT_PTR kTimerId   = 1;
const wchar_t*     kClassName = L"SoundSwitchToast";

HWND      g_toast   = nullptr;
ULONG_PTR g_gdiplus = 0;

LRESULT CALLBACK ToastProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TIMER) {
        KillTimer(hwnd, kTimerId);
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void RoundedRect(GraphicsPath& p, const RectF& r, REAL radius) {
    const REAL d = radius * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}

// Speaker (or microphone) icon, drawn on a 24x24 grid
void DrawDeviceIcon(Graphics& g, bool mic, REAL x, REAL y, REAL size, const Color& color) {
    const GraphicsState state = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(size / 24, size / 24);
    Pen pen(color, 1.9f);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    if (mic) {
        GraphicsPath capsule;
        RoundedRect(capsule, RectF(9, 2, 6, 12), 3);
        g.DrawPath(&pen, &capsule);
        g.DrawArc(&pen, 5.0f, 4.0f, 14.0f, 14.0f, 0.0f, 180.0f);
        g.DrawLine(&pen, 12.0f, 18.0f, 12.0f, 22.0f);
    } else {
        const PointF body[] = { {11, 5}, {6, 9}, {2, 9}, {2, 15}, {6, 15}, {11, 19} };
        g.DrawPolygon(&pen, body, 6);
        g.DrawArc(&pen, 7.0f, 7.0f, 10.0f, 10.0f, -45.0f, 90.0f);
        g.DrawArc(&pen, 2.5f, 2.5f, 19.0f, 19.0f, -45.0f, 90.0f);
    }
    g.Restore(state);
}

void DrawLabel(Graphics& g, const std::wstring& text, REAL size, int style,
               const Color& color, const RectF& box) {
    FontFamily segoe(L"Segoe UI");
    const FontFamily* family = segoe.IsAvailable() ? &segoe : FontFamily::GenericSansSerif();
    Font font(family, size, style, UnitPixel);
    SolidBrush brush(color);
    StringFormat format(StringFormatFlagsNoWrap);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    g.DrawString(text.c_str(), -1, &font, box, &format, &brush);
}

// All coordinates are logical pixels; the caller has set the DPI scale
void DrawCard(Graphics& g, const ToastSettings& settings, int width,
              ToastKind kind, const std::wstring& text) {
    const bool error = kind == ToastKind::Error;
    const bool mic   = kind == ToastKind::Capture;
    const Color white(255, 240, 240, 240), grey(255, 190, 190, 190);
    const Color accent(255, GetRValue(settings.accent), GetGValue(settings.accent),
                       GetBValue(settings.accent));
    const Color green(255, 0, 190, 80), red(255, 240, 80, 80);

    GraphicsPath card;
    RoundedRect(card, RectF(0.5f, 0.5f, width - 1.0f, kHeight - 1.0f), 14);
    SolidBrush background(Color(245, 0, 0, 0));
    Pen border(Color(255, 45, 45, 45), 1);
    g.FillPath(&background, &card);
    g.DrawPath(&border, &card);

    // Header (the app icon is drawn by DrawAppIcon)
    DrawLabel(g, error ? L"Audio switch failed" : L"Audio device switched",
              15.5f, FontStyleBold, white, RectF(41, 11, width - 55.0f, 23));

    // Icon tile
    GraphicsPath tile;
    RoundedRect(tile, RectF(14, 46, 48, 48), 14);
    SolidBrush tileFill(Color(255, 33, 37, 41));
    Pen tileEdge(Color(255, 45, 49, 53), 1);
    g.FillPath(&tileFill, &tile);
    g.DrawPath(&tileEdge, &tile);
    DrawDeviceIcon(g, mic, 23, 55, 30, accent);

    // Device name and role
    const REAL textWidth = width - 74 - 52.0f;
    DrawLabel(g, text, 15.5f, FontStyleBold, white, RectF(72, 49, textWidth, 24));
    DrawLabel(g, error ? L"The default device was not fully changed"
                       : mic ? L"Default input device" : L"Default output device",
              12.0f, FontStyleRegular, grey, RectF(72, 72, textWidth, 19));

    // Status mark: green check or red cross
    Pen mark(error ? red : green, 2);
    mark.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    mark.SetLineJoin(LineJoinRound);
    const REAL cx = width - 27.0f, cy = 70;
    g.DrawEllipse(&mark, cx - 8.5f, cy - 8.5f, 17.0f, 17.0f);
    if (error) {
        g.DrawLine(&mark, cx - 3, cy - 3, cx + 3, cy + 3);
        g.DrawLine(&mark, cx + 3, cy - 3, cx - 3, cy + 3);
    } else {
        const PointF check[] = { {cx - 3.8f, cy + 0.2f}, {cx - 1.2f, cy + 2.8f}, {cx + 4, cy - 2.6f} };
        g.DrawLines(&mark, check, 3);
    }
}

// Draws the app icon into the header, in physical pixels. Loading it at the
// final size lets Windows pick the best image in the .ico file.
void DrawAppIcon(HDC dc, HINSTANCE instance, REAL scale) {
    const int size = static_cast<int>(19 * scale + 0.5f);
    HICON icon = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APPICON), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
    const bool owned = icon != nullptr;
    if (!icon) icon = LoadIconW(nullptr, IDI_APPLICATION);
    DrawIconEx(dc, static_cast<int>(15 * scale + 0.5f), static_cast<int>(13 * scale + 0.5f),
               icon, size, size, 0, nullptr, DI_NORMAL);
    if (owned) DestroyIcon(icon);
}

// Renders into a 32-bit bitmap so the rounded corners are smooth
bool Render(HWND hwnd, HINSTANCE instance, const ToastSettings& settings, int width, ToastKind kind,
            const std::wstring& text, POINT pos, SIZE size, REAL scale) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth       = size.cx;
    bi.bmiHeader.biHeight      = -size.cy;  // top-down
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (dc && bitmap) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        {
            Bitmap surface(size.cx, size.cy, size.cx * 4, PixelFormat32bppPARGB,
                           static_cast<BYTE*>(bits));
            Graphics g(&surface);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.ScaleTransform(scale, scale);
            DrawCard(g, settings, width, kind, text);
            g.Flush(FlushIntentionSync);
        }
        DrawAppIcon(dc, instance, scale);
        POINT source{ 0, 0 };
        const BYTE alpha = static_cast<BYTE>(std::clamp(settings.opacity, 20, 100) * 255 / 100);
        BLENDFUNCTION blend{ AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };
        ok = UpdateLayeredWindow(hwnd, screen, &pos, &size, dc, &source, 0, &blend, ULW_ALPHA) != 0;
        SelectObject(dc, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

}  // namespace

void ShowToast(HINSTANCE instance, const ToastSettings& settings,
               ToastKind kind, const std::wstring& text) {
    if (!g_gdiplus) {
        GdiplusStartupInput input;
        if (GdiplusStartup(&g_gdiplus, &input, nullptr) != Ok) {
            g_gdiplus = 0;
            return;
        }
    }

    // DPI-aware for the toast only, so the settings window is unaffected
    const auto oldContext =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY), &mi);

    if (!g_toast) {
        WNDCLASSW wc{};
        wc.lpfnWndProc   = ToastProc;
        wc.hInstance     = instance;
        wc.lpszClassName = kClassName;
        RegisterClassW(&wc);
        g_toast = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED |
            WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW,
            kClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    }

    if (g_toast) {
        // Move to the target monitor first so the DPI is correct
        SetWindowPos(g_toast, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                     0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        const int dpi = static_cast<int>(GetDpiForWindow(g_toast));
        // The work area keeps the card clear of the taskbar
        const RECT& area = mi.rcWork;
        const int width = std::clamp(settings.width, 280, 900);
        const SIZE size{ MulDiv(width, dpi, 96), MulDiv(kHeight, dpi, 96) };
        const int margin = MulDiv(std::clamp(settings.margin, 0, 500), dpi, 96);

        POINT pos{ (area.left + area.right - size.cx) / 2, area.top + margin };
        switch (settings.position) {
        case ToastPosition::TopLeft:
        case ToastPosition::BottomLeft:
            pos.x = area.left + margin;
            break;
        case ToastPosition::TopRight:
        case ToastPosition::BottomRight:
            pos.x = area.right - size.cx - margin;
            break;
        default:
            break;
        }
        if (settings.position == ToastPosition::BottomLeft ||
            settings.position == ToastPosition::BottomCenter ||
            settings.position == ToastPosition::BottomRight)
            pos.y = area.bottom - size.cy - margin;

        if (Render(g_toast, instance, settings, width, kind, text, pos, size, dpi / 96.0f)) {
            SetWindowPos(g_toast, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetTimer(g_toast, kTimerId,
                     static_cast<UINT>(std::clamp(settings.durationMs, 500, 10000)), nullptr);
        }
    }

    SetThreadDpiAwarenessContext(oldContext);
}

void ShutdownToast() {
    if (g_toast) DestroyWindow(g_toast);
    g_toast = nullptr;
    if (g_gdiplus) GdiplusShutdown(g_gdiplus);
    g_gdiplus = 0;
}
