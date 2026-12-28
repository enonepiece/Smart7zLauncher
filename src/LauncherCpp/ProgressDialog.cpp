#include "ProgressDialog.h"

#include "../CoreCpp/UiSettings.h"
#include "Win32Theme.h"

#include <commctrl.h>
#include <shobjidl.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#pragma comment(lib, "comctl32.lib")

namespace smart7z::ui
{
    namespace
    {
        constexpr UINT kMsgProgress = WM_APP + 1;
        constexpr UINT kMsgDone = WM_APP + 2;
        constexpr UINT_PTR kTimerElapsed = 1;

        constexpr int kIdPause = 1001;
        constexpr int kIdCancel = 1002;
        constexpr int kIdOpenFolder = 1003;

        using PFN_NtSuspendResume = LONG(NTAPI*)(HANDLE);

        bool TryParseProgressLine(std::string_view line, int& outPct, std::wstring& outFile)
        {
            outPct = -1;
            outFile.clear();

            size_t i = 0;
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
                ++i;

            int pct = 0;
            int digits = 0;
            while (i < line.size() && line[i] >= '0' && line[i] <= '9')
            {
                pct = pct * 10 + (line[i] - '0');
                ++i;
                ++digits;
                if (digits > 3)
                    return false;
            }
            if (digits == 0 || i >= line.size() || line[i] != '%' || pct > 100)
                return false;

            outPct = pct;
            ++i;

            const size_t dash = line.find(" - ", i);
            if (dash != std::string_view::npos)
            {
                outFile = Utf8ToWide(line.substr(dash + 3));
            }
            return true;
        }

        struct ProgressState
        {
            HWND hwnd = nullptr;
            HWND hLblTitle = nullptr;
            HWND hLblFile = nullptr;
            HWND hBar = nullptr;
            HWND hLblPct = nullptr;
            HWND hLblElapsed = nullptr;
            HWND hChkOpen = nullptr;
            HWND hBtnPause = nullptr;
            HWND hBtnCancel = nullptr;

            HFONT hFontTitle = nullptr;
            HFONT hFontBody = nullptr;
            HFONT hFontSmall = nullptr;
            HFONT hFontBold = nullptr;

            ITaskbarList3* taskbar = nullptr;

            std::wstring cliPath;
            std::wstring args;
            std::wstring workDir;
            bool showOpenFolder = false;

            std::atomic<bool> cancelRequested{ false };
            std::atomic<bool> isPaused{ false };
            std::atomic<int> lastPct{ -1 };
            std::atomic<HANDLE> hProcess{ nullptr };

            std::mutex mutex;
            std::wstring pendingFile;
            std::string stderrUtf8;
            int exitCode = -1;
            bool done = false;
            bool isMarquee = true;

            std::chrono::steady_clock::time_point startTime{};
            std::chrono::steady_clock::time_point pauseStart{};
            std::chrono::milliseconds totalPaused{ 0 };

            std::thread worker;
        };

        void FormatMmSs(int totalSeconds, wchar_t* buf, size_t bufLen)
        {
            if (totalSeconds < 0) totalSeconds = 0;
            swprintf_s(buf, bufLen, L"%02d:%02d", totalSeconds / 60, totalSeconds % 60);
        }

        void UpdateElapsedLabel(ProgressState* st)
        {
            const auto now = st->isPaused.load() ? st->pauseStart : std::chrono::steady_clock::now();
            const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - st->startTime - st->totalPaused).count();
            const int elapsedSec = static_cast<int>(elapsedMs > 0 ? elapsedMs / 1000 : 0);
            wchar_t eBuf[16]{};
            FormatMmSs(elapsedSec, eBuf, 16);

            const int pct = st->lastPct.load();
            wchar_t text[96]{};
            if (st->isPaused.load())
            {
                swprintf_s(text, L"%s • 已暫停", eBuf);
            }
            else if (pct >= 3 && pct < 100 && elapsedSec >= 1)
            {
                const double totalEst = static_cast<double>(elapsedSec) / (pct / 100.0);
                const int etaSec = static_cast<int>(totalEst - elapsedSec);
                wchar_t rBuf[16]{};
                FormatMmSs(etaSec, rBuf, 16);
                swprintf_s(text, L"%s • 剩餘 %s", eBuf, rBuf);
            }
            else
            {
                swprintf_s(text, L"%s", eBuf);
            }
            SetWindowTextW(st->hLblElapsed, text);
        }

