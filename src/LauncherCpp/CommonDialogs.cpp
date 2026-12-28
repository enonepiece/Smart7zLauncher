#include "CommonDialogs.h"

#include "../CoreCpp/UiSettings.h"
#include "../CoreCpp/UpdateChecker.h"
#include "Win32Theme.h"

#include <shellapi.h>
#include <vector>

namespace smart7z::ui
{
    namespace
    {
        struct SimpleDialogState
        {
            int chosenId = 0;
            bool closed = false;
            std::wstring textResult;
            std::wstring ignoredVersion;
            HWND hEdit = nullptr;
            HFONT hFontTitle = nullptr;
            HFONT hFontBody = nullptr;
            HFONT hFontBold = nullptr;
            std::vector<int> primaryIds;
        };

        bool IsPrimaryId(const SimpleDialogState* st, int id)
        {
            if (!st) return false;
            for (int p : st->primaryIds)
            {
                if (p == id) return true;
            }
            return false;
        }

        LRESULT CALLBACK SimpleDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            auto* st = reinterpret_cast<SimpleDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            const auto& theme = GetTheme();

            switch (msg)
            {
            case WM_CREATE:
            {
                auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
                st = reinterpret_cast<SimpleDialogState*>(cs->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
                ApplyModernTitleBar(hwnd);
                return 0;
            }

            case WM_CTLCOLORSTATIC:
            {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, theme.textPrimary);
                return reinterpret_cast<LRESULT>(theme.hBrSurface);
            }

            case WM_CTLCOLOREDIT:
            {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetBkColor(hdc, theme.surfaceAlt);
                SetTextColor(hdc, theme.textPrimary);
                return reinterpret_cast<LRESULT>(theme.hBrSurfaceAlt);
            }

            case WM_DRAWITEM:
            {
                auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                DrawFluentButton(dis, nullptr, IsPrimaryId(st, dis->CtlID), false, false, GetDpiScaleForWindow(hwnd));
                return TRUE;
            }

            case WM_COMMAND:
                if (st)
                {
                    const int id = LOWORD(wParam);
                    if (id == IDOK || id == IDCANCEL || id >= 100)
                    {
                        if (st->hEdit)
                        {
                            const int len = GetWindowTextLengthW(st->hEdit);
                            std::wstring buf(static_cast<size_t>(len + 1), L'\0');
                            GetWindowTextW(st->hEdit, buf.data(), len + 1);
                            buf.resize(static_cast<size_t>(len));
                            st->textResult = std::move(buf);
                        }
                        st->chosenId = id;
                        st->closed = true;
                        DestroyWindow(hwnd);
                        return 0;
                    }
                }
                break;

            case WM_CLOSE:
                if (st)
                {
                    st->chosenId = IDCANCEL;
                    st->closed = true;
                    DestroyWindow(hwnd);
                }
                return 0;

            case WM_NCDESTROY:
                if (st)
                {
                    if (st->hFontTitle) DeleteObject(st->hFontTitle);
                    if (st->hFontBody) DeleteObject(st->hFontBody);
                    if (st->hFontBold) DeleteObject(st->hFontBold);
                }
                break;
            }

            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        void RunModalLoop(HWND hwnd, HWND owner, SimpleDialogState& st)
        {
            CenterWindowOnMonitor(hwnd, owner);
            if (owner) EnableWindow(owner, FALSE);
            ShowWindow(hwnd, SW_SHOW);
            UpdateWindow(hwnd);
            if (st.hEdit) SetFocus(st.hEdit);

            MSG msg{};
            while (!st.closed && IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0)
            {
                if (msg.message == WM_KEYDOWN)
                {
                    if (msg.wParam == VK_ESCAPE)
                    {
                        SendMessageW(hwnd, WM_COMMAND, IDCANCEL, 0);
                        continue;
                    }
                    if (msg.wParam == VK_RETURN && (!st.primaryIds.empty()))
                    {
                        SendMessageW(hwnd, WM_COMMAND, st.primaryIds[0], 0);
                        continue;
                    }
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }

            if (owner && IsWindow(owner))
            {
                EnableWindow(owner, TRUE);
                SetForegroundWindow(owner);
            }
        }
    }

