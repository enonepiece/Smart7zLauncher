#include "Win32Theme.h"

#include <algorithm>
#include <cstring>
#include <commctrl.h>
#include <dwmapi.h>
#include <objidl.h>
namespace Gdiplus { using std::min; using std::max; }
#pragma warning(push)
#pragma warning(disable: 4458)
#include <gdiplus.h>
#pragma warning(pop)
#include <shellscalingapi.h>
#include <uxtheme.h>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "uxtheme.lib")

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif

namespace smart7z::ui
{
    namespace
    {
        ThemePalette g_theme{};
        ULONG_PTR g_gdiplusToken = 0;

        void EnsureGdiplus()
        {
            if (!g_gdiplusToken)
            {
                Gdiplus::GdiplusStartupInput input;
                Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr);
            }
        }
        constexpr const wchar_t* kHoverProp = L"S7Z_HOVER";
        constexpr UINT_PTR kHoverSubclassId = 7001;

        enum PreferredAppMode
        {
            Default = 0,
            AllowDark = 1,
            ForceDark = 2,
            ForceLight = 3
        };

        using PFN_SetPreferredAppMode = PreferredAppMode(WINAPI*)(PreferredAppMode);
        using PFN_FlushMenuThemes = void(WINAPI*)();

        void ApplyProcessDarkMenuTheme(bool isDark)
        {
            HMODULE hUx = LoadLibraryW(L"uxtheme.dll");
            if (!hUx) return;
            auto setMode = reinterpret_cast<PFN_SetPreferredAppMode>(GetProcAddress(hUx, MAKEINTRESOURCEA(135)));
            auto flushMenus = reinterpret_cast<PFN_FlushMenuThemes>(GetProcAddress(hUx, MAKEINTRESOURCEA(136)));
            if (setMode) setMode(isDark ? ForceDark : ForceLight);
            if (flushMenus) flushMenus();
        }

