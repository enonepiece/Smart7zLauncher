#pragma once

#include "../CoreCpp/CoreTypes.h"

namespace smart7z::ui
{
    struct ThemePalette
    {
        bool isDark = false;
        COLORREF surface = RGB(255, 255, 255);
        COLORREF surfaceAlt = RGB(246, 248, 251);
        COLORREF sidebarBg = RGB(250, 251, 253);
        COLORREF border = RGB(227, 232, 240);
        COLORREF accent = RGB(30, 111, 217);
        COLORREF accentHover = RGB(24, 96, 192);
        COLORREF textPrimary = RGB(26, 32, 44);
        COLORREF textSecondary = RGB(90, 101, 119);
        COLORREF textMuted = RGB(132, 144, 163);
        HBRUSH hBrSurface = nullptr;
        HBRUSH hBrSurfaceAlt = nullptr;
    };

    ThemePalette& GetTheme();
    void InitTheme(const std::wstring& mode);
    void ShutdownTheme();

    float GetDpiScaleForWindow(HWND hwnd);
    int ScalePx(int px96, float dpi);
    HFONT CreateUiFont(int pt10, float dpi, bool bold = false, const wchar_t* family = L"Microsoft JhengHei UI");

    void ApplyModernTitleBar(HWND hwnd);
    void CenterWindowOnMonitor(HWND hwnd, HWND owner);
    void RegisterWindowClassOnce(const wchar_t* className, WNDPROC wndProc, HBRUSH bgBrush);
    void DrawFlatButton(const DRAWITEMSTRUCT* dis, bool isPrimary);
}
