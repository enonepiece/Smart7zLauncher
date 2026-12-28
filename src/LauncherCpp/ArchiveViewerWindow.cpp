#include "ArchiveViewerWindow.h"

#include "../CoreCpp/PasswordStore.h"
#include "../CoreCpp/SevenZipEngine.h"
#include "../CoreCpp/UiSettings.h"
#include "../CoreCpp/UpdateChecker.h"
#include "../CoreCpp/ZipFastReader.h"
#include "CommonDialogs.h"
#include "FeatureDialogs.h"
#include "PreviewPane.h"
#include "ProgressDialog.h"
#include "ResourceIds.h"
#include "SmartOperations.h"
#include "Win32Theme.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <thread>
#include <unordered_map>

#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")

namespace fs = std::filesystem;

namespace smart7z::ui
{
    namespace
    {
        constexpr UINT kMsgArchiveLoaded = WM_APP + 10;
        constexpr UINT kMsgUpdateCheckDone = WM_APP + 11;

        constexpr int kIdBtnOpen = 701;
        constexpr int kIdBtnCompress = 702;
        constexpr int kIdBtnSmartExtract = 703;
        constexpr int kIdBtnExtractMenu = 704;
        constexpr int kIdBtnEncodingMenu = 705;
        constexpr int kIdBtnOptionsMenu = 706;
        constexpr int kIdBtnUp = 707;
        constexpr int kIdTxtSearch = 708;
        constexpr int kIdTreeView = 709;
        constexpr int kIdListView = 710;

        // Menu IDs
        constexpr int kMenuExtractSmart = 801;
        constexpr int kMenuExtractHere = 802;
        constexpr int kMenuExtractNamed = 803;
        constexpr int kMenuExtractAllTo = 804;
        constexpr int kMenuExtractSelTo = 805;
        constexpr int kMenuTestArchive = 806;

        constexpr int kMenuEncBase = 820; // 820..825

        constexpr int kMenuOptCreate = 840;
        constexpr int kMenuOptPassword = 841;
        constexpr int kMenuOptPwdMgr = 842;
        constexpr int kMenuOptComment = 843;
        constexpr int kMenuOptThemeAuto = 844;
        constexpr int kMenuOptThemeLight = 845;
        constexpr int kMenuOptThemeDark = 846;
        constexpr int kMenuOptTogglePreview = 847;
        constexpr int kMenuOptOpenAfter = 848;
        constexpr int kMenuOptAssoc = 849;
        constexpr int kMenuOptCheckUpdate = 850;

        constexpr int kMenuCtxOpen = 860;
        constexpr int kMenuCtxExtractSel = 861;
        constexpr int kMenuCtxRename = 862;
        constexpr int kMenuCtxDelete = 863;
        constexpr int kMenuCtxSelectAll = 864;

        struct EncodingChoice
        {
            const wchar_t* label;
            const wchar_t* shortLabel;
            const wchar_t* mcpArg;
            bool isAuto;
        };

        constexpr EncodingChoice kEncodings[] = {
            { L"自動偵測", L"自動", L"", true },
            { L"UTF-8", L"UTF-8", L"", false },
            { L"CP950 (繁體 Big5)", L"950", L"-mcp=950", false },
            { L"CP936 (簡體 GBK)", L"936", L"-mcp=936", false },
            { L"CP932 (日文 Shift-JIS)", L"932", L"-mcp=932", false },
            { L"CP949 (韓文 EUC-KR)", L"949", L"-mcp=949", false }
        };

        struct ArchiveLoadedPayload
        {
            uint64_t generation = 0;
            std::wstring archivePath;
            std::wstring mcpArg;
            ArchiveListResult result;
        };

        struct UpdateCheckPayload
        {
            bool manual = false;
            bool networkOk = false;
            Version2 installed{};
            Version2 latest{};
        };

        int GetSystemSmallIconIndex(const std::wstring& fileName, bool isDir)
        {
            SHFILEINFOW sfi{};
            const DWORD attrs = isDir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            const wchar_t* name = isDir ? L"folder" : fileName.c_str();
            if (SHGetFileInfoW(name, attrs, &sfi, sizeof(sfi), SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES))
                return sfi.iIcon;
            return 0;
        }

