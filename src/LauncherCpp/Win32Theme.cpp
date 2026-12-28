#include "Win32Theme.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <algorithm>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "gdi32.lib")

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
            DWORD val = 1;
            DWORD size = sizeof(val);
            DWORD type = 0;
            bool dark = false;
            if (RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, &type, reinterpret_cast<LPBYTE>(&val), &size) == ERROR_SUCCESS &&
                type == REG_DWORD)
            {
                dark = (val == 0);
            }
            RegCloseKey(hKey);
            return dark;
        }
    }

    ThemePalette& GetTheme()
    {
        return g_theme;
    }

    void ShutdownTheme()
    {
        if (g_theme.hBrSurface)
        {
            DeleteObject(g_theme.hBrSurface);
            g_theme.hBrSurface = nullptr;
        }
        if (g_theme.hBrSurfaceAlt)
        {
            DeleteObject(g_theme.hBrSurfaceAlt);
            g_theme.hBrSurfaceAlt = nullptr;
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
            g_theme.border = RGB(62, 62, 62);
            g_theme.accent = RGB(59, 147, 255);
            g_theme.accentHover = RGB(84, 163, 255);
            g_theme.textPrimary = RGB(243, 244, 246);
            g_theme.textSecondary = RGB(184, 192, 204);
            g_theme.textMuted = RGB(136, 144, 158);
        }
        else
        {
            g_theme.surface = RGB(255, 255, 255);
            g_theme.surfaceAlt = RGB(246, 248, 251);
            g_theme.sidebarBg = RGB(250, 251, 253);
            g_theme.border = RGB(220, 226, 235);
            g_theme.accent = RGB(30, 111, 217);
            g_theme.accentHover = RGB(24, 96, 192);
            g_theme.textPrimary = RGB(26, 32, 44);
            g_theme.textSecondary = RGB(90, 101, 119);
            g_theme.textMuted = RGB(132, 144, 163);
        }

        g_theme.hBrSurface = CreateSolidBrush(g_theme.surface);
        g_theme.hBrSurfaceAlt = CreateSolidBrush(g_theme.surfaceAlt);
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
        if (px96 == 0)
            return 0;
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
        if (!hwnd)
            return;

        const BOOL dark = g_theme.isDark ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));

        const COLORREF caption = g_theme.surface;
        const COLORREF text = g_theme.textPrimary;
        const COLORREF border = g_theme.border;
        DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
        DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &text, sizeof(text));
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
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
        {
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);
        }

        int x = 0, y = 0;
        if (owner && IsWindow(owner))
        {
            x = anchor.left + (anchor.right - anchor.left - w) / 2;
            y = anchor.top + (anchor.bottom - anchor.top - h) / 2;
        }
        else
        {
            x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
            y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - h) / 2;
        }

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

    void DrawFlatButton(const DRAWITEMSTRUCT* dis, bool isPrimary)
    {
        if (!dis)
            return;

        const auto& t = GetTheme();
        const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
        const bool pressed = (dis->itemState & ODS_SELECTED) != 0;

        COLORREF bg = isPrimary
            ? (pressed ? t.accentHover : t.accent)
            : (pressed ? t.border : t.surfaceAlt);
        COLORREF fg = isPrimary ? RGB(255, 255, 255) : (disabled ? t.textMuted : t.textPrimary);

        HBRUSH hBr = CreateSolidBrush(bg);
        FillRect(dis->hDC, &dis->rcItem, hBr);
        DeleteObject(hBr);

        if (!isPrimary)
        {
            HPEN hPen = CreatePen(PS_SOLID, 1, t.border);
            HGDIOBJ oldPen = SelectObject(dis->hDC, hPen);
            HGDIOBJ oldBr = SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
            Rectangle(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom);
            SelectObject(dis->hDC, oldBr);
            SelectObject(dis->hDC, oldPen);
            DeleteObject(hPen);
        }

        wchar_t text[128]{};
        GetWindowTextW(dis->hwndItem, text, 128);
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, fg);
        RECT rc = dis->rcItem;
        DrawTextW(dis->hDC, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}
