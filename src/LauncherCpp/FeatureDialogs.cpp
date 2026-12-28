#include "FeatureDialogs.h"

#include "../CoreCpp/FileAssoc.h"
#include "../CoreCpp/PasswordStore.h"
#include "../CoreCpp/SevenZipEngine.h"
#include "../CoreCpp/UiSettings.h"
#include "ProgressDialog.h"
#include "Win32Theme.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <algorithm>
#include <filesystem>

#pragma comment(lib, "comdlg32.lib")

namespace fs = std::filesystem;

namespace smart7z::ui
{
    namespace
    {
        constexpr const wchar_t* kChkProp = L"S7Z_CHK";

        bool GetChkState(HWND h) { return h && GetPropW(h, kChkProp) != nullptr; }
        void SetChkState(HWND h, bool checked)
        {
            if (!h) return;
            if (checked) SetPropW(h, kChkProp, reinterpret_cast<HANDLE>(1));
            else RemovePropW(h, kChkProp);
            InvalidateRect(h, nullptr, FALSE);
        }
        bool ToggleChkState(HWND h)
        {
            bool next = !GetChkState(h);
            SetChkState(h, next);
            return next;
        }

        std::wstring WriteTempListFile(const std::vector<std::wstring>& paths)
        {
            wchar_t tempDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tempDir);
            wchar_t tempFile[MAX_PATH]{};
            GetTempFileNameW(tempDir, L"s7c", 0, tempFile);

            std::string utf8;
            for (const auto& p : paths)
            {
                utf8.append(WideToUtf8(TrimTrailingSlashes(p)));
                utf8.append("\r\n");
            }
            HANDLE h = CreateFileW(tempFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD written = 0;
                if (!utf8.empty())
                    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
                CloseHandle(h);
            }
            return tempFile;
        }

        std::wstring GetEditText(HWND hEdit)
        {
            if (!hEdit) return {};
            const int len = GetWindowTextLengthW(hEdit);
            if (len <= 0) return {};
            std::wstring s(static_cast<size_t>(len + 1), L'\0');
            GetWindowTextW(hEdit, s.data(), len + 1);
            s.resize(static_cast<size_t>(len));
            return s;
        }

        std::wstring PickFolderModern(HWND owner, const wchar_t* title)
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