        std::wstring PickExtractFolder(HWND owner, const wchar_t* title)
        {
            std::wstring result;
            IFileOpenDialog* pDlg = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pDlg))) && pDlg)
            {
                DWORD opts = 0;
                if (SUCCEEDED(pDlg->GetOptions(&opts)))
                    pDlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                pDlg->SetTitle(title);
                if (SUCCEEDED(pDlg->Show(owner)))
                {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(pDlg->GetResult(&item)) && item)
                    {
                        PWSTR pPath = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pPath)) && pPath)
                        {
                            result = pPath;
                            CoTaskMemFree(pPath);
                        }
                        item->Release();
                    }
                }
                pDlg->Release();
            }
            return result;
        }

        std::wstring WriteListFileUtf8(const std::vector<std::wstring>& paths)
        {
            wchar_t tempDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tempDir);
            wchar_t tempFile[MAX_PATH]{};
            GetTempFileNameW(tempDir, L"s7l", 0, tempFile);
            std::string utf8;
            for (const auto& p : paths)
            {
                utf8.append(WideToUtf8(p));
                utf8.append("\r\n");
            }
            HANDLE h = CreateFileW(tempFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD wr = 0;
                if (!utf8.empty()) WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &wr, nullptr);
                CloseHandle(h);
            }
            return tempFile;
        }

        class ArchiveViewerApp
        {
        public:
            ArchiveViewerApp(const SevenZipInfo& info, const std::wstring& initialArchive)
                : m_info(info), m_initialArchive(initialArchive), m_settings(UiSettings::Load())
            {
                m_previewVisible = m_settings.previewVisible;
                wchar_t tempDir[MAX_PATH]{};
                GetTempPathW(MAX_PATH, tempDir);
                m_previewTempRoot = std::wstring(tempDir) + L"Smart7zPreview_" + std::to_wstring(GetCurrentProcessId());
            }

            ~ArchiveViewerApp()
            {
                if (!m_previewTempRoot.empty())
                {
                    std::error_code ec;
                    fs::remove_all(m_previewTempRoot, ec);
                }
                DeleteFonts();
            }

            int Run()
            {
                const wchar_t* kCls = L"Smart7zArchiveViewer";
                RegisterWindowClassOnce(kCls, StaticWndProc, GetTheme().hBrSurfaceAlt);

                m_dpi = GetDpiScaleForWindow(nullptr);
                const int winW = ScalePx(m_settings.windowWidth, m_dpi);
                const int winH = ScalePx(m_settings.windowHeight, m_dpi);

                m_hwnd = CreateWindowExW(
                    0, kCls, L"Smart7zLauncher",
                    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                    CW_USEDEFAULT, CW_USEDEFAULT, winW, winH,
                    nullptr, nullptr, GetModuleHandleW(nullptr), this);
                if (!m_hwnd)
                    return 1;

                // Re-query exact monitor DPI once handle exists
                const float realDpi = GetDpiScaleForWindow(m_hwnd);
                if (std::abs(realDpi - m_dpi) >= 0.01f)
                    m_dpi = realDpi;

                CreateFonts();
                CreateControls();
                LayoutAll();
                CenterWindowOnMonitor(m_hwnd, nullptr);
                ShowWindow(m_hwnd, m_settings.windowMaximized ? SW_SHOWMAXIMIZED : SW_SHOW);
                UpdateWindow(m_hwnd);

                if (!m_initialArchive.empty() && FileExistsW(m_initialArchive))
                    StartLoadArchive(m_initialArchive, true);

                StartUpdateCheck(false);

                MSG msg{};
                while (GetMessageW(&msg, nullptr, 0, 0) > 0)
                {
                    if (msg.message == WM_KEYDOWN)
                    {
                        if (HandleGlobalKeyDown(msg.wParam))
                            continue;
                    }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                return static_cast<int>(msg.wParam);
            }

        private:
            static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
            {
                ArchiveViewerApp* self = nullptr;
                if (msg == WM_CREATE)
                {
                    self = reinterpret_cast<ArchiveViewerApp*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
                    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
                    self->m_hwnd = hwnd;
                    ApplyModernTitleBar(hwnd);
                    DragAcceptFiles(hwnd, TRUE);
                    return 0;
                }
                self = reinterpret_cast<ArchiveViewerApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                if (self)
                    return self->HandleMessage(msg, wParam, lParam);
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            }

            void CreateFonts()
            {
                DeleteFonts();
                m_hFontBody = CreateUiFont(92, m_dpi, false);
                m_hFontBold = CreateUiFont(92, m_dpi, true);
                m_hFontSmall = CreateUiFont(85, m_dpi, false);
            }

            void DeleteFonts()
            {
                if (m_hFontBody) { DeleteObject(m_hFontBody); m_hFontBody = nullptr; }
                if (m_hFontBold) { DeleteObject(m_hFontBold); m_hFontBold = nullptr; }
                if (m_hFontSmall) { DeleteObject(m_hFontSmall); m_hFontSmall = nullptr; }
            }

            void CreateControls()
            {
                const auto& t = GetTheme();
                auto mkBtn = [&](const wchar_t* txt, int id, HFONT f) -> HWND {
                    HWND h = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                        0, 0, 60, 30, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
                    return h;
                };

                m_hBtnOpen = mkBtn(L"開啟", kIdBtnOpen, m_hFontBody);
                m_hBtnCompress = mkBtn(L"壓縮", kIdBtnCompress, m_hFontBody);
                m_hBtnSmartExtract = mkBtn(L"智慧解壓", kIdBtnSmartExtract, m_hFontBold);
                m_hBtnExtractMenu = mkBtn(L"解壓縮 ▾", kIdBtnExtractMenu, m_hFontBody);
                m_hBtnEncoding = mkBtn(L"自動 ▾", kIdBtnEncodingMenu, m_hFontBody);
                m_hBtnOptions = mkBtn(L"選項 ▾", kIdBtnOptionsMenu, m_hFontBody);

                m_hBtnUp = mkBtn(L"↑", kIdBtnUp, m_hFontBody);
                m_hTxtPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL,
                    0, 0, 200, 26, m_hwnd, nullptr, nullptr, nullptr);
                SendMessageW(m_hTxtPath, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);

                m_hTxtSearch = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                    0, 0, 180, 26, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTxtSearch)), nullptr, nullptr);
                SendMessageW(m_hTxtSearch, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                SendMessageW(m_hTxtSearch, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"搜尋檔案..."));

                // Attach shared system small image list for real Windows per-extension icons
                SHFILEINFOW sfi{};
                m_sysImageList = reinterpret_cast<HIMAGELIST>(
                    SHGetFileInfoW(L"x.zip", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));

                m_hTree = CreateWindowExW(0, WC_TREEVIEWW, nullptr,
                    WS_CHILD | WS_VISIBLE | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT,
                    0, 0, 200, 200, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTreeView)), nullptr, nullptr);
                SendMessageW(m_hTree, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                TreeView_SetBkColor(m_hTree, t.sidebarBg);
                TreeView_SetTextColor(m_hTree, t.textPrimary);
                TreeView_SetItemHeight(m_hTree, ScalePx(26, m_dpi));
                SetWindowTheme(m_hTree, t.isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
                if (m_sysImageList)
                    TreeView_SetImageList(m_hTree, m_sysImageList, TVSIL_NORMAL);

                m_preview.Create(m_hwnd, m_dpi);
                m_preview.onRequestExternalOpen = [this]() { ActivateSelectedItem(); };
                m_preview.onRequestPasswordPrompt = [this]() { PromptAndSetPassword(true); };
                if (!m_previewVisible)
                    ShowWindow(m_preview.GetHwnd(), SW_HIDE);

                m_hList = CreateWindowExW(0, WC_LISTVIEWW, nullptr,
                    WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS,
                    0, 0, 400, 300, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdListView)), nullptr, nullptr);
                SendMessageW(m_hList, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                ListView_SetExtendedListViewStyle(m_hList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
                ListView_SetBkColor(m_hList, t.surface);
                ListView_SetTextBkColor(m_hList, t.surface);
                ListView_SetTextColor(m_hList, t.textPrimary);
                SetWindowTheme(m_hList, t.isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
                if (m_sysImageList)
                    ListView_SetImageList(m_hList, m_sysImageList, LVSIL_SMALL);

                const struct { const wchar_t* name; int w; int fmt; } cols[] = {
                    { L"名稱", 320, LVCFMT_LEFT },
                    { L"大小", 96, LVCFMT_RIGHT },
                    { L"壓縮大小", 96, LVCFMT_RIGHT },
                    { L"修改日期", 148, LVCFMT_LEFT },
                    { L"屬性", 76, LVCFMT_CENTER },
                    { L"CRC", 92, LVCFMT_CENTER }
                };
                for (int i = 0; i < 6; ++i)
                {
                    LVCOLUMNW col{};
                    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
                    col.pszText = const_cast<LPWSTR>(cols[i].name);
                    col.cx = ScalePx(cols[i].w, m_dpi);
                    col.fmt = cols[i].fmt;
                    ListView_InsertColumn(m_hList, i, &col);
                }

                m_hStatus = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
                    0, 0, 0, 0, m_hwnd, nullptr, nullptr, nullptr);
                SendMessageW(m_hStatus, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontSmall), TRUE);
                UpdateStatusBar(L"請點擊「開啟」或直接拖曳壓縮檔至此視窗");
            }

            void LayoutAll()
            {
                if (!m_hwnd) return;
                RECT cr{};
                GetClientRect(m_hwnd, &cr);
                const int w = cr.right - cr.left;
                const int h = cr.bottom - cr.top;
                auto S = [this](int v) { return ScalePx(v, m_dpi); };

                const int pad = S(8);
                const int tbH = S(42);
                const int navH = S(36);

                SendMessageW(m_hStatus, WM_SIZE, 0, 0);
                RECT sr{};
                GetWindowRect(m_hStatus, &sr);
                const int sbH = sr.bottom - sr.top;

                int x = pad;
                const int btnY = S(6);
                const int btnH = S(30);
                MoveWindow(m_hBtnOpen, x, btnY, S(56), btnH, TRUE); x += S(60);
                MoveWindow(m_hBtnCompress, x, btnY, S(56), btnH, TRUE); x += S(66);
                MoveWindow(m_hBtnSmartExtract, x, btnY, S(94), btnH, TRUE); x += S(98);
                MoveWindow(m_hBtnExtractMenu, x, btnY, S(84), btnH, TRUE); x += S(92);
                MoveWindow(m_hBtnEncoding, x, btnY, S(76), btnH, TRUE);
                MoveWindow(m_hBtnOptions, std::max(x + S(80), w - pad - S(72)), btnY, S(72), btnH, TRUE);

                const int navY = tbH + S(4);
                const int searchW = S(200);
                MoveWindow(m_hBtnUp, pad, navY, S(32), S(28), TRUE);
                MoveWindow(m_hTxtPath, pad + S(38), navY + S(1), std::max(80, w - pad * 2 - S(38) - searchW - S(8)), S(26), TRUE);
                MoveWindow(m_hTxtSearch, std::max(pad + S(120), w - pad - searchW), navY + S(1), searchW, S(26), TRUE);

                const int bodyY = tbH + navH + S(6);
                const int bodyH = std::max(80, h - bodyY - sbH);
                const int splitW = S(4);

                int outerX = ScalePx(m_settings.outerSplitterDistance, m_dpi);
                outerX = std::clamp(outerX, S(140), std::max(S(140), w - S(220)));

                if (m_previewVisible)
                {
                    int leftH = ScalePx(m_settings.leftSplitterDistance, m_dpi);
                    leftH = std::clamp(leftH, S(80), std::max(S(80), bodyH - S(100)));
                    MoveWindow(m_hTree, 0, bodyY, outerX, leftH, TRUE);
                    MoveWindow(m_preview.GetHwnd(), 0, bodyY + leftH + splitW, outerX, std::max(40, bodyH - leftH - splitW), TRUE);
                    ShowWindow(m_preview.GetHwnd(), SW_SHOW);
                }
                else
                {
                    MoveWindow(m_hTree, 0, bodyY, outerX, bodyH, TRUE);
                    ShowWindow(m_preview.GetHwnd(), SW_HIDE);
                }

                MoveWindow(m_hList, outerX + splitW, bodyY, std::max(60, w - outerX - splitW), bodyH, TRUE);

                // Status bar parts
                int parts[3] = { std::max(100, w - S(250)), std::max(160, w - S(110)), -1 };
                SendMessageW(m_hStatus, SB_SETPARTS, 3, reinterpret_cast<LPARAM>(parts));
            }

            void ApplyDpiScale(float newDpi, const RECT* suggested)
            {
                const float oldDpi = m_dpi;
                if (std::abs(newDpi - oldDpi) < 0.01f && !suggested)
                    return;

                const float ratio = oldDpi > 0.01f ? (newDpi / oldDpi) : 1.0f;
                m_dpi = newDpi;
                CreateFonts();

                for (HWND h : { m_hBtnOpen, m_hBtnCompress, m_hBtnExtractMenu, m_hBtnEncoding, m_hBtnOptions, m_hBtnUp, m_hTxtPath, m_hTxtSearch, m_hTree, m_hList })
                {
                    if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                }
                SendMessageW(m_hBtnSmartExtract, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBold), TRUE);
                SendMessageW(m_hStatus, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontSmall), TRUE);
                TreeView_SetItemHeight(m_hTree, ScalePx(26, m_dpi));

                for (int i = 0; i < 6; ++i)
                {
                    const int curW = ListView_GetColumnWidth(m_hList, i);
                    ListView_SetColumnWidth(m_hList, i, std::max(ScalePx(48, m_dpi), static_cast<int>(curW * ratio)));
                }

                m_preview.ApplyDpiScale(m_dpi);

                if (suggested)
                {
                    SetWindowPos(m_hwnd, nullptr, suggested->left, suggested->top,
                        suggested->right - suggested->left, suggested->bottom - suggested->top,
                        SWP_NOZORDER | SWP_NOACTIVATE);
                }
                LayoutAll();
            }

            void UpdateStatusBar(const std::wstring& message = L"")
            {
                if (!m_hStatus) return;
                if (!message.empty())
                {
                    SendMessageW(m_hStatus, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(message.c_str()));
                }
                else
                {
                    int files = 0, dirs = 0;
                    int64_t raw = 0, packed = 0;
                    for (const auto& e : m_entries)
                    {
                        if (e.isDirectory) ++dirs;
                        else { ++files; raw += e.size; packed += e.packedSize; }
                    }
                    const std::wstring s = L"共 " + std::to_wstring(files) + L" 個檔案、" + std::to_wstring(dirs) + L" 個資料夾" +
                        (raw > 0 ? (L"  •  " + FormatBytes(raw) + L" / " + FormatBytes(packed)) : L"");
                    SendMessageW(m_hStatus, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(s.c_str()));
                }

                const int sel = ListView_GetSelectedCount(m_hList);
                const std::wstring selText = sel > 0 ? (L"選取 " + std::to_wstring(sel) + L" 項") : L"未選取";
                SendMessageW(m_hStatus, SB_SETTEXTW, 1, reinterpret_cast<LPARAM>(selText.c_str()));

                const std::wstring encText = m_activeMcpArg.empty()
                    ? L"編碼: UTF-8"
                    : (L"編碼: " + m_activeMcpArg.substr(5));
                SendMessageW(m_hStatus, SB_SETTEXTW, 2, reinterpret_cast<LPARAM>(encText.c_str()));
            }

            void StartLoadArchive(const std::wstring& path, bool resetEncoding)
            {
                if (!FileExistsW(path))
                    return;

                if (!EqualsIgnoreCase(m_currentArchive, path))
                {
                    m_currentPassword.clear();
                    m_currentFolder.clear();
                    SetWindowTextW(m_hTxtSearch, L"");
                }
                m_currentArchive = path;
                if (resetEncoding)
                {
                    m_selectedEncodingIdx = 0;
                    SetWindowTextW(m_hBtnEncoding, L"自動 ▾");
                }

                const auto enc = kEncodings[m_selectedEncodingIdx];
                const std::wstring pwd = m_currentPassword;
                const uint64_t gen = m_loadGen.fetch_add(1) + 1;
                UpdateStatusBar(L"正在讀取壓縮檔內容...");

                HWND hwnd = m_hwnd;
                SevenZipInfo info = m_info;
                std::thread([=]() {
                    auto* payload = new ArchiveLoadedPayload();
                    payload->generation = gen;
                    payload->archivePath = path;

                    if (ZipFastReader::TryFastListZipEntries(path, enc.isAuto, enc.mcpArg, payload->mcpArg, payload->result))
                    {
                        PostMessageW(hwnd, kMsgArchiveLoaded, 0, reinterpret_cast<LPARAM>(payload));
                        return;
                    }

                    payload->mcpArg = enc.isAuto
                        ? (info.SupportsMcp() ? ZipFastReader::DetectMcpArgument(path) : L"")
                        : enc.mcpArg;
                    payload->result = SevenZipEngine::ListArchiveEntries(info, path, payload->mcpArg, pwd);
                    PostMessageW(hwnd, kMsgArchiveLoaded, 0, reinterpret_cast<LPARAM>(payload));
                }).detach();
            }

            void OnArchiveLoaded(ArchiveLoadedPayload* payload)
            {
                if (!payload) return;
                if (payload->generation != m_loadGen.load())
                {
                    delete payload;
                    return;
                }

                m_activeMcpArg = payload->mcpArg;
                if (payload->result.requiresPassword)
                {
                    if (m_currentPassword.empty())
                    {
                        const std::wstring saved = PasswordStore::TryFindWorkingPassword(m_info, m_currentArchive, m_activeMcpArg);
                        if (!saved.empty())
                        {
                            m_currentPassword = saved;
                            delete payload;
                            StartLoadArchive(m_currentArchive, false);
                            return;
                        }
                    }

                    auto pwd = ShowPasswordDialog(m_hwnd, L"輸入壓縮檔密碼", payload->result.errorMessage);
                    delete payload;
                    if (pwd.has_value())
                    {
                        m_currentPassword = *pwd;
                        StartLoadArchive(m_currentArchive, false);
                    }
                    else
                    {
                        m_entries.clear();
                        m_entriesByParent.clear();
                        PopulateTree();
                        PopulateList();
                        m_preview.ShowEmpty(L"已取消密碼輸入");
                        UpdateStatusBar(L"需要密碼才能開啟此壓縮檔");
                    }
                    return;
                }

                if (!payload->result.success)
                {
                    MessageBoxW(m_hwnd, payload->result.errorMessage.c_str(), L"無法讀取壓縮檔", MB_OK | MB_ICONERROR);
                    delete payload;
                    UpdateStatusBar(L"讀取失敗");
                    return;
                }

                m_entries = std::move(payload->result.entries);
                m_entriesByParent = std::move(payload->result.entriesByParent);
                delete payload;

                const std::wstring title = GetFileName(m_currentArchive) + L" - Smart7zLauncher";
                SetWindowTextW(m_hwnd, title.c_str());

                PopulateTree();
                PopulateList();
                m_preview.ShowEmpty(L"選取檔案以即時預覽內容");
                UpdateStatusBar();
            }

            void PopulateTree()
            {
                m_suppressTree = true;
                TreeView_DeleteAllItems(m_hTree);
                m_treePaths.clear();

                if (!m_currentArchive.empty())
                {
                    const int archIcon = GetSystemSmallIconIndex(m_currentArchive, false);
                    const int dirIcon = GetSystemSmallIconIndex(L"folder", true);
                    std::wstring rootName = GetFileName(m_currentArchive);

                    TVINSERTSTRUCTW tvis{};
                    tvis.hParent = TVI_ROOT;
                    tvis.hInsertAfter = TVI_LAST;
                    tvis.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
                    tvis.item.pszText = const_cast<LPWSTR>(rootName.c_str());
                    tvis.item.iImage = archIcon;
                    tvis.item.iSelectedImage = archIcon;
                    HTREEITEM hRoot = TreeView_InsertItem(m_hTree, &tvis);
                    m_treePaths[hRoot] = L"";

                    std::unordered_map<std::wstring, HTREEITEM> map;
                    map[L""] = hRoot;

                    std::vector<size_t> dirIndices;
                    for (size_t i = 0; i < m_entries.size(); ++i)
                        if (m_entries[i].isDirectory) dirIndices.push_back(i);
                    std::sort(dirIndices.begin(), dirIndices.end(), [this](size_t a, size_t b) {
                        return _wcsicmp(m_entries[a].fullPath.c_str(), m_entries[b].fullPath.c_str()) < 0;
                    });

                    for (size_t idx : dirIndices)
                    {
                        const auto& d = m_entries[idx];
                        const std::wstring pKey = ToLowerAscii(d.parentPath);
                        HTREEITEM hParent = map.count(pKey) ? map[pKey] : hRoot;
                        TVINSERTSTRUCTW child{};
                        child.hParent = hParent;
                        child.hInsertAfter = TVI_LAST;
                        child.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
                        child.item.pszText = const_cast<LPWSTR>(d.name.c_str());
                        child.item.iImage = dirIcon;
                        child.item.iSelectedImage = dirIcon;
                        HTREEITEM hNode = TreeView_InsertItem(m_hTree, &child);
                        map[ToLowerAscii(d.fullPath)] = hNode;
                        m_treePaths[hNode] = d.fullPath;
                    }

                    TreeView_Expand(m_hTree, hRoot, TVE_EXPAND);
                    TreeView_SelectItem(m_hTree, hRoot);
                }

                m_suppressTree = false;
            }

            void PopulateList()
            {
                SendMessageW(m_hList, WM_SETREDRAW, FALSE, 0);
                ListView_DeleteAllItems(m_hList);
                m_visibleIndices.clear();

                if (m_currentArchive.empty())
                {
                    SetWindowTextW(m_hTxtPath, L"");
                    SendMessageW(m_hList, WM_SETREDRAW, TRUE, 0);
                    return;
                }

                wchar_t qBuf[256]{};
                GetWindowTextW(m_hTxtSearch, qBuf, 256);
                const std::wstring query = ToLowerAscii(qBuf);

                if (!query.empty())
                {
                    SetWindowTextW(m_hTxtPath, (GetFileName(m_currentArchive) + L"  [搜尋: " + qBuf + L"]").c_str());
                    for (size_t i = 0; i < m_entries.size(); ++i)
                    {
                        if (ToLowerAscii(m_entries[i].fullPath).find(query) != std::wstring::npos)
                            m_visibleIndices.push_back(i);
                    }
                }
                else
                {
                    const std::wstring pathDisp = m_currentFolder.empty()
                        ? GetFileName(m_currentArchive)
                        : (GetFileName(m_currentArchive) + L" \\ " + m_currentFolder);
                    SetWindowTextW(m_hTxtPath, pathDisp.c_str());

                    auto it = m_entriesByParent.find(ToLowerAscii(m_currentFolder));
                    if (it != m_entriesByParent.end())
                        m_visibleIndices = it->second;
                }

                std::sort(m_visibleIndices.begin(), m_visibleIndices.end(), [this](size_t a, size_t b) {
                    const auto& ea = m_entries[a];
                    const auto& eb = m_entries[b];
                    if (ea.isDirectory != eb.isDirectory)
                        return ea.isDirectory;
                    int cmp = 0;
                    switch (m_sortCol)
                    {
                    case 1: cmp = (ea.size < eb.size) ? -1 : (ea.size > eb.size ? 1 : 0); break;
                    case 2: cmp = (ea.packedSize < eb.packedSize) ? -1 : (ea.packedSize > eb.packedSize ? 1 : 0); break;
                    case 3: cmp = _wcsicmp(ea.modified.c_str(), eb.modified.c_str()); break;
                    case 4: cmp = _wcsicmp(ea.attributes.c_str(), eb.attributes.c_str()); break;
                    case 5: cmp = _wcsicmp(ea.crc.c_str(), eb.crc.c_str()); break;
                    default: cmp = _wcsicmp(ea.name.c_str(), eb.name.c_str()); break;
                    }
                    return m_sortAsc ? (cmp < 0) : (cmp > 0);
                });

                ListView_SetItemCount(m_hList, static_cast<int>(m_visibleIndices.size()));
                for (int row = 0; row < static_cast<int>(m_visibleIndices.size()); ++row)
                {
                    const auto& e = m_entries[m_visibleIndices[static_cast<size_t>(row)]];
                    std::wstring dispName = query.empty() ? e.name : e.fullPath;
                    if (!e.isDirectory && e.isEncrypted)
                        dispName += L" *";

                    LVITEMW lvi{};
                    lvi.mask = LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM;
                    lvi.iItem = row;
                    lvi.pszText = const_cast<LPWSTR>(dispName.c_str());
                    lvi.iImage = GetSystemSmallIconIndex(e.name, e.isDirectory);
                    lvi.lParam = static_cast<LPARAM>(m_visibleIndices[static_cast<size_t>(row)]);
                    ListView_InsertItem(m_hList, &lvi);

                    if (!e.isDirectory)
                    {
                        const std::wstring sz = FormatBytes(e.size);
                        const std::wstring pk = FormatBytes(e.packedSize);
                        const std::wstring attr = e.isEncrypted ? (e.attributes + L" *") : e.attributes;
                        ListView_SetItemText(m_hList, row, 1, const_cast<LPWSTR>(sz.c_str()));
                        ListView_SetItemText(m_hList, row, 2, const_cast<LPWSTR>(pk.c_str()));
                        ListView_SetItemText(m_hList, row, 3, const_cast<LPWSTR>(e.modified.c_str()));
                        ListView_SetItemText(m_hList, row, 4, const_cast<LPWSTR>(attr.c_str()));
                        ListView_SetItemText(m_hList, row, 5, const_cast<LPWSTR>(e.crc.c_str()));
                    }
                    else
                    {
                        ListView_SetItemText(m_hList, row, 3, const_cast<LPWSTR>(e.modified.c_str()));
                        ListView_SetItemText(m_hList, row, 4, const_cast<LPWSTR>(L"資料夾"));
                    }
                }

                SendMessageW(m_hList, WM_SETREDRAW, TRUE, 0);
                InvalidateRect(m_hList, nullptr, TRUE);
                UpdateStatusBar();
            }

            std::vector<size_t> GetSelectedEntryIndices() const
            {
                std::vector<size_t> out;
                int item = -1;
                while ((item = ListView_GetNextItem(m_hList, item, LVNI_SELECTED)) != -1)
                {
                    LVITEMW lvi{};
                    lvi.mask = LVIF_PARAM;
                    lvi.iItem = item;
                    if (ListView_GetItem(m_hList, &lvi))
                        out.push_back(static_cast<size_t>(lvi.lParam));
                }
                return out;
            }

            void UpdatePreviewForSelection()
            {
                if (!m_previewVisible) return;
                const auto sel = GetSelectedEntryIndices();
                if (m_currentArchive.empty() || sel.empty())
                {
                    m_preview.ShowEmpty(L"選取檔案以即時預覽內容");
                    return;
                }
                if (sel.size() > 1)
                {
                    int64_t total = 0;
                    for (size_t idx : sel) if (!m_entries[idx].isDirectory) total += m_entries[idx].size;
                    m_preview.ShowEmpty(L"已選取 " + std::to_wstring(sel.size()) + L" 個項目\n總大小：" + FormatBytes(total));
                    return;
                }
                const auto& e = m_entries[sel[0]];
                if (e.isDirectory)
                    m_preview.ShowFolderSummary(e, m_entries);
                else
                    m_preview.ShowEntryAsync(m_info, m_currentArchive, e, m_previewTempRoot, m_activeMcpArg, m_currentPassword);
            }

            void ActivateSelectedItem()
            {
                const auto sel = GetSelectedEntryIndices();
                if (sel.empty()) return;
                const auto& e = m_entries[sel[0]];
                if (e.isDirectory)
                {
                    m_currentFolder = e.fullPath;
                    PopulateList();
                    return;
                }

                if (e.isEncrypted && m_currentPassword.empty())
                {
                    auto pwd = ShowPasswordDialog(m_hwnd, L"輸入壓縮檔密碼", L"請輸入密碼以開啟「" + e.name + L"」：");
                    if (!pwd.has_value() || pwd->empty())
                        return;
                    m_currentPassword = *pwd;
                    UpdatePreviewForSelection();
                    return;
                }

                // Extract single entry to temp and open with shell
                const std::wstring outDir = m_previewTempRoot + L"\\open_" + std::to_wstring(GetTickCount64());
                std::error_code ec;
                fs::create_directories(outDir, ec);
                std::wstring args = L"e -y -sccUTF-8 -mmt=on ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" ");
                args.append(L"-o\"").append(outDir).append(L"\" -- \"").append(m_currentArchive).append(L"\" \"").append(e.fullPath).push_back(L'"');

                const auto r = SevenZipEngine::RunProcessCapture(m_info.cliPath, args);
                const std::wstring extracted = outDir + L"\\" + e.name;
                if (r.exitCode == 0 && FileExistsW(extracted))
                {
                    ShellExecuteW(m_hwnd, L"open", extracted.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                else
                {
                    MessageBoxW(m_hwnd, L"無法開啟此檔案（密碼錯誤或檔案損毀）。", L"提示", MB_OK | MB_ICONWARNING);
                }
            }

            void PromptAndSetPassword(bool refreshPreview)
            {
                auto pwd = ShowPasswordDialog(m_hwnd, L"設定密碼", L"請輸入壓縮檔密碼（留空可清除）：", m_currentPassword);
                if (!pwd.has_value())
                    return;
                m_currentPassword = *pwd;
                if (!m_currentArchive.empty())
                {
                    if (refreshPreview && ListView_GetSelectedCount(m_hList) == 1)
                        UpdatePreviewForSelection();
                    else
                        StartLoadArchive(m_currentArchive, false);
                }
            }

            void PromptOpenArchive()
            {
                wchar_t fileBuf[MAX_PATH * 2]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = m_hwnd;
                ofn.lpstrFilter = L"壓縮檔 (*.zip;*.7z;*.rar;*.tar;*.gz;*.xz;*.bz2;*.iso;*.001)\0*.zip;*.7z;*.rar;*.tar;*.gz;*.xz;*.bz2;*.iso;*.001\0所有檔案 (*.*)\0*.*\0";
                ofn.lpstrFile = fileBuf;
                ofn.nMaxFile = MAX_PATH * 2;
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (GetOpenFileNameW(&ofn))
                    StartLoadArchive(fileBuf, true);
            }

            void ShowExtractPopupMenu()
            {
                RECT rc{};
                GetWindowRect(m_hBtnExtractMenu, &rc);
                HMENU hMenu = CreatePopupMenu();
                AppendMenuW(hMenu, MF_STRING, kMenuExtractSmart, L"智慧解壓縮（自動判斷資料夾）");
                AppendMenuW(hMenu, MF_STRING, kMenuExtractHere, L"解壓縮至此處");
                AppendMenuW(hMenu, MF_STRING, kMenuExtractNamed, L"解壓縮至同名資料夾");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuExtractAllTo, L"解壓縮全部至...");
                AppendMenuW(hMenu, MF_STRING, kMenuExtractSelTo, L"解壓縮選取項目至...");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuTestArchive, L"測試壓縮檔完整性");
                TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN, rc.left, rc.bottom, 0, m_hwnd, nullptr);
                DestroyMenu(hMenu);
            }

            void ShowEncodingPopupMenu()
            {
                RECT rc{};
                GetWindowRect(m_hBtnEncoding, &rc);
                HMENU hMenu = CreatePopupMenu();
                for (int i = 0; i < 6; ++i)
                {
                    UINT flags = MF_STRING | (i == m_selectedEncodingIdx ? MF_CHECKED : 0);
                    AppendMenuW(hMenu, flags, kMenuEncBase + i, kEncodings[i].label);
                }
                TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN, rc.left, rc.bottom, 0, m_hwnd, nullptr);
                DestroyMenu(hMenu);
            }

            void ShowOptionsPopupMenu()
            {
                RECT rc{};
                GetWindowRect(m_hBtnOptions, &rc);
                HMENU hMenu = CreatePopupMenu();
                AppendMenuW(hMenu, MF_STRING, kMenuOptCreate, L"建立新壓縮檔... (Ctrl+N)");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuOptPassword, L"設定壓縮檔密碼...");
                AppendMenuW(hMenu, MF_STRING, kMenuOptPwdMgr, L"常用密碼管理...");
                AppendMenuW(hMenu, MF_STRING, kMenuOptComment, L"檢視壓縮檔註解...");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

                HMENU hTheme = CreatePopupMenu();
                AppendMenuW(hTheme, MF_STRING | (EqualsIgnoreCase(m_settings.themeMode, L"Auto") ? MF_CHECKED : 0), kMenuOptThemeAuto, L"自動跟隨系統");
                AppendMenuW(hTheme, MF_STRING | (EqualsIgnoreCase(m_settings.themeMode, L"Light") ? MF_CHECKED : 0), kMenuOptThemeLight, L"淺色模式");
                AppendMenuW(hTheme, MF_STRING | (EqualsIgnoreCase(m_settings.themeMode, L"Dark") ? MF_CHECKED : 0), kMenuOptThemeDark, L"深色模式");
                AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hTheme), L"介面主題");

                AppendMenuW(hMenu, MF_STRING | (m_previewVisible ? MF_CHECKED : 0), kMenuOptTogglePreview, L"顯示左下預覽窗格 (Ctrl+P)");
                AppendMenuW(hMenu, MF_STRING | (m_settings.openFolderAfterExtract ? MF_CHECKED : 0), kMenuOptOpenAfter, L"解壓後自動開啟資料夾");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuOptAssoc, L"檔案關聯與 Win11 右鍵選單...");
                AppendMenuW(hMenu, MF_STRING, kMenuOptCheckUpdate, L"檢查 7-Zip 更新...");

                TrackPopupMenu(hMenu, TPM_RIGHTALIGN | TPM_TOPALIGN, rc.right, rc.bottom, 0, m_hwnd, nullptr);
                DestroyMenu(hMenu);
            }

            void ExtractToPath(const std::wstring& targetDir, bool selectedOnly)
            {
                if (m_currentArchive.empty()) return;
                std::wstring args = SevenZipEngine::BuildExtractArgs(m_info, m_currentArchive, targetDir, m_activeMcpArg, m_currentPassword, L"-aou");
                std::wstring listFile;
                if (selectedOnly)
                {
                    const auto sel = GetSelectedEntryIndices();
                    if (sel.empty()) return;
                    std::vector<std::wstring> paths;
                    for (size_t idx : sel) paths.push_back(m_entries[idx].fullPath);
                    listFile = WriteListFileUtf8(paths);
                    // Insert -scsUTF-8 -i@"listFile" right before --
                    const size_t dd = args.rfind(L"-- ");
                    if (dd != std::wstring::npos)
                        args.insert(dd, L"-scsUTF-8 -i@\"" + listFile + L"\" ");
                }

                const auto r = RunSevenZipWithProgress(m_hwnd, L"解壓縮", GetFileName(m_currentArchive), m_info.cliPath, args, GetParentDir(m_currentArchive), true);
                if (!listFile.empty()) DeleteFileW(listFile.c_str());
                if (r.exitCode == 0 && !r.wasCancelled && r.openFolderAfter)
                    ShellExecuteW(nullptr, L"open", targetDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }

            void TestCurrentArchive()
            {
                if (m_currentArchive.empty()) return;
                std::wstring args = L"t -y -bsp1 -sccUTF-8 -mmt=on ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" -- \"").append(m_currentArchive).push_back(L'"');

                const auto r = RunSevenZipWithProgress(m_hwnd, L"測試完整性", GetFileName(m_currentArchive), m_info.cliPath, args, GetParentDir(m_currentArchive), false);
                if (!r.wasCancelled)
                {
                    MessageBoxW(m_hwnd,
                        r.exitCode == 0 ? L"測試通過：壓縮檔完整且無錯誤。" : (L"測試失敗：\n" + Utf8ToWide(r.stderrUtf8)).c_str(),
                        L"測試完整性",
                        MB_OK | (r.exitCode == 0 ? MB_ICONINFORMATION : MB_ICONERROR));
                }
            }

            void DeleteSelectedEntries()
            {
                if (m_currentArchive.empty()) return;
                const auto sel = GetSelectedEntryIndices();
                if (sel.empty()) return;
                if (MessageBoxW(m_hwnd, (L"確定要從壓縮檔刪除所選的 " + std::to_wstring(sel.size()) + L" 個項目嗎？").c_str(),
                    L"確認刪除", MB_YESNO | MB_ICONWARNING) != IDYES)
                    return;

                std::vector<std::wstring> paths;
                for (size_t idx : sel) paths.push_back(m_entries[idx].fullPath);
                const std::wstring listFile = WriteListFileUtf8(paths);
                std::wstring args = L"d -y -bsp1 -sccUTF-8 ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" -scsUTF-8 -i@\"").append(listFile).append(L"\" -- \"").append(m_currentArchive).push_back(L'"');
                RunSevenZipWithProgress(m_hwnd, L"刪除項目", GetFileName(m_currentArchive), m_info.cliPath, args, GetParentDir(m_currentArchive), false);
                DeleteFileW(listFile.c_str());
                StartLoadArchive(m_currentArchive, false);
            }

            void AddDroppedFilesToArchive(const std::vector<std::wstring>& files)
            {
                if (files.empty()) return;
                if (files.size() == 1 && FileExistsW(files[0]))
                {
                    const std::wstring ext = GetExtensionLower(files[0]);
                    if (ext == L".zip" || ext == L".7z" || ext == L".rar" || ext == L".tar" ||
                        ext == L".gz" || ext == L".xz" || ext == L".bz2" || ext == L".iso" || ext == L".001")
                    {
                        StartLoadArchive(files[0], true);
                        return;
                    }
                }

                if (m_currentArchive.empty())
                {
                    const std::wstring created = ShowCreateArchiveDialog(m_hwnd, m_info, files);
                    if (!created.empty() && FileExistsW(created))
                        StartLoadArchive(created, true);
                    return;
                }

                const std::wstring listFile = WriteListFileUtf8(files);
                std::wstring args = L"a -y -bsp1 -sccUTF-8 -mmt=on ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" -scsUTF-8 -i@\"").append(listFile).append(L"\" -- \"").append(m_currentArchive).push_back(L'"');
                RunSevenZipWithProgress(m_hwnd, L"加入檔案", GetFileName(m_currentArchive), m_info.cliPath, args, GetParentDir(m_currentArchive), false);
                DeleteFileW(listFile.c_str());
                StartLoadArchive(m_currentArchive, false);
            }

            void StartUpdateCheck(bool manual)
            {
                const std::wstring cli = m_info.cliPath;
                HWND hwnd = m_hwnd;
                SYSTEMTIME st{};
                GetLocalTime(&st);
                wchar_t todayBuf[16]{};
                swprintf_s(todayBuf, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
                const std::wstring today = todayBuf;

                if (!manual && m_settings.lastSevenZipUpdateCheckDate == today)
                    return;

                std::thread([=]() {
                    auto* p = new UpdateCheckPayload();
                    p->manual = manual;
                    auto inst = UpdateChecker::GetInstalledSevenZipVersion(cli);
                    auto latest = UpdateChecker::FetchLatestOfficialVersion(5000);
                    if (inst.has_value() && latest.has_value())
                    {
                        p->networkOk = true;
                        p->installed = *inst;
                        p->latest = *latest;
                    }
                    PostMessageW(hwnd, kMsgUpdateCheckDone, 0, reinterpret_cast<LPARAM>(p));
                }).detach();
            }

            void SwitchTheme(const std::wstring& mode)
            {
                m_settings.themeMode = mode;
                m_settings.Save();
                if (MessageBoxW(m_hwnd, L"介面主題設定已儲存，是否立即重新啟動 Smart7zLauncher 以套用？",
                    L"切換介面主題", MB_YESNO | MB_ICONINFORMATION) == IDYES)
                {
                    wchar_t exeBuf[MAX_PATH * 2]{};
                    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH * 2);
                    const std::wstring args = m_currentArchive.empty() ? L"" : (L"--view \"" + m_currentArchive + L"\"");
                    ShellExecuteW(nullptr, L"open", exeBuf, args.c_str(), nullptr, SW_SHOWNORMAL);
                    DestroyWindow(m_hwnd);
                }
            }

            bool HandleGlobalKeyDown(WPARAM vk)
            {
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && vk == 'O') { PromptOpenArchive(); return true; }
                if (ctrl && vk == 'N')
                {
                    const std::wstring c = ShowCreateArchiveDialog(m_hwnd, m_info, {});
                    if (!c.empty() && FileExistsW(c)) StartLoadArchive(c, true);
                    return true;
                }
                if (ctrl && vk == 'P')
                {
                    m_previewVisible = !m_previewVisible;
                    LayoutAll();
                    if (m_previewVisible) UpdatePreviewForSelection();
                    return true;
                }
                if (vk == VK_DELETE && GetFocus() == m_hList)
                {
                    DeleteSelectedEntries();
                    return true;
                }
                if (vk == VK_BACK && GetFocus() != m_hTxtSearch)
                {
                    if (!m_currentFolder.empty())
                    {
                        m_currentFolder = GetParentDir(m_currentFolder);
                        PopulateList();
                    }
                    return true;
                }
                return false;
            }

            LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam)
            {
                const auto& t = GetTheme();

                switch (msg)
                {
                case WM_SIZE:
                    LayoutAll();
                    return 0;

                case WM_DPICHANGED:
                {
                    const UINT newDpi = LOWORD(wParam);
                    if (newDpi >= 72 && newDpi <= 480)
                    {
                        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
                        ApplyDpiScale(std::clamp(newDpi / 96.0f, 1.0f, 3.0f), suggested);
                    }
                    return 0;
                }

                case WM_DROPFILES:
                {
                    HDROP hDrop = reinterpret_cast<HDROP>(wParam);
                    const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                    std::vector<std::wstring> files;
                    for (UINT i = 0; i < count; ++i)
                    {
                        wchar_t buf[MAX_PATH * 2]{};
                        if (DragQueryFileW(hDrop, i, buf, MAX_PATH * 2) > 0)
                            files.emplace_back(buf);
                    }
                    DragFinish(hDrop);
                    AddDroppedFilesToArchive(files);
                    return 0;
                }

                case WM_CTLCOLOREDIT:
                case WM_CTLCOLORSTATIC:
                    SetBkColor(reinterpret_cast<HDC>(wParam), t.surface);
                    SetTextColor(reinterpret_cast<HDC>(wParam), t.textPrimary);
                    return reinterpret_cast<LRESULT>(t.hBrSurface);

                case WM_DRAWITEM:
                {
                    auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                    DrawFlatButton(dis, dis->CtlID == kIdBtnSmartExtract);
                    return TRUE;
                }

                case WM_NOTIFY:
                {
                    auto* hdr = reinterpret_cast<NMHDR*>(lParam);
                    if (hdr->idFrom == kIdTreeView && hdr->code == TVN_SELCHANGEDW && !m_suppressTree)
                    {
                        auto* tv = reinterpret_cast<NMTREEVIEWW*>(lParam);
                        auto it = m_treePaths.find(tv->itemNew.hItem);
                        if (it != m_treePaths.end())
                        {
                            m_currentFolder = it->second;
                            PopulateList();
                        }
                    }
                    else if (hdr->idFrom == kIdListView)
                    {
                        if (hdr->code == LVN_ITEMCHANGED)
                        {
                            auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                            if ((nmlv->uChanged & LVIF_STATE) && ((nmlv->uNewState ^ nmlv->uOldState) & LVIS_SELECTED))
                            {
                                UpdateStatusBar();
                                UpdatePreviewForSelection();
                            }
                        }
                        else if (hdr->code == NM_DBLCLK)
                        {
                            ActivateSelectedItem();
                        }
                        else if (hdr->code == LVN_COLUMNCLICK)
                        {
                            auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                            if (m_sortCol == nmlv->iSubItem) m_sortAsc = !m_sortAsc;
                            else { m_sortCol = nmlv->iSubItem; m_sortAsc = true; }
                            PopulateList();
                        }
                        else if (hdr->code == NM_RCLICK)
                        {
                            POINT pt{};
                            GetCursorPos(&pt);
                            HMENU hMenu = CreatePopupMenu();
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxOpen, L"開啟預覽 / 外部開啟");
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxExtractSel, L"解壓選取項目至...");
                            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxDelete, L"從壓縮檔刪除 (Delete)");
                            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxSelectAll, L"全選");
                            TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                            DestroyMenu(hMenu);
                        }
                    }
                    return 0;
                }

                case WM_COMMAND:
                {
                    const int id = LOWORD(wParam);
                    const int code = HIWORD(wParam);
                    if (id == kIdTxtSearch && code == EN_CHANGE)
                    {
                        PopulateList();
                        return 0;
                    }
                    switch (id)
                    {
                    case kIdBtnOpen: PromptOpenArchive(); break;
                    case kIdBtnCompress:
                    case kMenuOptCreate:
                    {
                        const std::wstring c = ShowCreateArchiveDialog(m_hwnd, m_info, {});
                        if (!c.empty() && FileExistsW(c)) StartLoadArchive(c, true);
                        break;
                    }
                    case kIdBtnSmartExtract:
                    case kMenuExtractSmart:
                        if (!m_currentArchive.empty())
                            SmartExtract(m_info, m_currentArchive, m_activeMcpArg, false, m_currentPassword, m_hwnd);
                        break;
                    case kMenuExtractHere:
                        if (!m_currentArchive.empty())
                            ExtractToPath(GetParentDir(m_currentArchive), false);
                        break;
                    case kMenuExtractNamed:
                        if (!m_currentArchive.empty())
                        {
                            const std::wstring dir = SevenZipEngine::GetUniqueDirectoryPath(GetParentDir(m_currentArchive), SevenZipEngine::GetArchiveBaseName(m_currentArchive));
                            ExtractToPath(dir, false);
                        }
                        break;
                    case kMenuExtractAllTo:
                    {
                        const std::wstring dir = PickExtractFolder(m_hwnd, L"選擇解壓目標資料夾");
                        if (!dir.empty()) ExtractToPath(dir, false);
                        break;
                    }
                    case kMenuExtractSelTo:
                    case kMenuCtxExtractSel:
                    {
                        const std::wstring dir = PickExtractFolder(m_hwnd, L"選擇選取項目的解壓目標資料夾");
                        if (!dir.empty()) ExtractToPath(dir, true);
                        break;
                    }
                    case kMenuTestArchive: TestCurrentArchive(); break;
                    case kIdBtnExtractMenu: ShowExtractPopupMenu(); break;
                    case kIdBtnEncodingMenu: ShowEncodingPopupMenu(); break;
                    case kIdBtnOptionsMenu: ShowOptionsPopupMenu(); break;
                    case kIdBtnUp:
                        if (!m_currentFolder.empty()) { m_currentFolder = GetParentDir(m_currentFolder); PopulateList(); }
                        break;
                    case kMenuOptPassword: PromptAndSetPassword(false); break;
                    case kMenuOptPwdMgr: ShowPasswordManagerDialog(m_hwnd); break;
                    case kMenuOptComment:
                        if (!m_currentArchive.empty())
                            ShowTextViewerDialog(m_hwnd, L"壓縮檔註解 - " + GetFileName(m_currentArchive), L"（請透過 7-Zip 查看詳細註解）");
                        break;
                    case kMenuOptThemeAuto: SwitchTheme(L"Auto"); break;
                    case kMenuOptThemeLight: SwitchTheme(L"Light"); break;
                    case kMenuOptThemeDark: SwitchTheme(L"Dark"); break;
                    case kMenuOptTogglePreview:
                        m_previewVisible = !m_previewVisible;
                        LayoutAll();
                        if (m_previewVisible) UpdatePreviewForSelection();
                        break;
                    case kMenuOptOpenAfter:
                        m_settings.openFolderAfterExtract = !m_settings.openFolderAfterExtract;
                        m_settings.Save();
                        break;
                    case kMenuOptAssoc: ShowFileAssociationDialog(m_hwnd); break;
                    case kMenuOptCheckUpdate: StartUpdateCheck(true); break;
                    case kMenuCtxOpen: ActivateSelectedItem(); break;
                    case kMenuCtxDelete: DeleteSelectedEntries(); break;
                    case kMenuCtxSelectAll:
                        ListView_SetItemState(m_hList, -1, LVIS_SELECTED, LVIS_SELECTED);
                        break;
                    default:
                        if (id >= kMenuEncBase && id < kMenuEncBase + 6)
                        {
                            m_selectedEncodingIdx = id - kMenuEncBase;
                            SetWindowTextW(m_hBtnEncoding, (std::wstring(kEncodings[m_selectedEncodingIdx].shortLabel) + L" ▾").c_str());
                            if (!m_currentArchive.empty())
                                StartLoadArchive(m_currentArchive, false);
                        }
                        break;
                    }
                    return 0;
                }

                case kMsgArchiveLoaded:
                    OnArchiveLoaded(reinterpret_cast<ArchiveLoadedPayload*>(lParam));
                    return 0;

                case kMsgUpdateCheckDone:
                {
                    auto* p = reinterpret_cast<UpdateCheckPayload*>(lParam);
                    if (!p) return 0;
                    if (!p->networkOk)
                    {
                        if (p->manual)
                            MessageBoxW(m_hwnd, L"無法連線至 7-Zip 官方網站確認版本，請檢查網路連線或稍後再試。", L"檢查 7-Zip 更新", MB_OK | MB_ICONINFORMATION);
                    }
                    else
                    {
                        SYSTEMTIME st{};
                        GetLocalTime(&st);
                        wchar_t todayBuf[16]{};
                        swprintf_s(todayBuf, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
                        m_settings.lastSevenZipUpdateCheckDate = todayBuf;
                        m_settings.Save();

                        if (p->latest > p->installed)
                        {
                            const std::wstring latestStr = p->latest.Format();
                            if (p->manual || !EqualsIgnoreCase(m_settings.ignoredSevenZipVersion, latestStr))
                            {
                                ShowUpdateAvailableDialog(m_hwnd, p->installed.Format(), latestStr, p->installed.major < 21);
                            }
                        }
                        else if (p->manual)
                        {
                            MessageBoxW(m_hwnd, (L"目前已安裝最新版本的 7-Zip（" + p->installed.Format() + L"），無需更新。").c_str(),
                                L"檢查 7-Zip 更新", MB_OK | MB_ICONINFORMATION);
                        }
                    }
                    delete p;
                    return 0;
                }

                case WM_CLOSE:
                {
                    WINDOWPLACEMENT wp{};
                    wp.length = sizeof(wp);
                    if (GetWindowPlacement(m_hwnd, &wp))
                    {
                        m_settings.windowMaximized = (wp.showCmd == SW_SHOWMAXIMIZED);
                        const float inv = m_dpi > 0.1f ? (1.0f / m_dpi) : 1.0f;
                        const int lw = static_cast<int>((wp.rcNormalPosition.right - wp.rcNormalPosition.left) * inv);
                        const int lh = static_cast<int>((wp.rcNormalPosition.bottom - wp.rcNormalPosition.top) * inv);
                        if (lw >= 680 && lh >= 420)
                        {
                            m_settings.windowWidth = lw;
                            m_settings.windowHeight = lh;
                        }
                    }
                    m_settings.previewVisible = m_previewVisible;
                    m_settings.Save();
                    m_preview.Destroy();
                    DestroyWindow(m_hwnd);
                    return 0;
                }

                case WM_DESTROY:
                    PostQuitMessage(0);
                    return 0;
                }

                return DefWindowProcW(m_hwnd, msg, wParam, lParam);
            }

            SevenZipInfo m_info;
            std::wstring m_initialArchive;
            UiSettings m_settings;
            std::wstring m_previewTempRoot;

            HWND m_hwnd = nullptr;
            HWND m_hBtnOpen = nullptr;
            HWND m_hBtnCompress = nullptr;
            HWND m_hBtnSmartExtract = nullptr;
            HWND m_hBtnExtractMenu = nullptr;
            HWND m_hBtnEncoding = nullptr;
            HWND m_hBtnOptions = nullptr;
            HWND m_hBtnUp = nullptr;
            HWND m_hTxtPath = nullptr;
            HWND m_hTxtSearch = nullptr;
            HWND m_hTree = nullptr;
            HWND m_hList = nullptr;
            HWND m_hStatus = nullptr;
            HIMAGELIST m_sysImageList = nullptr;
            PreviewPane m_preview;

            HFONT m_hFontBody = nullptr;
            HFONT m_hFontBold = nullptr;
            HFONT m_hFontSmall = nullptr;

            float m_dpi = 1.0f;
            bool m_previewVisible = true;
            bool m_suppressTree = false;
            int m_selectedEncodingIdx = 0;
            int m_sortCol = 0;
            bool m_sortAsc = true;

            std::atomic<uint64_t> m_loadGen{ 0 };
            std::wstring m_currentArchive;
            std::wstring m_currentFolder;
            std::wstring m_currentPassword;
            std::wstring m_activeMcpArg;

            std::vector<ArchiveEntry> m_entries;
            std::unordered_map<std::wstring, std::vector<size_t>> m_entriesByParent;
            std::vector<size_t> m_visibleIndices;
            std::unordered_map<HTREEITEM, std::wstring> m_treePaths;
        };
    }

    int RunArchiveViewerWindow(const SevenZipInfo& info, const std::wstring& initialArchivePath)
    {
        ArchiveViewerApp app(info, initialArchivePath);
        return app.Run();
    }
}