    std::optional<std::wstring> ShowPasswordDialog(
        HWND owner,
        const std::wstring& title,
        const std::wstring& prompt,
        const std::wstring& initialValue)
    {
        const wchar_t* kCls = L"Smart7zSimpleDialog";
        RegisterWindowClassOnce(kCls, SimpleDlgProc, GetTheme().hBrSurface);

        SimpleDialogState st;
        st.primaryIds = { IDOK };
        const float dpi = GetDpiScaleForWindow(owner);
        auto S = [dpi](int v) { return ScalePx(v, dpi); };

        const int cw = S(400), ch = S(156);
        RECT rc{ 0, 0, cw, ch };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(0, kCls, title.c_str(), style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd)
            return std::nullopt;

        st.hFontBody = CreateUiFont(92, dpi, false);
        st.hFontBold = CreateUiFont(92, dpi, true);
        const int pad = S(18);
        const int iw = cw - pad * 2;

        HWND lbl = CreateWindowExW(0, L"STATIC", prompt.c_str(), WS_CHILD | WS_VISIBLE,
            pad, S(18), iw, S(36), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        st.hEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", initialValue.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
            pad, S(60), iw, S(28), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        const int bw = S(78), bh = S(32);
        HWND btnCancel = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            cw - pad - bw, ch - pad - bh, bw, bh, hwnd, reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
        HWND btnOk = CreateWindowExW(0, L"BUTTON", L"確定", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            cw - pad - bw * 2 - S(8), ch - pad - bh, bw, bh, hwnd, reinterpret_cast<HMENU>(IDOK), nullptr, nullptr);
        SendMessageW(btnCancel, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        SendMessageW(btnOk, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBold), TRUE);

        RunModalLoop(hwnd, owner, st);
        if (st.chosenId == IDOK)
            return st.textResult;
        return std::nullopt;
    }

    std::wstring ShowOverwriteDialog(HWND owner, const std::wstring& conflictSummary)
    {
        const wchar_t* kCls = L"Smart7zSimpleDialog";
        RegisterWindowClassOnce(kCls, SimpleDlgProc, GetTheme().hBrSurface);

        SimpleDialogState st;
        st.primaryIds = { 101 };
        const float dpi = GetDpiScaleForWindow(owner);
        auto S = [dpi](int v) { return ScalePx(v, dpi); };

        const int cw = S(460), ch = S(162);
        RECT rc{ 0, 0, cw, ch };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(0, kCls, L"檔案已存在", style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd)
            return L"";

        st.hFontBody = CreateUiFont(92, dpi, false);
        st.hFontBold = CreateUiFont(92, dpi, true);
        const int pad = S(18);

        HWND lbl = CreateWindowExW(0, L"STATIC", conflictSummary.c_str(), WS_CHILD | WS_VISIBLE,
            pad, S(18), cw - pad * 2, S(76), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        const int y = ch - pad - S(32);
        const int h = S(32);
        HWND b1 = CreateWindowExW(0, L"BUTTON", L"覆蓋全部", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            pad, y, S(94), h, hwnd, reinterpret_cast<HMENU>(101), nullptr, nullptr);
        HWND b2 = CreateWindowExW(0, L"BUTTON", L"略過已存在", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            pad + S(102), y, S(104), h, hwnd, reinterpret_cast<HMENU>(102), nullptr, nullptr);
        HWND b3 = CreateWindowExW(0, L"BUTTON", L"自動重新命名", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            pad + S(214), y, S(116), h, hwnd, reinterpret_cast<HMENU>(103), nullptr, nullptr);
        HWND b4 = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            pad + S(338), y, S(78), h, hwnd, reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);

        SendMessageW(b1, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBold), TRUE);
        SendMessageW(b2, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        SendMessageW(b3, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        SendMessageW(b4, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        RunModalLoop(hwnd, owner, st);
        switch (st.chosenId)
        {
        case 101: return L"-aoa";
        case 102: return L"-aos";
        case 103: return L"-aou";
        default: return L"";
        }
    }

    void ShowMissingSevenZipDialog()
    {
        const wchar_t* kCls = L"Smart7zSimpleDialog";
        RegisterWindowClassOnce(kCls, SimpleDlgProc, GetTheme().hBrSurface);

        SimpleDialogState st;
        st.primaryIds = { 101 };
        const float dpi = GetDpiScaleForWindow(nullptr);
        auto S = [dpi](int v) { return ScalePx(v, dpi); };

        const int cw = S(490), ch = S(216);
        RECT rc{ 0, 0, cw, ch };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(0, kCls, L"Smart7zLauncher - 尚未安裝 7-Zip", style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            nullptr, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd)
            return;

        st.hFontTitle = CreateUiFont(120, dpi, true);
        st.hFontBody = CreateUiFont(95, dpi, false);
        st.hFontBold = CreateUiFont(92, dpi, true);
        const int pad = S(22);

        HWND lblT = CreateWindowExW(0, L"STATIC", L"找不到已安裝的 7-Zip", WS_CHILD | WS_VISIBLE,
            pad, S(20), cw - pad * 2, S(28), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lblT, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontTitle), TRUE);

        const wchar_t* msg =
            L"Smart7zLauncher 需要呼叫本機安裝的 7-Zip（7z.exe）才能進行解壓縮、壓縮與預覽。\n\n"
            L"本專案不包含 7-Zip 執行檔。建議前往官方網站下載並安裝最新版本（21.00 以上以支援舊版 ZIP 編碼自動修正 -mcp）。";
        HWND lblB = CreateWindowExW(0, L"STATIC", msg, WS_CHILD | WS_VISIBLE,
            pad, S(56), cw - pad * 2, S(96), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lblB, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        const int y = ch - pad - S(34);
        HWND btnClose = CreateWindowExW(0, L"BUTTON", L"關閉", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            cw - pad - S(84), y, S(84), S(34), hwnd, reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
        HWND btnDl = CreateWindowExW(0, L"BUTTON", L"前往 7-Zip 官網下載", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            cw - pad - S(84) - S(10) - S(172), y, S(172), S(34), hwnd, reinterpret_cast<HMENU>(101), nullptr, nullptr);
        SendMessageW(btnClose, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        SendMessageW(btnDl, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBold), TRUE);

        RunModalLoop(hwnd, nullptr, st);
        if (st.chosenId == 101)
        {
            ShellExecuteW(nullptr, L"open", UpdateChecker::kOfficialDownloadUrl, nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    void ShowUpdateAvailableDialog(
        HWND owner,
        const std::wstring& installedVer,
        const std::wstring& latestVer,
        bool belowMcp)
    {
        const wchar_t* kCls = L"Smart7zSimpleDialog";
        RegisterWindowClassOnce(kCls, SimpleDlgProc, GetTheme().hBrSurface);

        SimpleDialogState st;
        st.primaryIds = { 101 };
        const float dpi = GetDpiScaleForWindow(owner);
        auto S = [dpi](int v) { return ScalePx(v, dpi); };

        const int cw = S(490), ch = S(belowMcp ? 228 : 196);
        RECT rc{ 0, 0, cw, ch };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(0, kCls, L"7-Zip 有新版本可供更新", style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd)
            return;

        st.hFontTitle = CreateUiFont(120, dpi, true);
        st.hFontBody = CreateUiFont(95, dpi, false);
        st.hFontBold = CreateUiFont(92, dpi, true);
        const int pad = S(22);

        const std::wstring title = L"發現 7-Zip 新版本 " + latestVer;
        HWND lblT = CreateWindowExW(0, L"STATIC", title.c_str(), WS_CHILD | WS_VISIBLE,
            pad, S(20), cw - pad * 2, S(28), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lblT, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontTitle), TRUE);

        std::wstring body = L"偵測到官方新版 7-Zip " + latestVer + L"（目前本機版本：" + installedVer +
            L"）。\n建議更新至最新版本，以獲得安全性修補與最佳相容性。";
        if (belowMcp)
            body += L"\n\n提示：目前版本低於 21.00，更新後將自動啟用舊版 ZIP 編碼自動修正（-mcp）。";

        HWND lblB = CreateWindowExW(0, L"STATIC", body.c_str(), WS_CHILD | WS_VISIBLE,
            pad, S(56), cw - pad * 2, ch - S(120), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lblB, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        const int y = ch - pad - S(34);
        HWND btnLater = CreateWindowExW(0, L"BUTTON", L"稍後提醒", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            cw - pad - S(86), y, S(86), S(34), hwnd, reinterpret_cast<HMENU>(IDCANCEL), nullptr, nullptr);
        HWND btnSkip = CreateWindowExW(0, L"BUTTON", L"略過此版本", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            cw - pad - S(86) - S(8) - S(98), y, S(98), S(34), hwnd, reinterpret_cast<HMENU>(102), nullptr, nullptr);
        HWND btnDl = CreateWindowExW(0, L"BUTTON", L"前往官網下載", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            cw - pad - S(86) - S(8) - S(98) - S(8) - S(128), y, S(128), S(34), hwnd, reinterpret_cast<HMENU>(101), nullptr, nullptr);
        SendMessageW(btnLater, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        SendMessageW(btnSkip, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        SendMessageW(btnDl, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBold), TRUE);

        RunModalLoop(hwnd, owner, st);
        if (st.chosenId == 101)
        {
            ShellExecuteW(nullptr, L"open", UpdateChecker::kOfficialDownloadUrl, nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (st.chosenId == 102)
        {
            auto s = UiSettings::Load();
            s.ignoredSevenZipVersion = latestVer;
            s.Save();
        }
    }
}