        bool DetectSystemDarkMode()
        {
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(
                    HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                    0, KEY_READ, &hKey) != ERROR_SUCCESS)
            {
                return false;
            }
            DWORD val = 1, size = sizeof(val), type = 0;
            bool dark = false;
            if (RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, &type, reinterpret_cast<LPBYTE>(&val), &size) == ERROR_SUCCESS &&
                type == REG_DWORD)
            {
                dark = (val == 0);
            }
            RegCloseKey(hKey);
            return dark;
        }

        Gdiplus::Color ToGpColor(COLORREF c, BYTE alpha = 255)
        {
            return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
        }

        void AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r)
        {
            float d = r * 2.0f;
            if (d > w) d = w;
            if (d > h) d = h;
            if (d <= 0.5f)
            {
                path.AddRectangle(Gdiplus::RectF(x, y, w, h));
                return;
            }
            path.AddArc(x, y, d, d, 180.0f, 90.0f);
            path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
            path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
            path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
            path.CloseFigure();
        }

        void PaintVectorIconGp(Gdiplus::Graphics& g, const wchar_t* key, float x, float y, float s, COLORREF color)
        {
            if (!key || !*key || s <= 1.0f) return;

            const float strokeW = std::max(1.35f, s * 0.095f);
            Gdiplus::Pen pen(ToGpColor(color), strokeW);
            pen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
            pen.SetLineJoin(Gdiplus::LineJoinRound);

            auto P = [x, y, s](float u, float v) {
                return Gdiplus::PointF(x + u * s, y + v * s);
            };

            if (std::wcscmp(key, L"open") == 0)
            {
                // Clean folder outline
                Gdiplus::PointF pts[] = {
                    P(0.10f, 0.25f), P(0.38f, 0.25f), P(0.48f, 0.36f),
                    P(0.90f, 0.36f), P(0.90f, 0.80f), P(0.10f, 0.80f)
                };
                g.DrawPolygon(&pen, pts, 6);
            }
            else if (std::wcscmp(key, L"compress") == 0)
            {
                // Box with zipper dots + plus hint
                Gdiplus::GraphicsPath box;
                AddRoundedRectPath(box, x + 0.14f * s, y + 0.16f * s, 0.72f * s, 0.68f * s, 0.12f * s);
                g.DrawPath(&pen, &box);
                g.DrawLine(&pen, P(0.14f, 0.38f), P(0.86f, 0.38f));
                g.DrawLine(&pen, P(0.50f, 0.50f), P(0.50f, 0.72f));
                g.DrawLine(&pen, P(0.39f, 0.61f), P(0.61f, 0.61f));
            }
            else if (std::wcscmp(key, L"smart") == 0)
            {
                // Downward extract arrow into tray
                g.DrawLine(&pen, P(0.50f, 0.14f), P(0.50f, 0.62f));
                g.DrawLine(&pen, P(0.32f, 0.46f), P(0.50f, 0.64f));
                g.DrawLine(&pen, P(0.68f, 0.46f), P(0.50f, 0.64f));
                g.DrawLine(&pen, P(0.16f, 0.66f), P(0.16f, 0.84f));
                g.DrawLine(&pen, P(0.16f, 0.84f), P(0.84f, 0.84f));
                g.DrawLine(&pen, P(0.84f, 0.84f), P(0.84f, 0.66f));
            }
            else if (std::wcscmp(key, L"extract") == 0)
            {
                // Open box with downward arrow
                Gdiplus::PointF tray[] = {
                    P(0.16f, 0.34f), P(0.16f, 0.78f), P(0.84f, 0.78f), P(0.84f, 0.34f)
                };
                g.DrawLines(&pen, tray, 4);
                g.DrawLine(&pen, P(0.16f, 0.34f), P(0.34f, 0.34f));
                g.DrawLine(&pen, P(0.66f, 0.34f), P(0.84f, 0.34f));
                g.DrawLine(&pen, P(0.50f, 0.14f), P(0.50f, 0.58f));
                g.DrawLine(&pen, P(0.35f, 0.45f), P(0.50f, 0.60f));
                g.DrawLine(&pen, P(0.65f, 0.45f), P(0.50f, 0.60f));
            }
            else if (std::wcscmp(key, L"encoding") == 0)
            {
                // Globe outline
                g.DrawEllipse(&pen, x + 0.12f * s, y + 0.12f * s, 0.76f * s, 0.76f * s);
                g.DrawEllipse(&pen, x + 0.32f * s, y + 0.12f * s, 0.36f * s, 0.76f * s);
                g.DrawLine(&pen, P(0.13f, 0.50f), P(0.87f, 0.50f));
            }
            else if (std::wcscmp(key, L"options") == 0)
            {
                // Horizontal sliders icon
                g.DrawLine(&pen, P(0.12f, 0.28f), P(0.88f, 0.28f));
                g.DrawLine(&pen, P(0.12f, 0.52f), P(0.88f, 0.52f));
                g.DrawLine(&pen, P(0.12f, 0.76f), P(0.88f, 0.76f));
                Gdiplus::SolidBrush fill(ToGpColor(g_theme.surface));
                g.FillEllipse(&fill, x + 0.24f * s, y + 0.19f * s, 0.18f * s, 0.18f * s);
                g.DrawEllipse(&pen, x + 0.24f * s, y + 0.19f * s, 0.18f * s, 0.18f * s);
                g.FillEllipse(&fill, x + 0.58f * s, y + 0.43f * s, 0.18f * s, 0.18f * s);
                g.DrawEllipse(&pen, x + 0.58f * s, y + 0.43f * s, 0.18f * s, 0.18f * s);
                g.FillEllipse(&fill, x + 0.32f * s, y + 0.67f * s, 0.18f * s, 0.18f * s);
                g.DrawEllipse(&pen, x + 0.32f * s, y + 0.67f * s, 0.18f * s, 0.18f * s);
            }
            else if (std::wcscmp(key, L"up") == 0)
            {
                g.DrawLine(&pen, P(0.50f, 0.80f), P(0.50f, 0.20f));
                g.DrawLine(&pen, P(0.24f, 0.46f), P(0.50f, 0.20f));
                g.DrawLine(&pen, P(0.76f, 0.46f), P(0.50f, 0.20f));
            }
            else if (std::wcscmp(key, L"copy") == 0)
            {
                g.DrawRectangle(&pen, x + 0.30f * s, y + 0.14f * s, 0.52f * s, 0.58f * s);
                g.DrawLine(&pen, P(0.18f, 0.32f), P(0.18f, 0.84f));
                g.DrawLine(&pen, P(0.18f, 0.84f), P(0.68f, 0.84f));
            }
            else if (std::wcscmp(key, L"external") == 0)
            {
                g.DrawLine(&pen, P(0.56f, 0.16f), P(0.84f, 0.16f));
                g.DrawLine(&pen, P(0.84f, 0.16f), P(0.84f, 0.44f));
                g.DrawLine(&pen, P(0.42f, 0.58f), P(0.84f, 0.16f));
                Gdiplus::PointF box[] = {
                    P(0.46f, 0.26f), P(0.16f, 0.26f), P(0.16f, 0.84f), P(0.74f, 0.84f), P(0.74f, 0.54f)
                };
                g.DrawLines(&pen, box, 5);
            }
            else if (std::wcscmp(key, L"preview") == 0)
            {
                Gdiplus::GraphicsPath doc;
                AddRoundedRectPath(doc, x + 0.18f * s, y + 0.12f * s, 0.64f * s, 0.76f * s, 0.10f * s);
                g.DrawPath(&pen, &doc);
                g.DrawLine(&pen, P(0.32f, 0.36f), P(0.68f, 0.36f));
                g.DrawLine(&pen, P(0.32f, 0.54f), P(0.68f, 0.54f));
                g.DrawLine(&pen, P(0.32f, 0.72f), P(0.54f, 0.72f));
            }
        }

        LRESULT CALLBACK HoverBtnSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
        {
            UNREFERENCED_PARAMETER(dwRefData);
            if (msg == WM_ERASEBKGND)
                return 1;
            if (msg == WM_MOUSEMOVE)
            {
                if (!GetPropW(hwnd, kHoverProp))
                {
                    SetPropW(hwnd, kHoverProp, reinterpret_cast<HANDLE>(1));
                    TRACKMOUSEEVENT tme{};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd;
                    TrackMouseEvent(&tme);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            else if (msg == WM_MOUSELEAVE)
            {
                RemovePropW(hwnd, kHoverProp);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            else if (msg == WM_NCDESTROY)
            {
                RemovePropW(hwnd, kHoverProp);
                RemoveWindowSubclass(hwnd, HoverBtnSubclassProc, uIdSubclass);
            }
            return DefSubclassProc(hwnd, msg, wParam, lParam);
        }
    }

    ThemePalette& GetTheme()
    {
        return g_theme;
    }

    void ShutdownTheme()
    {
        if (g_theme.hBrSurface) { DeleteObject(g_theme.hBrSurface); g_theme.hBrSurface = nullptr; }
        if (g_theme.hBrSurfaceAlt) { DeleteObject(g_theme.hBrSurfaceAlt); g_theme.hBrSurfaceAlt = nullptr; }
        if (g_theme.hBrSidebar) { DeleteObject(g_theme.hBrSidebar); g_theme.hBrSidebar = nullptr; }
        if (g_theme.hBrAccentSoft) { DeleteObject(g_theme.hBrAccentSoft); g_theme.hBrAccentSoft = nullptr; }
        if (g_theme.hBrWarningBg) { DeleteObject(g_theme.hBrWarningBg); g_theme.hBrWarningBg = nullptr; }
        if (g_gdiplusToken)
        {
            Gdiplus::GdiplusShutdown(g_gdiplusToken);
            g_gdiplusToken = 0;
        }
    }

    void InitTheme(const std::wstring& mode)
    {
        ShutdownTheme();

        bool dark = false;
        if (EqualsIgnoreCase(mode, L"Dark"))
            dark = true;
        else if (EqualsIgnoreCase(mode, L"Light"))
            dark = false;
        else
            dark = DetectSystemDarkMode();

        g_theme.isDark = dark;
        if (dark)
        {
            g_theme.surface = RGB(32, 32, 32);
            g_theme.surfaceAlt = RGB(43, 43, 43);
            g_theme.sidebarBg = RGB(28, 28, 28);
            g_theme.border = RGB(58, 58, 58);
            g_theme.accent = RGB(59, 147, 255);
            g_theme.accentHover = RGB(84, 163, 255);
            g_theme.accentSoft = RGB(44, 62, 84);
            g_theme.accentPressed = RGB(52, 76, 106);
            g_theme.textPrimary = RGB(243, 244, 246);
            g_theme.textSecondary = RGB(184, 192, 204);
            g_theme.textMuted = RGB(136, 144, 158);
            g_theme.warningBg = RGB(62, 48, 20);
            g_theme.warningBorder = RGB(128, 92, 26);
            g_theme.warningText = RGB(255, 214, 130);
            g_theme.dangerText = RGB(255, 118, 118);
            g_theme.successText = RGB(74, 222, 128);
        }
        else
        {
            g_theme.surface = RGB(255, 255, 255);
            g_theme.surfaceAlt = RGB(246, 248, 251);
            g_theme.sidebarBg = RGB(250, 251, 253);
            g_theme.border = RGB(224, 230, 238);
            g_theme.accent = RGB(30, 111, 217);
            g_theme.accentHover = RGB(24, 96, 192);
            g_theme.accentSoft = RGB(235, 243, 255);
            g_theme.accentPressed = RGB(214, 231, 255);
            g_theme.textPrimary = RGB(26, 32, 44);
            g_theme.textSecondary = RGB(90, 101, 119);
            g_theme.textMuted = RGB(132, 144, 163);
            g_theme.warningBg = RGB(255, 247, 230);
            g_theme.warningBorder = RGB(243, 209, 138);
            g_theme.warningText = RGB(138, 90, 0);
            g_theme.dangerText = RGB(190, 50, 50);
            g_theme.successText = RGB(22, 130, 68);
        }

        g_theme.hBrSurface = CreateSolidBrush(g_theme.surface);
        g_theme.hBrSurfaceAlt = CreateSolidBrush(g_theme.surfaceAlt);
        g_theme.hBrSidebar = CreateSolidBrush(g_theme.sidebarBg);
        g_theme.hBrAccentSoft = CreateSolidBrush(g_theme.accentSoft);
        g_theme.hBrWarningBg = CreateSolidBrush(g_theme.warningBg);

        ApplyProcessDarkMenuTheme(dark);
    }

    float GetDpiScaleForWindow(HWND hwnd)
    {
        if (hwnd)
        {
            const UINT dpi = GetDpiForWindow(hwnd);
            if (dpi >= 72 && dpi <= 480)
                return std::clamp(dpi / 96.0f, 1.0f, 3.0f);
        }
        POINT pt{};
        GetCursorPos(&pt);
        HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        if (hMon)
        {
            UINT dx = 96, dy = 96;
            if (SUCCEEDED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx >= 72 && dx <= 480)
                return std::clamp(dx / 96.0f, 1.0f, 3.0f);
        }
        return 1.0f;
    }

    int ScalePx(int px96, float dpi)
    {
        if (px96 == 0) return 0;
        const int scaled = static_cast<int>(px96 * dpi + (px96 > 0 ? 0.5f : -0.5f));
        return px96 > 0 ? std::max(1, scaled) : std::min(-1, scaled);
    }

    HFONT CreateUiFont(int pt10, float dpi, bool bold, const wchar_t* family)
    {
        const int dpiInt = static_cast<int>(dpi * 96.0f + 0.5f);
        const int height = -MulDiv(pt10, dpiInt, 720);
        return CreateFontW(
            height, 0, 0, 0,
            bold ? FW_BOLD : FW_NORMAL,
            FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
            family);
    }

    void ApplyModernTitleBar(HWND hwnd)
    {
        if (!hwnd) return;
        const BOOL dark = g_theme.isDark ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        const COLORREF caption = g_theme.surface;
        const COLORREF text = g_theme.textPrimary;
        const COLORREF border = g_theme.border;
        DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
        DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &text, sizeof(text));
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    }

    void ApplyControlTheme(HWND hwnd)
    {
        if (!hwnd) return;
        SetWindowTheme(hwnd, g_theme.isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    }

    void CenterWindowOnMonitor(HWND hwnd, HWND owner)
    {
        RECT wr{};
        GetWindowRect(hwnd, &wr);
        const int w = wr.right - wr.left;
        const int h = wr.bottom - wr.top;
        HMONITOR hMon = nullptr;
        RECT anchor{};
        if (owner && IsWindow(owner))
        {
            GetWindowRect(owner, &anchor);
            hMon = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
        }
        else
        {
            POINT pt{};
            GetCursorPos(&pt);
            hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        }
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(hMon, &mi))
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);

        int x = (owner && IsWindow(owner))
            ? (anchor.left + (anchor.right - anchor.left - w) / 2)
            : (mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2);
        int y = (owner && IsWindow(owner))
            ? (anchor.top + (anchor.bottom - anchor.top - h) / 2)
            : (mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2);

        if (x + w > mi.rcWork.right) x = mi.rcWork.right - w;
        if (y + h > mi.rcWork.bottom) y = mi.rcWork.bottom - h;
        if (x < mi.rcWork.left) x = mi.rcWork.left;
        if (y < mi.rcWork.top) y = mi.rcWork.top;
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void RegisterWindowClassOnce(const wchar_t* className, WNDPROC wndProc, HBRUSH bgBrush)
    {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        if (GetClassInfoExW(GetModuleHandleW(nullptr), className, &wc))
            return;
        wc.lpfnWndProc = wndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = bgBrush;
        wc.lpszClassName = className;
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(101));
        RegisterClassExW(&wc);
    }

    void SubclassHoverButton(HWND hBtn)
    {
        if (hBtn)
            SetWindowSubclass(hBtn, HoverBtnSubclassProc, kHoverSubclassId, 0);
    }

    bool IsButtonHovered(HWND hBtn)
    {
        return hBtn && GetPropW(hBtn, kHoverProp) != nullptr;
    }

    void DrawFlatBorderFrame(HDC hdc, const RECT& rc, COLORREF fill, COLORREF border)
    {
        HBRUSH hBr = CreateSolidBrush(fill);
        FillRect(hdc, &rc, hBr);
        DeleteObject(hBr);
        HPEN pen = CreatePen(PS_SOLID, 1, border);
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
        SelectObject(hdc, oldBr);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);
    }

    void DrawVectorIcon(HDC hdc, const wchar_t* iconKey, int x, int y, int size, COLORREF color)
    {
        if (!iconKey || !*iconKey) return;
        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        PaintVectorIconGp(g, iconKey, static_cast<float>(x), static_cast<float>(y), static_cast<float>(size), color);
    }

    void DrawFluentButton(
        const DRAWITEMSTRUCT* dis,
        const wchar_t* iconKey,
        bool isPrimary,
        bool iconOnly,
        bool hasChevron,
        float dpi,
        COLORREF customTextColor)
    {
        if (!dis) return;
        EnsureGdiplus();
        const auto& t = GetTheme();
        const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
        const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
        const bool hovered = IsButtonHovered(dis->hwndItem) && !disabled;

        // Determine parent background so rounded corners blend cleanly
        COLORREF parentBg = t.surface;
        HWND hParent = GetParent(dis->hwndItem);
        if (hParent)
        {
            HBRUSH pbr = reinterpret_cast<HBRUSH>(GetClassLongPtrW(hParent, GCLP_HBRBACKGROUND));
            if (pbr == t.hBrSurfaceAlt) parentBg = t.surfaceAlt;
            else if (pbr == t.hBrSidebar) parentBg = t.sidebarBg;
        }

        const RECT& rc = dis->rcItem;
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;

        DoubleBufferDC db(dis->hDC, rc);
        HDC hdc = db.Get();

        // Clear outer corner background
        HBRUSH hOuter = CreateSolidBrush(isPrimary || hovered || pressed || !iconOnly ? parentBg : t.surface);
        FillRect(hdc, &rc, hOuter);
        DeleteObject(hOuter);

        COLORREF bg = t.surfaceAlt;
        COLORREF border = t.border;
        COLORREF fg = customTextColor != CLR_INVALID ? customTextColor : t.textPrimary;

        if (isPrimary)
        {
            bg = disabled ? t.border : (pressed ? t.accentHover : (hovered ? t.accentHover : t.accent));
            border = bg;
            fg = RGB(255, 255, 255);
        }
        else if (iconOnly)
        {
            bg = pressed ? t.accentPressed : (hovered ? t.accentSoft : parentBg);
            border = (hovered || pressed) ? t.border : parentBg;
            fg = disabled ? t.textMuted : (customTextColor != CLR_INVALID ? customTextColor : t.textPrimary);
        }
        else
        {
            bg = pressed ? t.accentPressed : (hovered ? t.accentSoft : t.surfaceAlt);
            border = (hovered || pressed) ? t.accent : t.border;
            if (disabled) fg = t.textMuted;
        }

        {
            Gdiplus::Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            const float radius = static_cast<float>(ScalePx(6, dpi));
            Gdiplus::GraphicsPath path;
            AddRoundedRectPath(path, rc.left + 0.5f, rc.top + 0.5f, w - 1.0f, h - 1.0f, radius);
            Gdiplus::SolidBrush fillBr(ToGpColor(bg));
            g.FillPath(&fillBr, &path);
            if (border != bg)
            {
                Gdiplus::Pen bPen(ToGpColor(border), 1.0f);
                g.DrawPath(&bPen, &path);
            }

            const float iconSz = static_cast<float>(ScalePx(iconOnly ? 18 : 16, dpi));
            const float chevronW = hasChevron ? static_cast<float>(ScalePx(11, dpi)) : 0.0f;

            if (iconOnly)
            {
                const float contentW = iconSz + (hasChevron ? chevronW + ScalePx(2, dpi) : 0.0f);
                const float ix = rc.left + (w - contentW) / 2.0f;
                const float iy = rc.top + (h - iconSz) / 2.0f;
                if (iconKey && *iconKey)
                    PaintVectorIconGp(g, iconKey, ix, iy, iconSz, fg);
                if (hasChevron)
                {
                    const float cx = ix + iconSz + ScalePx(4, dpi);
                    const float cy = rc.top + h / 2.0f - ScalePx(1, dpi);
                    Gdiplus::Pen cp(ToGpColor(fg), 1.35f);
                    cp.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
                    g.DrawLine(&cp, cx, cy, cx + ScalePx(3, dpi), cy + ScalePx(3, dpi));
                    g.DrawLine(&cp, cx + ScalePx(3, dpi), cy + ScalePx(3, dpi), cx + ScalePx(6, dpi), cy);
                }
                return;
            }

            if (iconKey && *iconKey)
            {
                const float ix = rc.left + static_cast<float>(ScalePx(10, dpi));
                const float iy = rc.top + (h - iconSz) / 2.0f;
                PaintVectorIconGp(g, iconKey, ix, iy, iconSz, fg);
            }

            if (hasChevron)
            {
                const float cx = rc.right - static_cast<float>(ScalePx(15, dpi));
                const float cy = rc.top + h / 2.0f - ScalePx(1, dpi);
                Gdiplus::Pen cp(ToGpColor(fg), 1.35f);
                cp.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
                g.DrawLine(&cp, cx, cy, cx + ScalePx(3, dpi), cy + ScalePx(3, dpi));
                g.DrawLine(&cp, cx + ScalePx(3, dpi), cy + ScalePx(3, dpi), cx + ScalePx(6, dpi), cy);
            }
        }

        wchar_t text[128]{};
        GetWindowTextW(dis->hwndItem, text, 128);
        if (text[0] != L'\0')
        {
            HGDIOBJ curFont = GetCurrentObject(dis->hDC, OBJ_FONT);
            HGDIOBJ oldFont = curFont ? SelectObject(hdc, curFont) : nullptr;
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, fg);
            RECT tr = rc;
            if (iconKey && *iconKey)
                tr.left += ScalePx(28, dpi);
            if (hasChevron)
                tr.right -= ScalePx(16, dpi);
            DrawTextW(hdc, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (oldFont) SelectObject(hdc, oldFont);
        }
    }

    void DrawFlatButton(const DRAWITEMSTRUCT* dis, bool isPrimary)
    {
        DrawFluentButton(dis, nullptr, isPrimary, false, false, GetDpiScaleForWindow(dis ? dis->hwndItem : nullptr));
    }

    void DrawFluentCheckbox(const DRAWITEMSTRUCT* dis, bool checked, float dpi)
    {
        if (!dis) return;
        EnsureGdiplus();
        const auto& t = GetTheme();
        const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
        const RECT& rc = dis->rcItem;

        DoubleBufferDC db(dis->hDC, rc);
        HDC hdc = db.Get();

        // Fill background matching parent surface
        HBRUSH bgBr = t.hBrSurface;
        HWND hParent = GetParent(dis->hwndItem);
        if (hParent)
        {
            HBRUSH pbr = reinterpret_cast<HBRUSH>(GetClassLongPtrW(hParent, GCLP_HBRBACKGROUND));
            if (pbr == t.hBrSidebar) bgBr = t.hBrSidebar;
            else if (pbr == t.hBrSurfaceAlt) bgBr = t.hBrSurfaceAlt;
        }
        FillRect(hdc, &rc, bgBr);

        const float boxSz = static_cast<float>(ScalePx(16, dpi));
        const float bx = static_cast<float>(rc.left + 1);
        const float by = rc.top + ((rc.bottom - rc.top) - boxSz) / 2.0f;

        {
            Gdiplus::Graphics g(hdc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::GraphicsPath path;
            AddRoundedRectPath(path, bx, by, boxSz, boxSz, static_cast<float>(ScalePx(3, dpi)));

            if (checked)
            {
                Gdiplus::SolidBrush fill(ToGpColor(disabled ? t.border : t.accent));
                g.FillPath(&fill, &path);
                Gdiplus::Pen checkPen(Gdiplus::Color(255, 255, 255, 255), std::max(1.5f, boxSz * 0.14f));
                checkPen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
                checkPen.SetLineJoin(Gdiplus::LineJoinRound);
                g.DrawLine(&checkPen, bx + boxSz * 0.22f, by + boxSz * 0.52f, bx + boxSz * 0.42f, by + boxSz * 0.72f);
                g.DrawLine(&checkPen, bx + boxSz * 0.42f, by + boxSz * 0.72f, bx + boxSz * 0.78f, by + boxSz * 0.30f);
            }
            else
            {
                Gdiplus::SolidBrush fill(ToGpColor(t.surfaceAlt));
                g.FillPath(&fill, &path);
                Gdiplus::Pen bPen(ToGpColor(disabled ? t.border : t.textMuted), 1.2f);
                g.DrawPath(&bPen, &path);
            }
        }

        wchar_t text[160]{};
        GetWindowTextW(dis->hwndItem, text, 160);
        HGDIOBJ curFont = GetCurrentObject(dis->hDC, OBJ_FONT);
        HGDIOBJ oldFont = curFont ? SelectObject(hdc, curFont) : nullptr;
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, disabled ? t.textMuted : t.textPrimary);
        RECT tr = rc;
        tr.left += ScalePx(24, dpi);
        DrawTextW(hdc, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (oldFont) SelectObject(hdc, oldFont);
    }

    HWND CreateTooltipForControl(HWND parent, HWND target, const wchar_t* text)
    {
        HWND hTip = CreateWindowExW(
            WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            parent, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hTip) return nullptr;

        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
        ti.hwnd = parent;
        ti.uId = reinterpret_cast<UINT_PTR>(target);
        ti.lpszText = const_cast<LPWSTR>(text);
        SendMessageW(hTip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        return hTip;
    }
}