        void UpdateTaskbar(ProgressState* st, int pct, bool paused)
        {
            if (!st->taskbar || !st->hwnd)
                return;

            if (paused)
            {
                st->taskbar->SetProgressState(st->hwnd, TBPF_PAUSED);
                if (pct >= 0) st->taskbar->SetProgressValue(st->hwnd, static_cast<ULONGLONG>(pct), 100ULL);
            }
            else if (pct >= 0)
            {
                st->taskbar->SetProgressState(st->hwnd, TBPF_NORMAL);
                st->taskbar->SetProgressValue(st->hwnd, static_cast<ULONGLONG>(pct), 100ULL);
            }
            else
            {
                st->taskbar->SetProgressState(st->hwnd, TBPF_INDETERMINATE);
            }
        }

        void SuspendOrResume(HANDLE hProc, bool suspend)
        {
            if (!hProc)
                return;
            HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
            if (!ntdll)
                return;
            auto fn = reinterpret_cast<PFN_NtSuspendResume>(
                GetProcAddress(ntdll, suspend ? "NtSuspendProcess" : "NtResumeProcess"));
            if (fn)
                fn(hProc);
        }

        void RunWorker(ProgressState* st)
        {
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;

            HANDLE hOutRead = nullptr, hOutWrite = nullptr;
            HANDLE hErrRead = nullptr, hErrWrite = nullptr;
            if (!CreatePipe(&hOutRead, &hOutWrite, &sa, 0))
            {
                PostMessageW(st->hwnd, kMsgDone, 0, 0);
                return;
            }
            if (!CreatePipe(&hErrRead, &hErrWrite, &sa, 0))
            {
                CloseHandle(hOutRead);
                CloseHandle(hOutWrite);
                PostMessageW(st->hwnd, kMsgDone, 0, 0);
                return;
            }

            SetHandleInformation(hOutRead, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(hErrRead, HANDLE_FLAG_INHERIT, 0);

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = hOutWrite;
            si.hStdError = hErrWrite;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

            PROCESS_INFORMATION pi{};
            std::wstring cmdLine = L"\"" + st->cliPath + L"\" " + st->args;
            const BOOL ok = CreateProcessW(
                st->cliPath.c_str(),
                cmdLine.data(),
                nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                nullptr, st->workDir.empty() ? nullptr : st->workDir.c_str(),
                &si, &pi);

            CloseHandle(hOutWrite);
            CloseHandle(hErrWrite);

            if (!ok)
            {
                CloseHandle(hOutRead);
                CloseHandle(hErrRead);
                {
                    std::lock_guard<std::mutex> lk(st->mutex);
                    st->stderrUtf8 = "Failed to launch 7z.exe";
                    st->exitCode = 1;
                }
                PostMessageW(st->hwnd, kMsgDone, 0, 0);
                return;
            }

            st->hProcess.store(pi.hProcess);

            std::string errBuf;
            std::thread errThread([&]() {
                char chunk[4096];
                DWORD rd = 0;
                while (ReadFile(hErrRead, chunk, sizeof(chunk), &rd, nullptr) && rd > 0)
                    errBuf.append(chunk, rd);
            });

            std::string stdoutErrBuf;
            std::string lineBuf;
            char chunk[4096];
            DWORD rd = 0;
            DWORD lastPostTick = 0;
            auto isErrLine = [](const std::string& line) -> bool {
                std::string low = line;
                for (char& ch : low)
                    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
                return low.find("error:") != std::string::npos ||
                       low.find("wrong password") != std::string::npos ||
                       low.find("cannot open encrypted") != std::string::npos ||
                       low.find("can not open encrypted") != std::string::npos ||
                       low.find("data error in encrypted") != std::string::npos;
            };
            while (ReadFile(hOutRead, chunk, sizeof(chunk), &rd, nullptr) && rd > 0)
            {
                for (DWORD i = 0; i < rd; ++i)
                {
                    char c = chunk[i];
                    if (c == '\r' || c == '\n')
                    {
                        if (!lineBuf.empty())
                        {
                            int pct = -1;
                            std::wstring file;
                            if (TryParseProgressLine(lineBuf, pct, file))
                            {
                                st->lastPct.store(pct);
                                if (!file.empty())
                                {
                                    std::lock_guard<std::mutex> lk(st->mutex);
                                    st->pendingFile = std::move(file);
                                }
                                const DWORD now = GetTickCount();
                                if (now - lastPostTick >= 50 || pct == 100)
                                {
                                    lastPostTick = now;
                                    PostMessageW(st->hwnd, kMsgProgress, static_cast<WPARAM>(pct), 0);
                                }
                            }
                            else if (isErrLine(lineBuf))
                            {
                                if (!stdoutErrBuf.empty()) stdoutErrBuf.push_back('\n');
                                stdoutErrBuf.append(lineBuf);
                            }
                            lineBuf.clear();
                        }
                    }
                    else
                    {
                        lineBuf.push_back(c);
                    }
                }
            }

            errThread.join();
            if (!stdoutErrBuf.empty() && errBuf.find(stdoutErrBuf) == std::string::npos)
            {
                if (!errBuf.empty()) errBuf.push_back('\n');
                errBuf.append(stdoutErrBuf);
            }
            WaitForSingleObject(pi.hProcess, INFINITE);

            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);

            st->hProcess.store(nullptr);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            CloseHandle(hOutRead);
            CloseHandle(hErrRead);

            {
                std::lock_guard<std::mutex> lk(st->mutex);
                st->stderrUtf8 = std::move(errBuf);
                st->exitCode = static_cast<int>(exitCode);
            }

            PostMessageW(st->hwnd, kMsgDone, 0, 0);
        }

