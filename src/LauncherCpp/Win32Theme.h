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
        COLORREF accentSoft = RGB(235, 243, 255);
        COLORREF accentPressed = RGB(214, 231, 255);
        COLORREF textPrimary = RGB(26, 32, 44);
        COLORREF textSecondary = RGB(90, 101, 119);
        COLORREF textMuted = RGB(132, 144, 163);
        COLORREF warningBg = RGB(255, 247, 230);
        COLORREF warningBorder = RGB(243, 209, 138);
        COLORREF warningText = RGB(138, 90, 0);
        COLORREF dangerText = RGB(196, 56, 56);
        COLORREF successText = RGB(22, 130, 68);

        HBRUSH hBrSurface = nullptr;
        HBRUSH hBrSurfaceAlt = nullptr;
        HBRUSH hBrSidebar = nullptr;
        HBRUSH hBrAccentSoft = nullptr;
        HBRUSH hBrWarningBg = nullptr;
    };

    ThemePalette& GetTheme();
    void InitTheme(const std::wstring& mode);
    void ShutdownTheme();

    float GetDpiScaleForWindow(HWND hwnd);
    int ScalePx(int px96, float dpi);
    HFONT CreateUiFont(int pt10, float dpi, bool bold = false, const wchar_t* family = L"Microsoft JhengHei UI");

    void ApplyModernTitleBar(HWND hwnd);
    void ApplyControlTheme(HWND hwnd);
    void CenterWindowOnMonitor(HWND hwnd, HWND owner);
    void RegisterWindowClassOnce(const wchar_t* className, WNDPROC wndProc, HBRUSH bgBrush);

    // Subclasses an owner-drawn button to track hover enter/leave for smooth Fluent hover states
    void SubclassHoverButton(HWND hBtn);
    bool IsButtonHovered(HWND hBtn);

    void DrawFlatBorderFrame(HDC hdc, const RECT& rc, COLORREF fill, COLORREF border);
    void DrawFlatButton(const DRAWITEMSTRUCT* dis, bool isPrimary);

    void DrawFluentButton(
        const DRAWITEMSTRUCT* dis,
        const wchar_t* iconKey,
        bool isPrimary,
        bool iconOnly,
        bool hasChevron,
        float dpi,
        COLORREF customTextColor = CLR_INVALID);

    void DrawFluentCheckbox(const DRAWITEMSTRUCT* dis, bool checked, float dpi);
    void DrawVectorIcon(HDC hdc, const wchar_t* iconKey, int x, int y, int size, COLORREF color);
    HWND CreateTooltipForControl(HWND parent, HWND target, const wchar_t* text);
}