        void DrawFrameAround(HDC hdc, HWND hwnd, HWND hChild, COLORREF fill, COLORREF border, int padX = 1, int padY = 1)
        {
            if (!hChild || !IsWindowVisible(hChild)) return;
            RECT rc{};
            GetWindowRect(hChild, &rc);
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<LPPOINT>(&rc), 2);
            InflateRect(&rc, padX, padY);
            DrawFlatBorderFrame(hdc, rc, fill, border);
        }

        // ==================== Create Archive Dialog ====================
        struct CreateState
        {
            const SevenZipInfo* info = nullptr;
            UiSettings settings{};
            std::vector<std::wstring> sources;
            std::wstring createdPath;
            bool closed = false;
            bool showPwd = false;
            float dpi = 1.0f;
            RECT encCardRc{};
            RECT tarBannerRc{};
            RECT footerRc{};

            HWND hLst = nullptr;
            HWND hTxtOut = nullptr;
            HWND hCmbFmt = nullptr;
            HWND hCmbLvl = nullptr;
            HWND hCmbVol = nullptr;
            HWND hLblEncTitle = nullptr;
            HWND hLblPwd = nullptr;
            HWND hTxtPwd = nullptr;
            HWND hBtnTogglePwd = nullptr;
            HWND hLblConfirm = nullptr;
            HWND hTxtConfirm = nullptr;
            HWND hLblZipEnc = nullptr;
            HWND hCmbZipEnc = nullptr;
            HWND hChkEncNames = nullptr;
            HWND hLblTarNotice = nullptr;
            HWND hChkSeparate = nullptr;
            HWND hChkRecycle = nullptr;

            HFONT hFontBody = nullptr;
            HFONT hFontBold = nullptr;
            HFONT hFontSmall = nullptr;
        };

        const wchar_t* const kFormats[] = { L".zip", L".7z", L".tar.gz", L".tar.xz" };
        const int kLevels[] = { 0, 1, 5, 9 };
        const wchar_t* const kVolumes[] = { L"", L"-v10m", L"-v100m", L"-v700m", L"-v4092m" };

        void UpdateCreateEncryptionUi(HWND hwnd, CreateState* st)
        {
            const int fmtIdx = static_cast<int>(SendMessageW(st->hCmbFmt, CB_GETCURSEL, 0, 0));
            const bool isZip = (fmtIdx == 0);
            const bool is7z = (fmtIdx == 1);
            const bool supportsPwd = isZip || is7z;

            EnableWindow(st->hTxtPwd, supportsPwd);
            EnableWindow(st->hBtnTogglePwd, supportsPwd);
            EnableWindow(st->hTxtConfirm, supportsPwd);
            EnableWindow(st->hLblConfirm, supportsPwd);
            ShowWindow(st->hLblZipEnc, isZip ? SW_SHOW : SW_HIDE);
            ShowWindow(st->hCmbZipEnc, isZip ? SW_SHOW : SW_HIDE);
            ShowWindow(st->hChkEncNames, is7z ? SW_SHOW : SW_HIDE);
            ShowWindow(st->hLblTarNotice, supportsPwd ? SW_HIDE : SW_SHOW);
            InvalidateRect(hwnd, &st->encCardRc, FALSE);
        }

        void AddCreateSources(CreateState* st, const std::vector<std::wstring>& paths)
        {
            for (const auto& p : paths)
            {
                if (!FileExistsW(p) && !DirectoryExistsW(p)) continue;
                bool exists = false;
                for (const auto& s : st->sources)
                    if (EqualsIgnoreCase(s, p)) { exists = true; break; }
                if (!exists)
                {
                    st->sources.push_back(p);
                    SendMessageW(st->hLst, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.c_str()));
                }
            }

            EnableWindow(st->hChkSeparate, st->sources.size() >= 2);
            if (st->sources.size() < 2) SetChkState(st->hChkSeparate, false);

            if (GetEditText(st->hTxtOut).empty() && !st->sources.empty())
            {
                const std::wstring first = TrimTrailingSlashes(st->sources[0]);
                const std::wstring dir = GetParentDir(first);
                std::wstring stem = st->sources.size() == 1
                    ? (DirectoryExistsW(first) ? GetFileName(first) : SevenZipEngine::GetArchiveBaseName(first))
                    : GetFileName(dir);
                if (stem.empty()) stem = L"Archive";
                const int fmtIdx = std::max(0, static_cast<int>(SendMessageW(st->hCmbFmt, CB_GETCURSEL, 0, 0)));
                SetWindowTextW(st->hTxtOut, SevenZipEngine::GetUniqueArchivePath(dir, stem, kFormats[fmtIdx]).c_str());
            }
        }

        bool RunSingleCompression(HWND owner, const SevenZipInfo& info, const CompressOptions& opts)
        {
            const std::wstring parentDir = GetParentDir(opts.outputPath);
            if (EqualsIgnoreCase(opts.format, L".tar.gz") || EqualsIgnoreCase(opts.format, L".tar.xz"))
            {
                wchar_t tempDir[MAX_PATH]{};
                GetTempPathW(MAX_PATH, tempDir);
                const std::wstring tempTar = std::wstring(tempDir) + L"Smart7z_" + std::to_wstring(GetTickCount64()) + L".tar";
                const std::wstring listFile = WriteTempListFile(opts.sourcePaths);

                CompressOptions tarOpts;
                tarOpts.format = L".tar";
                tarOpts.compressionLevel = 0;
                tarOpts.outputPath = tempTar;
                const auto r1 = RunSevenZipWithProgress(owner, L"建立壓縮檔 (1/2)", GetFileName(opts.outputPath),
                    info.cliPath, SevenZipEngine::BuildCompressArgs(tarOpts, listFile), parentDir, false);
                DeleteFileW(listFile.c_str());
                if (r1.exitCode != 0 || r1.wasCancelled)
                {
                    DeleteFileW(tempTar.c_str());
                    return false;
                }

                const std::wstring listFile2 = WriteTempListFile({ tempTar });
                CompressOptions outerOpts;
                outerOpts.format = EqualsIgnoreCase(opts.format, L".tar.xz") ? L".xz" : L".gz";
                outerOpts.compressionLevel = opts.compressionLevel;
                outerOpts.outputPath = opts.outputPath;
                const auto r2 = RunSevenZipWithProgress(owner, L"建立壓縮檔 (2/2)", GetFileName(opts.outputPath),
                    info.cliPath, SevenZipEngine::BuildCompressArgs(outerOpts, listFile2), parentDir, false);
                DeleteFileW(listFile2.c_str());
                DeleteFileW(tempTar.c_str());
                return r2.exitCode == 0 && !r2.wasCancelled;
            }

            const std::wstring listFile = WriteTempListFile(opts.sourcePaths);
            const auto r = RunSevenZipWithProgress(owner, L"建立壓縮檔", GetFileName(opts.outputPath),
                info.cliPath, SevenZipEngine::BuildCompressArgs(opts, listFile), parentDir, false);
            DeleteFileW(listFile.c_str());
            if (r.exitCode != 0 || r.wasCancelled)
            {
                if (!r.wasCancelled && !r.stderrUtf8.empty())
                    MessageBoxW(owner, Utf8ToWide(r.stderrUtf8).c_str(), L"壓縮失敗", MB_OK | MB_ICONERROR);
                return false;
            }
            return true;
        }

        void ExecuteCreateArchive(HWND hwnd, CreateState* st)
        {
            if (st->sources.empty())
            {
                MessageBoxW(hwnd, L"請先加入至少一個檔案或資料夾。", L"提示", MB_OK | MB_ICONINFORMATION);
                return;
            }
            const std::wstring outPath = GetEditText(st->hTxtOut);
            if (outPath.empty())
            {
                MessageBoxW(hwnd, L"請指定輸出壓縮檔路徑。", L"提示", MB_OK | MB_ICONINFORMATION);
                return;
            }

            const int fmtIdx = std::clamp(static_cast<int>(SendMessageW(st->hCmbFmt, CB_GETCURSEL, 0, 0)), 0, 3);
            const int lvlIdx = std::clamp(static_cast<int>(SendMessageW(st->hCmbLvl, CB_GETCURSEL, 0, 0)), 0, 3);
            const int volIdx = std::clamp(static_cast<int>(SendMessageW(st->hCmbVol, CB_GETCURSEL, 0, 0)), 0, 4);
            const int zipEncIdx = std::max(0, static_cast<int>(SendMessageW(st->hCmbZipEnc, CB_GETCURSEL, 0, 0)));
            const bool encNames = GetChkState(st->hChkEncNames);
            const bool separate = GetChkState(st->hChkSeparate);
            const bool recycle = GetChkState(st->hChkRecycle);

            const std::wstring pwd = (fmtIdx == 0 || fmtIdx == 1) ? GetEditText(st->hTxtPwd) : L"";
            if (!pwd.empty() && !st->showPwd && pwd != GetEditText(st->hTxtConfirm))
            {
                MessageBoxW(hwnd, L"兩次輸入的密碼不一致。", L"提示", MB_OK | MB_ICONWARNING);
                return;
            }

            st->settings.lastCompressFormat = kFormats[fmtIdx];
            st->settings.lastCompressLevel = lvlIdx;
            st->settings.lastZipEncryption = zipEncIdx == 1 ? L"ZipCrypto" : L"AES256";
            st->settings.lastEncrypt7zNames = encNames;
            st->settings.lastSplitVolumeIndex = volIdx;
            st->settings.Save();

            if (separate && st->sources.size() >= 2)
            {
                std::wstring lastOut;
                bool allOk = true;
                for (const auto& src : st->sources)
                {
                    const std::wstring clean = TrimTrailingSlashes(src);
                    const std::wstring dir = GetParentDir(clean);
                    const std::wstring stem = DirectoryExistsW(clean) ? GetFileName(clean) : SevenZipEngine::GetArchiveBaseName(clean);
                    CompressOptions opts;
                    opts.sourcePaths = { src };
                    opts.outputPath = SevenZipEngine::GetUniqueArchivePath(dir, stem, kFormats[fmtIdx]);
                    opts.format = kFormats[fmtIdx];
                    opts.compressionLevel = kLevels[lvlIdx];
                    opts.password = pwd;
                    opts.zipEncryptionMethod = zipEncIdx == 1 ? L"ZipCrypto" : L"AES256";
                    opts.encrypt7zFileNames = encNames;
                    opts.splitVolumeArg = kVolumes[volIdx];
                    if (RunSingleCompression(hwnd, *st->info, opts)) lastOut = opts.outputPath;
                    else allOk = false;
                }
                if (allOk && recycle) SevenZipEngine::MoveFilesToRecycleBin(st->sources);
                st->createdPath = lastOut;
            }
            else
            {
                CompressOptions opts;
                opts.sourcePaths = st->sources;
                opts.outputPath = outPath;
                opts.format = kFormats[fmtIdx];
                opts.compressionLevel = kLevels[lvlIdx];
                opts.password = pwd;
                opts.zipEncryptionMethod = zipEncIdx == 1 ? L"ZipCrypto" : L"AES256";
                opts.encrypt7zFileNames = encNames;
                opts.splitVolumeArg = kVolumes[volIdx];
                if (!RunSingleCompression(hwnd, *st->info, opts)) return;
                if (recycle) SevenZipEngine::MoveFilesToRecycleBin(st->sources);
                st->createdPath = outPath;
            }

            st->closed = true;
            DestroyWindow(hwnd);
        }

        LRESULT CALLBACK CreateDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            auto* st = reinterpret_cast<CreateState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            const auto& t = GetTheme();

            switch (msg)
            {
            case WM_CREATE:
                st = reinterpret_cast<CreateState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
                ApplyModernTitleBar(hwnd);
                DragAcceptFiles(hwnd, TRUE);
                return 0;

            case WM_DROPFILES:
                if (st)
                {
                    HDROP hDrop = reinterpret_cast<HDROP>(wParam);
                    const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                    std::vector<std::wstring> files;
                    for (UINT i = 0; i < count; ++i)
                    {
                        wchar_t buf[MAX_PATH * 2]{};
                        if (DragQueryFileW(hDrop, i, buf, MAX_PATH * 2) > 0) files.emplace_back(buf);
                    }
                    DragFinish(hDrop);
                    AddCreateSources(st, files);
                }
                return 0;

            case WM_ERASEBKGND:
                return 1;

            case WM_PAINT:
                if (st)
                {
                    PAINTSTRUCT ps{};
                    HDC targetHdc = BeginPaint(hwnd, &ps);
                    RECT cr{};
                    GetClientRect(hwnd, &cr);
                    {
                        DoubleBufferDC db(targetHdc, cr);
                        HDC hdc = db.Get();
                        FillRect(hdc, &cr, t.hBrSurface);

                        // Encryption card
                        DrawFlatBorderFrame(hdc, st->encCardRc, t.sidebarBg, t.border);
                        if (st->hLblTarNotice && IsWindowVisible(st->hLblTarNotice))
                            DrawFlatBorderFrame(hdc, st->tarBannerRc, t.warningBg, t.warningBorder);

                        // Flat 1px input borders
                        DrawFrameAround(hdc, hwnd, st->hLst, t.sidebarBg, t.border, 1, 1);
                        DrawFrameAround(hdc, hwnd, st->hTxtOut, t.surfaceAlt, t.border, ScalePx(4, st->dpi), ScalePx(3, st->dpi));
                        DrawFrameAround(hdc, hwnd, st->hTxtPwd, t.surface, t.border, ScalePx(4, st->dpi), ScalePx(3, st->dpi));
                        DrawFrameAround(hdc, hwnd, st->hTxtConfirm, t.surface, t.border, ScalePx(4, st->dpi), ScalePx(3, st->dpi));

                        // Footer bar
                        FillRect(hdc, &st->footerRc, t.hBrSurfaceAlt);
                        HPEN pen = CreatePen(PS_SOLID, 1, t.border);
                        HGDIOBJ oldPen = SelectObject(hdc, pen);
                        MoveToEx(hdc, 0, st->footerRc.top, nullptr);
                        LineTo(hdc, cr.right, st->footerRc.top);
                        SelectObject(hdc, oldPen);
                        DeleteObject(pen);
                    }
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                break;

            case WM_CTLCOLORSTATIC:
            {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND hCtrl = reinterpret_cast<HWND>(lParam);
                SetBkMode(hdc, TRANSPARENT);
                if (st && hCtrl == st->hLblTarNotice)
                {
                    SetTextColor(hdc, t.warningText);
                    return reinterpret_cast<LRESULT>(t.hBrWarningBg);
                }
                SetTextColor(hdc, t.textPrimary);
                if (st && (hCtrl == st->hLblEncTitle || hCtrl == st->hLblPwd || hCtrl == st->hLblConfirm || hCtrl == st->hLblZipEnc))
                    return reinterpret_cast<LRESULT>(t.hBrSidebar);
                return reinterpret_cast<LRESULT>(t.hBrSurface);
            }

            case WM_CTLCOLOREDIT:
                SetBkColor(reinterpret_cast<HDC>(wParam), (st && (reinterpret_cast<HWND>(lParam) == st->hTxtPwd || reinterpret_cast<HWND>(lParam) == st->hTxtConfirm)) ? t.surface : t.surfaceAlt);
                SetTextColor(reinterpret_cast<HDC>(wParam), t.textPrimary);
                return reinterpret_cast<LRESULT>((st && (reinterpret_cast<HWND>(lParam) == st->hTxtPwd || reinterpret_cast<HWND>(lParam) == st->hTxtConfirm)) ? t.hBrSurface : t.hBrSurfaceAlt);

            case WM_CTLCOLORLISTBOX:
                SetBkColor(reinterpret_cast<HDC>(wParam), t.sidebarBg);
                SetTextColor(reinterpret_cast<HDC>(wParam), t.textPrimary);
                return reinterpret_cast<LRESULT>(t.hBrSidebar);

            case WM_DRAWITEM:
            {
                auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                if (st && (dis->hwndItem == st->hChkEncNames || dis->hwndItem == st->hChkSeparate || dis->hwndItem == st->hChkRecycle))
                {
                    DrawFluentCheckbox(dis, GetChkState(dis->hwndItem), st->dpi);
                    return TRUE;
                }
                DrawFluentButton(dis, nullptr, dis->CtlID == IDOK, false, false, st ? st->dpi : 1.0f);
                return TRUE;
            }

            case WM_COMMAND:
                if (st)
                {
                    const int id = LOWORD(wParam);
                    const int code = HIWORD(wParam);
                    if (id == 207) { ToggleChkState(st->hChkEncNames); return 0; }
                    if (id == 208) { ToggleChkState(st->hChkSeparate); return 0; }
                    if (id == 209) { ToggleChkState(st->hChkRecycle); return 0; }
                    if (id == 201)
                    {
                        std::vector<wchar_t> buf(32768, L'\0');
                        OPENFILENAMEW ofn{};
                        ofn.lStructSize = sizeof(ofn);
                        ofn.hwndOwner = hwnd;
                        ofn.lpstrFilter = L"所有檔案\0*.*\0";
                        ofn.lpstrFile = buf.data();
                        ofn.nMaxFile = static_cast<DWORD>(buf.size());
                        ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST;
                        if (GetOpenFileNameW(&ofn))
                        {
                            std::vector<std::wstring> files;
                            const wchar_t* p = buf.data();
                            std::wstring dir(p); p += dir.size() + 1;
                            if (*p == L'\0') files.push_back(dir);
                            else { while (*p) { std::wstring n(p); files.push_back(dir + L"\\" + n); p += n.size() + 1; } }
                            AddCreateSources(st, files);
                        }
                    }
                    else if (id == 202)
                    {
                        std::wstring f = PickFolderModern(hwnd, L"選擇要壓縮的資料夾");
                        if (!f.empty()) AddCreateSources(st, { f });
                    }
                    else if (id == 203)
                    {
                        const int sel = static_cast<int>(SendMessageW(st->hLst, LB_GETCURSEL, 0, 0));
                        if (sel >= 0 && sel < static_cast<int>(st->sources.size()))
                        {
                            st->sources.erase(st->sources.begin() + sel);
                            SendMessageW(st->hLst, LB_DELETESTRING, static_cast<WPARAM>(sel), 0);
                            EnableWindow(st->hChkSeparate, st->sources.size() >= 2);
                        }
                    }
                    else if (id == 204)
                    {
                        wchar_t fileBuf[MAX_PATH * 2]{};
                        const std::wstring cur = GetEditText(st->hTxtOut);
                        if (!cur.empty()) wcscpy_s(fileBuf, cur.c_str());
                        OPENFILENAMEW ofn{};
                        ofn.lStructSize = sizeof(ofn);
                        ofn.hwndOwner = hwnd;
                        ofn.lpstrFilter = L"壓縮檔\0*.zip;*.7z;*.tar.gz;*.tar.xz\0所有檔案\0*.*\0";
                        ofn.lpstrFile = fileBuf;
                        ofn.nMaxFile = MAX_PATH * 2;
                        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
                        if (GetSaveFileNameW(&ofn)) SetWindowTextW(st->hTxtOut, fileBuf);
                    }
                    else if (id == 205 && code == CBN_SELCHANGE)
                    {
                        UpdateCreateEncryptionUi(hwnd, st);
                        const std::wstring cur = GetEditText(st->hTxtOut);
                        if (!cur.empty())
                        {
                            const int fmtIdx = std::clamp(static_cast<int>(SendMessageW(st->hCmbFmt, CB_GETCURSEL, 0, 0)), 0, 3);
                            SetWindowTextW(st->hTxtOut, (GetParentDir(cur) + L"\\" + SevenZipEngine::GetArchiveBaseName(cur) + kFormats[fmtIdx]).c_str());
                        }
                    }
                    else if (id == 206)
                    {
                        st->showPwd = !st->showPwd;
                        SendMessageW(st->hTxtPwd, EM_SETPASSWORDCHAR, st->showPwd ? 0 : L'●', 0);
                        InvalidateRect(st->hTxtPwd, nullptr, TRUE);
                        SetWindowTextW(st->hBtnTogglePwd, st->showPwd ? L"隱藏" : L"顯示");
                        ShowWindow(st->hLblConfirm, st->showPwd ? SW_HIDE : SW_SHOW);
                        ShowWindow(st->hTxtConfirm, st->showPwd ? SW_HIDE : SW_SHOW);
                        InvalidateRect(hwnd, &st->encCardRc, FALSE);
                    }
                    else if (id == IDOK) ExecuteCreateArchive(hwnd, st);
                    else if (id == IDCANCEL) { st->closed = true; DestroyWindow(hwnd); }
                }
                return 0;

            case WM_CLOSE:
                if (st) { st->closed = true; DestroyWindow(hwnd); }
                return 0;

            case WM_NCDESTROY:
                if (st)
                {
                    if (st->hFontBody) DeleteObject(st->hFontBody);
                    if (st->hFontBold) DeleteObject(st->hFontBold);
                    if (st->hFontSmall) DeleteObject(st->hFontSmall);
                }
                break;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        // ==================== Password Manager Dialog ====================
        struct PwdMgrState
        {
            std::vector<std::wstring> passwords;
            bool showPlain = false;
            bool closed = false;
            float dpi = 1.0f;
            RECT footerRc{};
            HWND hLst = nullptr;
            HWND hEdit = nullptr;
            HWND hBtnShow = nullptr;
            HFONT hFontBody = nullptr;
            HFONT hFontBold = nullptr;
        };

        void RefreshPwdList(PwdMgrState* st)
        {
            SendMessageW(st->hLst, LB_RESETCONTENT, 0, 0);
            for (const auto& pwd : st->passwords)
            {
                const std::wstring disp = st->showPlain ? pwd : std::wstring(std::min<size_t>(16, pwd.size()), L'●');
                SendMessageW(st->hLst, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(disp.c_str()));
            }
        }

        LRESULT CALLBACK PwdMgrProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            auto* st = reinterpret_cast<PwdMgrState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            const auto& t = GetTheme();

            switch (msg)
            {
            case WM_CREATE:
                st = reinterpret_cast<PwdMgrState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
                ApplyModernTitleBar(hwnd);
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                if (st)
                {
                    PAINTSTRUCT ps{};
                    HDC targetHdc = BeginPaint(hwnd, &ps);
                    RECT cr{};
                    GetClientRect(hwnd, &cr);
                    {
                        DoubleBufferDC db(targetHdc, cr);
                        HDC hdc = db.Get();
                        FillRect(hdc, &cr, t.hBrSurface);
                        DrawFrameAround(hdc, hwnd, st->hLst, t.sidebarBg, t.border, 1, 1);
                        DrawFrameAround(hdc, hwnd, st->hEdit, t.surfaceAlt, t.border, ScalePx(4, st->dpi), ScalePx(3, st->dpi));
                        FillRect(hdc, &st->footerRc, t.hBrSurfaceAlt);
                        HPEN pen = CreatePen(PS_SOLID, 1, t.border);
                        HGDIOBJ oldPen = SelectObject(hdc, pen);
                        MoveToEx(hdc, 0, st->footerRc.top, nullptr);
                        LineTo(hdc, cr.right, st->footerRc.top);
                        SelectObject(hdc, oldPen);
                        DeleteObject(pen);
                    }
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                break;
            case WM_CTLCOLORSTATIC:
                SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
                SetTextColor(reinterpret_cast<HDC>(wParam), t.textSecondary);
                return reinterpret_cast<LRESULT>(t.hBrSurface);
            case WM_CTLCOLOREDIT:
                SetBkColor(reinterpret_cast<HDC>(wParam), t.surfaceAlt);
                SetTextColor(reinterpret_cast<HDC>(wParam), t.textPrimary);
                return reinterpret_cast<LRESULT>(t.hBrSurfaceAlt);
            case WM_CTLCOLORLISTBOX:
                SetBkColor(reinterpret_cast<HDC>(wParam), t.sidebarBg);
                SetTextColor(reinterpret_cast<HDC>(wParam), t.textPrimary);
                return reinterpret_cast<LRESULT>(t.hBrSidebar);
            case WM_DRAWITEM:
                DrawFluentButton(reinterpret_cast<DRAWITEMSTRUCT*>(lParam), nullptr,
                    reinterpret_cast<DRAWITEMSTRUCT*>(lParam)->CtlID == IDOK, false, false, st ? st->dpi : 1.0f);
                return TRUE;
            case WM_COMMAND:
                if (st)
                {
                    const int id = LOWORD(wParam);
                    if (id == 301)
                    {
                        const std::wstring p = GetEditText(st->hEdit);
                        if (!p.empty() && std::find(st->passwords.begin(), st->passwords.end(), p) == st->passwords.end())
                            st->passwords.push_back(p);
                        SetWindowTextW(st->hEdit, L"");
                        RefreshPwdList(st);
                    }
                    else if (id == 302)
                    {
                        st->showPlain = !st->showPlain;
                        SendMessageW(st->hEdit, EM_SETPASSWORDCHAR, st->showPlain ? 0 : L'●', 0);
                        InvalidateRect(st->hEdit, nullptr, TRUE);
                        SetWindowTextW(st->hBtnShow, st->showPlain ? L"隱藏密碼" : L"顯示密碼");
                        RefreshPwdList(st);
                    }
                    else if (id == 303)
                    {
                        const int idx = static_cast<int>(SendMessageW(st->hLst, LB_GETCURSEL, 0, 0));
                        if (idx >= 0 && idx < static_cast<int>(st->passwords.size()))
                        {
                            st->passwords.erase(st->passwords.begin() + idx);
                            RefreshPwdList(st);
                        }
                    }
                    else if (id == IDOK)
                    {
                        const std::wstring pending = GetEditText(st->hEdit);
                        if (!pending.empty() && std::find(st->passwords.begin(), st->passwords.end(), pending) == st->passwords.end())
                            st->passwords.push_back(pending);
                        PasswordStore::SavePasswords(st->passwords);
                        st->closed = true;
                        DestroyWindow(hwnd);
                    }
                    else if (id == IDCANCEL) { st->closed = true; DestroyWindow(hwnd); }
                }
                return 0;
            case WM_CLOSE:
                if (st) { st->closed = true; DestroyWindow(hwnd); }
                return 0;
            case WM_NCDESTROY:
                if (st)
                {
                    if (st->hFontBody) DeleteObject(st->hFontBody);
                    if (st->hFontBold) DeleteObject(st->hFontBold);
                }
                break;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        // ==================== File Association Dialog ====================
        struct AssocState
        {
            std::vector<HWND> checkboxes;
            HWND hLblStatus = nullptr;
            HWND hLblWin11Title = nullptr;
            HWND hLblWin11 = nullptr;
            HWND hLblNote = nullptr;
            bool closed = false;
            bool win11Registered = false;
            float dpi = 1.0f;
            RECT extCardRc{};
            RECT noteBannerRc{};
            RECT win11CardRc{};
            RECT footerRc{};
            HFONT hFontBody = nullptr;
            HFONT hFontBold = nullptr;
            HFONT hFontSmall = nullptr;
        };

        LRESULT CALLBACK AssocDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            auto* st = reinterpret_cast<AssocState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            const auto& t = GetTheme();

            switch (msg)
            {
            case WM_CREATE:
                st = reinterpret_cast<AssocState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
                ApplyModernTitleBar(hwnd);
                return 0;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                if (st)
                {
                    PAINTSTRUCT ps{};
                    HDC targetHdc = BeginPaint(hwnd, &ps);
                    RECT cr{};
                    GetClientRect(hwnd, &cr);
                    {
                        DoubleBufferDC db(targetHdc, cr);
                        HDC hdc = db.Get();
                        FillRect(hdc, &cr, t.hBrSurface);

                        DrawFlatBorderFrame(hdc, st->extCardRc, t.sidebarBg, t.border);
                        DrawFlatBorderFrame(hdc, st->noteBannerRc, t.accentSoft, t.border);
                        DrawFlatBorderFrame(hdc, st->win11CardRc, t.sidebarBg, t.border);

                        FillRect(hdc, &st->footerRc, t.hBrSurfaceAlt);
                        HPEN pen = CreatePen(PS_SOLID, 1, t.border);
                        HGDIOBJ oldPen = SelectObject(hdc, pen);
                        MoveToEx(hdc, 0, st->footerRc.top, nullptr);
                        LineTo(hdc, cr.right, st->footerRc.top);
                        SelectObject(hdc, oldPen);
                        DeleteObject(pen);
                    }
                    EndPaint(hwnd, &ps);
                    return 0;
                }
                break;
            case WM_CTLCOLORSTATIC:
            {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND hCtrl = reinterpret_cast<HWND>(lParam);
                SetBkMode(hdc, TRANSPARENT);
                if (st && hCtrl == st->hLblStatus)
                {
                    SetTextColor(hdc, t.accent);
                    return reinterpret_cast<LRESULT>(t.hBrSurface);
                }
                if (st && hCtrl == st->hLblNote)
                {
                    SetTextColor(hdc, t.textSecondary);
                    return reinterpret_cast<LRESULT>(t.hBrAccentSoft);
                }
                if (st && hCtrl == st->hLblWin11Title)
                {
                    SetTextColor(hdc, t.textPrimary);
                    return reinterpret_cast<LRESULT>(t.hBrSidebar);
                }
                if (st && hCtrl == st->hLblWin11)
                {
                    SetTextColor(hdc, st->win11Registered ? t.successText : t.textSecondary);
                    return reinterpret_cast<LRESULT>(t.hBrSidebar);
                }
                SetTextColor(hdc, t.textPrimary);
                return reinterpret_cast<LRESULT>(t.hBrSurface);
            }
            case WM_DRAWITEM:
            {
                auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                if (dis->CtlID >= 500 && dis->CtlID < 520)
                {
                    DrawFluentCheckbox(dis, GetChkState(dis->hwndItem), st ? st->dpi : 1.0f);
                    return TRUE;
                }
                COLORREF customFg = (dis->CtlID == 403 || dis->CtlID == 405) ? t.dangerText : CLR_INVALID;
                DrawFluentButton(dis, nullptr, dis->CtlID == 401, false, false, st ? st->dpi : 1.0f, customFg);
                return TRUE;
            }
            case WM_COMMAND:
                if (st)
                {
                    const int id = LOWORD(wParam);
                    if (id >= 500 && id < 520)
                    {
                        ToggleChkState(reinterpret_cast<HWND>(lParam));
                        return 0;
                    }
                    if (id == 407) { for (HWND h : st->checkboxes) SetChkState(h, true); return 0; }
                    if (id == 408) { for (HWND h : st->checkboxes) SetChkState(h, false); return 0; }
                    if (id == 401)
                    {
                        std::vector<std::wstring> selected;
                        const auto& exts = FileAssoc::SupportedExtensions();
                        for (size_t i = 0; i < st->checkboxes.size() && i < exts.size(); ++i)
                            if (GetChkState(st->checkboxes[i])) selected.push_back(exts[i]);
                        wchar_t exeBuf[MAX_PATH * 2]{};
                        GetModuleFileNameW(nullptr, exeBuf, MAX_PATH * 2);
                        FileAssoc::RegisterAssociations(selected, exeBuf);
                        SetWindowTextW(st->hLblStatus, L"已套用並註冊所選副檔名（含專屬格式圖示）。");
                    }
                    else if (id == 402) FileAssoc::OpenWindowsDefaultAppsSettings();
                    else if (id == 403)
                    {
                        FileAssoc::UnregisterAll();
                        for (HWND hChk : st->checkboxes) SetChkState(hChk, false);
                        SetWindowTextW(st->hLblStatus, L"已移除所有副檔名關聯。");
                    }
                    else if (id == 404)
                    {
                        SetWindowTextW(st->hLblWin11, L"狀態：正在註冊 Windows 11 右鍵選單，請稍候...");
                        InvalidateRect(hwnd, &st->win11CardRc, FALSE);
                        UpdateWindow(hwnd);
                        FileAssoc::InstallWin11ContextMenuInteractive(hwnd);
                        st->win11Registered = FileAssoc::IsWin11ContextMenuRegistered();
                        SetWindowTextW(st->hLblWin11, st->win11Registered ? L"狀態：已註冊（Smart7z 原生右鍵選單）" : L"狀態：尚未註冊");
                        InvalidateRect(hwnd, &st->win11CardRc, FALSE);
                    }
                    else if (id == 405)
                    {
                        SetWindowTextW(st->hLblWin11, L"狀態：正在移除 Windows 11 右鍵選單，請稍候...");
                        InvalidateRect(hwnd, &st->win11CardRc, FALSE);
                        UpdateWindow(hwnd);
                        FileAssoc::UninstallWin11ContextMenuInteractive(hwnd);
                        st->win11Registered = FileAssoc::IsWin11ContextMenuRegistered();
                        SetWindowTextW(st->hLblWin11, st->win11Registered ? L"狀態：已註冊（Smart7z 原生右鍵選單）" : L"狀態：尚未註冊");
                        InvalidateRect(hwnd, &st->win11CardRc, FALSE);
                    }
                    else if (id == 406)
                    {
                        ShellExecuteW(nullptr, L"open", L"ms-settings:personalization", nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    else if (id == IDCANCEL) { st->closed = true; DestroyWindow(hwnd); }
                }
                return 0;
            case WM_CLOSE:
                if (st) { st->closed = true; DestroyWindow(hwnd); }
                return 0;
            case WM_NCDESTROY:
                if (st)
                {
                    if (st->hFontBody) DeleteObject(st->hFontBody);
                    if (st->hFontBold) DeleteObject(st->hFontBold);
                    if (st->hFontSmall) DeleteObject(st->hFontSmall);
                }
                break;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        // ==================== Simple Text Viewer Dialog ====================
        struct TextDlgState
        {
            bool closed = false;
            HWND hEdit = nullptr;
            HFONT hFont = nullptr;
        };

        LRESULT CALLBACK TextDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            auto* st = reinterpret_cast<TextDlgState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            const auto& t = GetTheme();
            switch (msg)
            {
            case WM_CREATE:
                st = reinterpret_cast<TextDlgState*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
                ApplyModernTitleBar(hwnd);
                return 0;
            case WM_SIZE:
                if (st && st->hEdit)
                {
                    RECT cr{};
                    GetClientRect(hwnd, &cr);
                    MoveWindow(st->hEdit, 12, 12, std::max(10, static_cast<int>(cr.right - 24)), std::max(10, static_cast<int>(cr.bottom - 24)), TRUE);
                }
                return 0;
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLOREDIT:
                SetBkColor(reinterpret_cast<HDC>(wParam), t.surfaceAlt);
                SetTextColor(reinterpret_cast<HDC>(wParam), t.textPrimary);
                return reinterpret_cast<LRESULT>(t.hBrSurfaceAlt);
            case WM_CLOSE:
                if (st) { st->closed = true; DestroyWindow(hwnd); }
                return 0;
            case WM_NCDESTROY:
                if (st && st->hFont) DeleteObject(st->hFont);
                break;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        template <typename TState>
        void RunSimpleModal(HWND hwnd, HWND owner, TState& st)
        {
            CenterWindowOnMonitor(hwnd, owner);
            if (owner) EnableWindow(owner, FALSE);
            ShowWindow(hwnd, SW_SHOW);
            UpdateWindow(hwnd);

            MSG msg{};
            while (!st.closed && IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0)
            {
                if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
                {
                    SendMessageW(hwnd, WM_CLOSE, 0, 0);
                    continue;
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

    std::wstring ShowCreateArchiveDialog(
        HWND owner,
        const SevenZipInfo& info,
        const std::vector<std::wstring>& initialSources)
    {
        const wchar_t* kCls = L"Smart7zCreateArchiveDlg";
        RegisterWindowClassOnce(kCls, CreateDlgProc, GetTheme().hBrSurface);

        CreateState st;
        st.info = &info;
        st.settings = UiSettings::Load();
        st.dpi = GetDpiScaleForWindow(owner);
        auto S = [dpi = st.dpi](int v) { return ScalePx(v, dpi); };

        const int cw = S(548), ch = S(590);
        const int footerH = S(58);
        st.footerRc = { 0, ch - footerH, cw, ch };
        RECT rc{ 0, 0, cw, ch };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(0, kCls, L"建立壓縮檔", style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd) return {};

        st.hFontBody = CreateUiFont(92, st.dpi, false);
        st.hFontBold = CreateUiFont(92, st.dpi, true);
        st.hFontSmall = CreateUiFont(84, st.dpi, false);
        const int pad = S(18);
        const int iw = cw - pad * 2;
        int y = S(16);

        auto mkLabel = [&](const wchar_t* txt, int x, int yy, int w, int h, HFONT f) -> HWND {
            HWND hl = CreateWindowExW(0, L"STATIC", txt, WS_CHILD | WS_VISIBLE, x, yy, w, h, hwnd, nullptr, nullptr, nullptr);
            SendMessageW(hl, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
            return hl;
        };
        auto mkBtn = [&](const wchar_t* txt, int id, int x, int yy, int w, int h, bool bold) -> HWND {
            HWND hb = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                x, yy, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
            SendMessageW(hb, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? st.hFontBold : st.hFontBody), TRUE);
            SubclassHoverButton(hb);
            return hb;
        };
        auto mkChk = [&](const wchar_t* txt, int id, int x, int yy, int w, int h, bool visible) -> HWND {
            HWND hc = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | (visible ? WS_VISIBLE : 0) | BS_OWNERDRAW,
                x, yy, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
            SendMessageW(hc, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
            return hc;
        };

        mkLabel(L"要壓縮的檔案或資料夾（支援拖曳加入）：", pad, y, iw, S(20), st.hFontBody);
        y += S(24);
        st.hLst = CreateWindowExW(0, L"LISTBOX", nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
            pad + 1, y + 1, iw - 2, S(98), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hLst, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        ApplyControlTheme(st.hLst);
        y += S(108);

        mkBtn(L"加入檔案...", 201, pad, y, S(96), S(28), false);
        mkBtn(L"加入資料夾...", 202, pad + S(104), y, S(106), S(28), false);
        mkBtn(L"移除選取", 203, pad + S(218), y, S(86), S(28), false);
        y += S(40);

        mkLabel(L"輸出壓縮檔路徑：", pad, y, iw, S(20), st.hFontBody);
        y += S(24);
        st.hTxtOut = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            pad + S(4), y + S(3), iw - S(94), S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hTxtOut, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        mkBtn(L"瀏覽...", 204, pad + iw - S(78), y, S(78), S(28), false);
        y += S(40);

        mkLabel(L"格式：", pad, y + S(4), S(48), S(20), st.hFontBody);
        st.hCmbFmt = CreateWindowExW(0, L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            pad + S(50), y, S(182), S(160), hwnd, reinterpret_cast<HMENU>(205), nullptr, nullptr);
        SendMessageW(st.hCmbFmt, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        ApplyControlTheme(st.hCmbFmt);
        for (const auto* f : kFormats) SendMessageW(st.hCmbFmt, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f));

        mkLabel(L"等級：", pad + S(256), y + S(4), S(48), S(20), st.hFontBody);
        st.hCmbLvl = CreateWindowExW(0, L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            pad + S(306), y, iw - S(306), S(160), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hCmbLvl, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        ApplyControlTheme(st.hCmbLvl);
        for (const wchar_t* l : { L"儲存 (最快)", L"快速", L"標準", L"極致壓縮" })
            SendMessageW(st.hCmbLvl, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l));
        y += S(36);

        mkLabel(L"分卷：", pad, y + S(4), S(48), S(20), st.hFontBody);
        st.hCmbVol = CreateWindowExW(0, L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            pad + S(50), y, S(182), S(160), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hCmbVol, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        ApplyControlTheme(st.hCmbVol);
        for (const wchar_t* v : { L"不分卷", L"10 MB", L"100 MB", L"700 MB (CD)", L"4092 MB (FAT32)" })
            SendMessageW(st.hCmbVol, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(v));
        y += S(42);

        // Encryption card
        const int cardTop = y;
        const int cardPad = S(14);
        const int cx = pad + cardPad;
        const int ciw = iw - cardPad * 2;
        y += cardPad;

        st.hLblEncTitle = mkLabel(L"加密與密碼（選填）", cx, y, ciw, S(20), st.hFontBold);
        y += S(28);

        st.hLblPwd = mkLabel(L"輸入密碼：", cx, y + S(4), S(74), S(20), st.hFontBody);
        st.hTxtPwd = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL,
            cx + S(80), y + S(3), ciw - S(156), S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hTxtPwd, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        st.hBtnTogglePwd = mkBtn(L"顯示", 206, cx + ciw - S(62), y, S(62), S(26), false);
        y += S(34);

        st.hLblConfirm = mkLabel(L"確認密碼：", cx, y + S(4), S(74), S(20), st.hFontBody);
        st.hTxtConfirm = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL,
            cx + S(80), y + S(3), ciw - S(156), S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hTxtConfirm, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        y += S(34);

        st.hLblZipEnc = mkLabel(L"加密方式：", cx, y + S(4), S(74), S(20), st.hFontBody);
        st.hCmbZipEnc = CreateWindowExW(0, L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
            cx + S(78), y, ciw - S(150), S(120), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hCmbZipEnc, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        ApplyControlTheme(st.hCmbZipEnc);
        SendMessageW(st.hCmbZipEnc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"AES-256 (推薦)"));
        SendMessageW(st.hCmbZipEnc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ZipCrypto (相容舊系統)"));

        st.hChkEncNames = mkChk(L"加密檔案名稱 (-mhe=on，隱藏內部檔名清單)", 207, cx, y, ciw, S(24), false);

        st.tarBannerRc = { cx, y, cx + ciw, y + S(28) };
        st.hLblTarNotice = mkLabel(L"tar.gz / tar.xz 格式不支援密碼加密，如需密碼請改選 .zip 或 .7z",
            cx + S(8), y + S(6), ciw - S(16), S(18), st.hFontSmall);
        ShowWindow(st.hLblTarNotice, SW_HIDE);

        y += S(32) + cardPad;
        st.encCardRc = { pad, cardTop, pad + iw, y };
        y += S(12);

        st.hChkSeparate = mkChk(L"每個項目各自壓縮成獨立壓縮檔", 208, pad, y, iw, S(24), true);
        EnableWindow(st.hChkSeparate, FALSE);
        y += S(28);
        st.hChkRecycle = mkChk(L"壓縮完成後將原檔移至資源回收筒", 209, pad, y, iw, S(24), true);

        const int fy = ch - footerH + (footerH - S(34)) / 2;
        mkBtn(L"取消", IDCANCEL, cw - pad - S(82), fy, S(82), S(34), false);
        mkBtn(L"開始壓縮", IDOK, cw - pad - S(82) - S(10) - S(108), fy, S(108), S(34), true);

        int fmtSel = 0;
        for (int i = 0; i < 4; ++i)
            if (EqualsIgnoreCase(st.settings.lastCompressFormat, kFormats[i])) fmtSel = i;
        SendMessageW(st.hCmbFmt, CB_SETCURSEL, fmtSel, 0);
        SendMessageW(st.hCmbLvl, CB_SETCURSEL, std::clamp(st.settings.lastCompressLevel, 0, 3), 0);
        SendMessageW(st.hCmbVol, CB_SETCURSEL, std::clamp(st.settings.lastSplitVolumeIndex, 0, 4), 0);
        SendMessageW(st.hCmbZipEnc, CB_SETCURSEL, EqualsIgnoreCase(st.settings.lastZipEncryption, L"ZipCrypto") ? 1 : 0, 0);
        SetChkState(st.hChkEncNames, st.settings.lastEncrypt7zNames);

        UpdateCreateEncryptionUi(hwnd, &st);
        if (!initialSources.empty()) AddCreateSources(&st, initialSources);

        RunSimpleModal(hwnd, owner, st);
        return st.createdPath;
    }

    void ShowPasswordManagerDialog(HWND owner)
    {
        const wchar_t* kCls = L"Smart7zPwdMgrDlg";
        RegisterWindowClassOnce(kCls, PwdMgrProc, GetTheme().hBrSurface);

        PwdMgrState st;
        st.passwords = PasswordStore::LoadPasswords();
        st.dpi = GetDpiScaleForWindow(owner);
        auto S = [dpi = st.dpi](int v) { return ScalePx(v, dpi); };

        const int cw = S(448), ch = S(344);
        const int footerH = S(58);
        st.footerRc = { 0, ch - footerH, cw, ch };
        RECT rc{ 0, 0, cw, ch };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(0, kCls, L"常用密碼管理", style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd) return;

        st.hFontBody = CreateUiFont(92, st.dpi, false);
        st.hFontBold = CreateUiFont(92, st.dpi, true);
        const int pad = S(18);
        const int iw = cw - pad * 2;

        HWND lbl = CreateWindowExW(0, L"STATIC", L"開啟或解壓加密檔時會自動依序嘗試下列密碼（Windows DPAPI 本機加密）：",
            WS_CHILD | WS_VISIBLE, pad, S(16), iw, S(34), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(lbl, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        st.hLst = CreateWindowExW(0, L"LISTBOX", nullptr, WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY,
            pad + 1, S(56), iw - 2, S(132), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hLst, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
        ApplyControlTheme(st.hLst);

        st.hEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL,
            pad + S(4), S(201), iw - S(92), S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        auto mkBtn = [&](const wchar_t* txt, int id, int x, int yy, int w, int h, bool bold) -> HWND {
            HWND hb = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                x, yy, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
            SendMessageW(hb, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? st.hFontBold : st.hFontBody), TRUE);
            SubclassHoverButton(hb);
            return hb;
        };

        mkBtn(L"新增", 301, pad + iw - S(74), S(198), S(74), S(28), false);
        st.hBtnShow = mkBtn(L"顯示密碼", 302, pad, S(238), S(90), S(28), false);
        mkBtn(L"移除選取", 303, pad + S(98), S(238), S(90), S(28), false);

        const int fy = ch - footerH + (footerH - S(34)) / 2;
        mkBtn(L"取消", IDCANCEL, cw - pad - S(80), fy, S(80), S(34), false);
        mkBtn(L"儲存", IDOK, cw - pad - S(80) - S(10) - S(80), fy, S(80), S(34), true);

        RefreshPwdList(&st);
        RunSimpleModal(hwnd, owner, st);
    }

    void ShowFileAssociationDialog(HWND owner)
    {
        const wchar_t* kCls = L"Smart7zAssocDlg";
        RegisterWindowClassOnce(kCls, AssocDlgProc, GetTheme().hBrSurface);

        AssocState st;
        st.dpi = GetDpiScaleForWindow(owner);
        st.win11Registered = FileAssoc::IsWin11ContextMenuRegistered();
        auto S = [dpi = st.dpi](int v) { return ScalePx(v, dpi); };

        const int cw = S(506), ch = S(496);
        const int footerH = S(58);
        st.footerRc = { 0, ch - footerH, cw, ch };
        RECT rc{ 0, 0, cw, ch };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(0, kCls, L"檔案關聯與 Win11 右鍵選單", style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd) return;

        st.hFontBody = CreateUiFont(92, st.dpi, false);
        st.hFontBold = CreateUiFont(92, st.dpi, true);
        st.hFontSmall = CreateUiFont(84, st.dpi, false);
        const int pad = S(18);
        const int iw = cw - pad * 2;
        int y = S(16);

        auto mkLabel = [&](const wchar_t* txt, int x, int yy, int w, int h, HFONT f) -> HWND {
            HWND hl = CreateWindowExW(0, L"STATIC", txt, WS_CHILD | WS_VISIBLE, x, yy, w, h, hwnd, nullptr, nullptr, nullptr);
            SendMessageW(hl, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
            return hl;
        };
        auto mkBtn = [&](const wchar_t* txt, int id, int x, int yy, int w, int h, bool bold) -> HWND {
            HWND hb = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                x, yy, w, h, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
            SendMessageW(hb, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? st.hFontBold : st.hFontBody), TRUE);
            SubclassHoverButton(hb);
            return hb;
        };

        mkLabel(L"選擇要註冊給 Smart7zLauncher 開啟的壓縮檔副檔名（含專屬格式圖示）：", pad, y, iw, S(22), st.hFontBody);
        y += S(26);

        mkBtn(L"全選", 407, pad, y, S(58), S(24), false);
        mkBtn(L"全不選", 408, pad + S(64), y, S(68), S(24), false);
        y += S(32);

        // Bordered extensions card
        st.extCardRc = { pad, y, pad + iw, y + S(108) };
        const auto registered = FileAssoc::GetRegisteredExtensions();
        const bool hasExisting = !registered.empty();
        const auto& exts = FileAssoc::SupportedExtensions();
        for (size_t i = 0; i < exts.size(); ++i)
        {
            const int col = static_cast<int>(i % 3);
            const int row = static_cast<int>(i / 3);
            HWND hChk = CreateWindowExW(0, L"BUTTON", exts[i].c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                pad + S(16) + col * S(150), y + S(14) + row * S(28), S(124), S(24),
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(500 + i)), nullptr, nullptr);
            SendMessageW(hChk, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);
            SetChkState(hChk, hasExisting ? (registered.count(exts[i]) > 0) : true);
            st.checkboxes.push_back(hChk);
        }
        y += S(118);

        // AccentSoft Windows 11 tip banner
        st.noteBannerRc = { pad, y, pad + iw, y + S(48) };
        st.hLblNote = mkLabel(
            L"Windows 11 提醒：套用後若雙擊 .zip 仍由檔案總管開啟，請點下方「Windows 預設應用程式」指定 Smart7zLauncher（若圖示未更新也請重選一次）。",
            pad + S(12), y + S(8), iw - S(24), S(34), st.hFontSmall);
        y += S(56);

        st.hLblStatus = mkLabel(L"", pad, y, iw, S(20), st.hFontSmall);
        y += S(24);

        mkBtn(L"套用並註冊", 401, pad, y, S(110), S(32), true);
        mkBtn(L"Windows 預設應用程式", 402, pad + S(118), y, S(178), S(32), false);
        mkBtn(L"移除所有關聯", 403, pad + S(304), y, S(118), S(32), false);
        y += S(46);

        // Win11 Sparse Package card
        st.win11CardRc = { pad, y, pad + iw, y + S(104) };
        st.hLblWin11Title = mkLabel(L"Windows 11 原生右鍵選單 (Sparse Package)", pad + S(14), y + S(12), iw - S(28), S(22), st.hFontBold);
        st.hLblWin11 = mkLabel(
            st.win11Registered ? L"狀態：已註冊（Smart7z 原生右鍵選單）" : L"狀態：尚未註冊",
            pad + S(14), y + S(36), iw - S(28), S(20), st.hFontSmall);
        mkBtn(L"安裝 Win11 右鍵選單", 404, pad + S(14), y + S(60), S(162), S(32), false);
        mkBtn(L"移除右鍵選單", 405, pad + S(184), y + S(60), S(118), S(32), false);
        mkBtn(L"開啟右鍵設定", 406, pad + S(310), y + S(60), S(118), S(32), false);

        const int fy = ch - footerH + (footerH - S(34)) / 2;
        mkBtn(L"關閉", IDCANCEL, cw - pad - S(84), fy, S(84), S(34), false);

        RunSimpleModal(hwnd, owner, st);
    }

    void ShowTextViewerDialog(HWND owner, const std::wstring& title, const std::wstring& text)
    {
        const wchar_t* kCls = L"Smart7zTextViewerDlg";
        RegisterWindowClassOnce(kCls, TextDlgProc, GetTheme().hBrSurface);

        TextDlgState st;
        const float dpi = GetDpiScaleForWindow(owner);
        auto S = [dpi](int v) { return ScalePx(v, dpi); };

        HWND hwnd = CreateWindowExW(0, kCls, title.c_str(), WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT, CW_USEDEFAULT, S(500), S(340),
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd) return;

        st.hFont = CreateUiFont(95, dpi, false);
        st.hEdit = CreateWindowExW(0, L"EDIT", text.c_str(),
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            12, 12, S(460), S(280), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hEdit, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFont), TRUE);

        RunSimpleModal(hwnd, owner, st);
    }
}