        LRESULT CALLBACK ProgressWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            auto* st = reinterpret_cast<ProgressState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            const auto& theme = GetTheme();

            switch (msg)
            {
            case WM_CREATE:
            {
                auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
                st = reinterpret_cast<ProgressState*>(cs->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
                st->hwnd = hwnd;
                ApplyModernTitleBar(hwnd);
                return 0;
            }

            case WM_CTLCOLORSTATIC:
            {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND hCtrl = reinterpret_cast<HWND>(lParam);
                SetBkMode(hdc, TRANSPARENT);
                if (st && hCtrl == st->hLblPct)
                    SetTextColor(hdc, theme.accent);
                else if (st && hCtrl == st->hLblFile)
                    SetTextColor(hdc, theme.textSecondary);
                else if (st && hCtrl == st->hLblElapsed)
                    SetTextColor(hdc, theme.textMuted);
                else
                    SetTextColor(hdc, theme.textPrimary);
                return reinterpret_cast<LRESULT>(theme.hBrSurface);
            }

            case WM_DRAWITEM:
            {
                auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                if (dis->CtlID == kIdPause || dis->CtlID == kIdCancel)
                {
                    DrawFluentButton(dis, nullptr, false, false, false, GetDpiScaleForWindow(hwnd));
                    return TRUE;
                }
                break;
            }

            case WM_TIMER:
                if (wParam == kTimerElapsed && st)
                    UpdateElapsedLabel(st);
                return 0;

            case kMsgProgress:
                if (st)
                {
                    const int pct = static_cast<int>(wParam);
                    if (st->isMarquee && pct >= 0)
                    {
                        st->isMarquee = false;
                        LONG_PTR style = GetWindowLongPtrW(st->hBar, GWL_STYLE);
                        SetWindowLongPtrW(st->hBar, GWL_STYLE, style & ~PBS_MARQUEE);
                        SendMessageW(st->hBar, PBM_SETMARQUEE, FALSE, 0);
                        SendMessageW(st->hBar, PBM_SETRANGE32, 0, 100);
                    }
                    if (pct >= 0)
                    {
                        SendMessageW(st->hBar, PBM_SETPOS, pct, 0);
                        wchar_t pBuf[16]{};
                        swprintf_s(pBuf, L"%d%%", pct);
                        SetWindowTextW(st->hLblPct, pBuf);
                        UpdateTaskbar(st, pct, st->isPaused.load());
                    }

                    std::wstring file;
                    {
                        std::lock_guard<std::mutex> lk(st->mutex);
                        file = st->pendingFile;
                    }
                    if (!file.empty())
                        SetWindowTextW(st->hLblFile, file.c_str());
                }
                return 0;

            case kMsgDone:
                if (st)
                {
                    st->done = true;
                    KillTimer(hwnd, kTimerElapsed);
                    if (st->taskbar)
                        st->taskbar->SetProgressState(hwnd, TBPF_NOPROGRESS);
                    DestroyWindow(hwnd);
                }
                return 0;

            case WM_COMMAND:
                if (st)
                {
                    const int id = LOWORD(wParam);
                    if (id == kIdPause)
                    {
                        HANDLE hProc = st->hProcess.load();
                        if (hProc)
                        {
                            const bool nowPaused = !st->isPaused.load();
                            st->isPaused.store(nowPaused);
                            SuspendOrResume(hProc, nowPaused);
                            if (nowPaused)
                            {
                                st->pauseStart = std::chrono::steady_clock::now();
                                SetWindowTextW(st->hBtnPause, L"繼續");
                            }
                            else
                            {
                                st->totalPaused += std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - st->pauseStart);
                                SetWindowTextW(st->hBtnPause, L"暫停");
                            }
                            UpdateTaskbar(st, st->lastPct.load(), nowPaused);
                            UpdateElapsedLabel(st);
                        }
                    }
                    else if (id == kIdCancel)
                    {
                        st->cancelRequested.store(true);
                        EnableWindow(st->hBtnPause, FALSE);
                        EnableWindow(st->hBtnCancel, FALSE);
                        SetWindowTextW(st->hLblFile, L"正在取消...");
                        HANDLE hProc = st->hProcess.load();
                        if (hProc)
                        {
                            if (st->isPaused.load())
                                SuspendOrResume(hProc, false);
                            TerminateProcess(hProc, 1);
                        }
                    }
                    else if (id == kIdOpenFolder && st->hChkOpen)
                    {
                        const bool checked = SendMessageW(st->hChkOpen, BM_GETCHECK, 0, 0) == BST_CHECKED;
                        auto settings = UiSettings::Load();
                        settings.openFolderAfterExtract = checked;
                        settings.Save();
                    }
                }
                return 0;

            case WM_CLOSE:
                if (st && !st->done)
                {
                    SendMessageW(hwnd, WM_COMMAND, kIdCancel, 0);
                    return 0;
                }
                break;

            case WM_NCDESTROY:
                if (st)
                {
                    if (st->taskbar)
                    {
                        st->taskbar->Release();
                        st->taskbar = nullptr;
                    }
                    if (st->hFontTitle) DeleteObject(st->hFontTitle);
                    if (st->hFontBody) DeleteObject(st->hFontBody);
                    if (st->hFontSmall) DeleteObject(st->hFontSmall);
                    if (st->hFontBold) DeleteObject(st->hFontBold);
                }
                break;
            }

            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    ProgressResult RunSevenZipWithProgress(
        HWND owner,
        const std::wstring& title,
        const std::wstring& archiveLabel,
        const std::wstring& cliPath,
        const std::wstring& arguments,
        const std::wstring& workingDir,
        bool showOpenFolderCheckbox)
    {
        const wchar_t* kClassName = L"Smart7zProgressWindow";
        RegisterWindowClassOnce(kClassName, ProgressWndProc, GetTheme().hBrSurface);

        ProgressState st;
        st.cliPath = cliPath;
        st.args = arguments;
        st.workDir = workingDir;
        st.showOpenFolder = showOpenFolderCheckbox;

        const float dpi = GetDpiScaleForWindow(owner);
        auto S = [dpi](int v) { return ScalePx(v, dpi); };

        const int clientW = S(500);
        const int clientH = S(168);
        RECT rc{ 0, 0, clientW, clientH };
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        AdjustWindowRectEx(&rc, style, FALSE, 0);

        HWND hwnd = CreateWindowExW(
            0, kClassName, title.c_str(), style,
            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
            owner, nullptr, GetModuleHandleW(nullptr), &st);
        if (!hwnd)
            return ProgressResult{};

        st.hFontTitle = CreateUiFont(100, dpi, true);
        st.hFontBody = CreateUiFont(92, dpi, false);
        st.hFontSmall = CreateUiFont(85, dpi, false);
        st.hFontBold = CreateUiFont(95, dpi, true, L"Segoe UI");

        const int padX = S(18);
        const int innerW = clientW - padX * 2;

        st.hLblTitle = CreateWindowExW(0, L"STATIC", archiveLabel.c_str(),
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            padX, S(16), innerW, S(24), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hLblTitle, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontTitle), TRUE);

        st.hLblFile = CreateWindowExW(0, L"STATIC", L"正在準備...",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_PATHELLIPSIS | SS_NOPREFIX,
            padX, S(44), innerW, S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hLblFile, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontSmall), TRUE);

        const int pctW = S(50);
        st.hBar = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
            WS_CHILD | WS_VISIBLE | PBS_SMOOTH | PBS_MARQUEE,
            padX, S(74), innerW - pctW - S(8), S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hBar, PBM_SETMARQUEE, TRUE, 24);

        st.hLblPct = CreateWindowExW(0, L"STATIC", L"--%",
            WS_CHILD | WS_VISIBLE | SS_RIGHT,
            padX + innerW - pctW, S(74), pctW, S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hLblPct, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBold), TRUE);

        const int footerY = S(116);
        st.hLblElapsed = CreateWindowExW(0, L"STATIC", L"00:00",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            padX, footerY + S(6), S(150), S(20), hwnd, nullptr, nullptr, nullptr);
        SendMessageW(st.hLblElapsed, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontSmall), TRUE);

        if (showOpenFolderCheckbox)
        {
            const auto settings = UiSettings::Load();
            st.hChkOpen = CreateWindowExW(0, L"BUTTON", L"完成後開啟資料夾",
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                padX + S(152), footerY + S(4), S(160), S(24), hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdOpenFolder)), nullptr, nullptr);
            SendMessageW(st.hChkOpen, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontSmall), TRUE);
            SendMessageW(st.hChkOpen, BM_SETCHECK, settings.openFolderAfterExtract ? BST_CHECKED : BST_UNCHECKED, 0);
        }

        const int btnW = S(70);
        const int btnH = S(30);
        st.hBtnCancel = CreateWindowExW(0, L"BUTTON", L"取消",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            clientW - padX - btnW, footerY, btnW, btnH, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCancel)), nullptr, nullptr);
        SendMessageW(st.hBtnCancel, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        st.hBtnPause = CreateWindowExW(0, L"BUTTON", L"暫停",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            clientW - padX - btnW * 2 - S(8), footerY, btnW, btnH, hwnd,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdPause)), nullptr, nullptr);
        SendMessageW(st.hBtnPause, WM_SETFONT, reinterpret_cast<WPARAM>(st.hFontBody), TRUE);

        CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&st.taskbar));
        if (st.taskbar)
        {
            st.taskbar->HrInit();
            st.taskbar->SetProgressState(hwnd, TBPF_INDETERMINATE);
        }

        CenterWindowOnMonitor(hwnd, owner);
        if (owner) EnableWindow(owner, FALSE);
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);

        st.startTime = std::chrono::steady_clock::now();
        SetTimer(hwnd, kTimerElapsed, 500, nullptr);
        st.worker = std::thread(RunWorker, &st);

        MSG msg{};
        while (IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (st.worker.joinable())
            st.worker.join();

        if (owner && IsWindow(owner))
        {
            EnableWindow(owner, TRUE);
            SetForegroundWindow(owner);
        }

        ProgressResult result;
        result.exitCode = st.exitCode;
        result.stderrUtf8 = st.stderrUtf8;
        result.wasCancelled = st.cancelRequested.load();
        if (showOpenFolderCheckbox)
            result.openFolderAfter = UiSettings::Load().openFolderAfterExtract;
        return result;
    }
}
