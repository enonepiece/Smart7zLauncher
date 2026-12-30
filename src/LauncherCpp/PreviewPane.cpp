#include "PreviewPane.h"

#include "../CoreCpp/SevenZipEngine.h"
#include "Win32Theme.h"

#include <richedit.h>
#include <wincodec.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <thread>
#include <unordered_set>

#pragma comment(lib, "windowscodecs.lib")

namespace smart7z::ui
{
    namespace
    {
        constexpr UINT kMsgPreviewReady = WM_APP + 20;
        constexpr int kIdBtnCopy = 601;
        constexpr int kIdBtnExternal = 602;
        constexpr int kIdBtnCardAction = 603;

        constexpr int64_t kMaxImageBytes = 15LL * 1024 * 1024;
        constexpr size_t kMaxTextBytes = 512 * 1024;
        constexpr size_t kMaxHexBytes = 2048;
        constexpr int64_t kMaxAutoBinaryBytes = 2LL * 1024 * 1024;

        bool IsImageExt(const std::wstring& ext)
        {
            static const wchar_t* const kImgs[] = { L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".ico", L".tif", L".tiff" };
            for (const auto* e : kImgs)
                if (EqualsIgnoreCase(ext, e)) return true;
            return false;
        }

        bool IsTextExt(const std::wstring& ext)
        {
            static const wchar_t* const kTxt[] = {
                L".txt", L".md", L".log", L".json", L".xml", L".yaml", L".yml", L".ini", L".cfg", L".conf",
                L".csv", L".sql", L".html", L".htm", L".css", L".js", L".ts", L".cs", L".cpp", L".c", L".h",
                L".hpp", L".java", L".py", L".go", L".rs", L".ps1", L".bat", L".cmd", L".sh", L".reg", L".nss",
                L".csproj", L".sln", L".gitignore", L".svg", L".manifest", L".rc", L".def"
            };
            for (const auto* e : kTxt)
                if (EqualsIgnoreCase(ext, e)) return true;
            return false;
        }

        struct PreviewResultPayload
        {
            uint64_t generation = 0;
            bool isImage = false;
            bool failed = false;
            HBITMAP hBitmap = nullptr;
            int imgW = 0;
            int imgH = 0;
            std::wstring text;
            std::wstring footer;
            std::wstring errorMsg;
        };

        HBITMAP DecodeImageWic(const std::wstring& path, int& outW, int& outH)
        {
            outW = 0;
            outH = 0;
            const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool needUninit = SUCCEEDED(hrInit);

            HBITMAP hBmp = nullptr;
            IWICImagingFactory* factory = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) && factory)
            {
                IWICBitmapDecoder* decoder = nullptr;
                if (SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) && decoder)
                {
                    IWICBitmapFrameDecode* frame = nullptr;
                    if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame)
                    {
                        IWICFormatConverter* conv = nullptr;
                        if (SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv)
                        {
                            if (SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
                            {
                                UINT w = 0, h = 0;
                                if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0)
                                {
                                    BITMAPINFO bmi{};
                                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                                    bmi.bmiHeader.biWidth = static_cast<LONG>(w);
                                    bmi.bmiHeader.biHeight = -static_cast<LONG>(h); // top-down
                                    bmi.bmiHeader.biPlanes = 1;
                                    bmi.bmiHeader.biBitCount = 32;
                                    bmi.bmiHeader.biCompression = BI_RGB;
                                    void* bits = nullptr;
                                    hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
                                    if (hBmp && bits)
                                    {
                                        const UINT stride = w * 4;
                                        if (SUCCEEDED(conv->CopyPixels(nullptr, stride, stride * h, static_cast<BYTE*>(bits))))
                                        {
                                            outW = static_cast<int>(w);
                                            outH = static_cast<int>(h);
                                        }
                                        else
                                        {
                                            DeleteObject(hBmp);
                                            hBmp = nullptr;
                                        }
                                    }
                                }
                            }
                            conv->Release();
                        }
                        frame->Release();
                    }
                    decoder->Release();
                }
                factory->Release();
            }

            if (needUninit)
                CoUninitialize();
            return hBmp;
        }

        std::wstring DecodeTextSmart(const std::vector<uint8_t>& buf, const std::wstring& mcpArg, std::wstring& outEnc)
        {
            if (buf.empty())
            {
                outEnc = L"UTF-8";
                return L"";
            }

            if (buf.size() >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF)
            {
                outEnc = L"UTF-8 BOM";
                return Utf8ToWide(std::string_view(reinterpret_cast<const char*>(buf.data() + 3), buf.size() - 3));
            }
            if (buf.size() >= 2 && buf[0] == 0xFF && buf[1] == 0xFE)
            {
                outEnc = L"UTF-16 LE";
                return std::wstring(reinterpret_cast<const wchar_t*>(buf.data() + 2), (buf.size() - 2) / 2);
            }

            // Try strict UTF-8
            const int u8Len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()), nullptr, 0);
            if (u8Len > 0)
            {
                outEnc = L"UTF-8";
                std::wstring out(static_cast<size_t>(u8Len), L'\0');
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                    reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()), out.data(), u8Len);
                return out;
            }

            UINT cp = 950;
            if (mcpArg.size() > 5 && EqualsIgnoreCase(mcpArg.substr(0, 5), L"-mcp="))
                cp = static_cast<UINT>(_wtoi(mcpArg.c_str() + 5));
            outEnc = L"CP" + std::to_wstring(cp);

            const int len = MultiByteToWideChar(cp, 0, reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()), nullptr, 0);
            if (len > 0)
            {
                std::wstring out(static_cast<size_t>(len), L'\0');
                MultiByteToWideChar(cp, 0, reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()), out.data(), len);
                return out;
            }
            return Utf8ToWide(std::string_view(reinterpret_cast<const char*>(buf.data()), buf.size()));
        }

        std::wstring FormatHexDump(const std::vector<uint8_t>& buf)
        {
            const size_t limit = std::min(buf.size(), kMaxHexBytes);
            std::wstring out;
            wchar_t line[128]{};
            for (size_t off = 0; off < limit; off += 16)
            {
                int pos = swprintf_s(line, L"%04zX  ", off);
                for (size_t i = 0; i < 16; ++i)
                {
                    if (off + i < limit)
                        pos += swprintf_s(line + pos, 128 - pos, L"%02X ", buf[off + i]);
                    else
                        pos += swprintf_s(line + pos, 128 - pos, L"   ");
                }
                pos += swprintf_s(line + pos, 128 - pos, L" ");
                for (size_t i = 0; i < 16 && off + i < limit; ++i)
                {
                    uint8_t b = buf[off + i];
                    line[pos++] = (b >= 32 && b < 127) ? static_cast<wchar_t>(b) : L'.';
                }
                line[pos++] = L'\r';
                line[pos++] = L'\n';
                line[pos] = L'\0';
                out.append(line);
            }
            return out;
        }
    }

    HWND PreviewPane::Create(HWND parent, float dpi)
    {
        m_dpi = dpi;
        const wchar_t* kCls = L"Smart7zPreviewPane";
        RegisterWindowClassOnce(kCls, WndProc, GetTheme().hBrSurface);

        m_hwnd = CreateWindowExW(0, kCls, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
            0, 0, 200, 200, parent, nullptr, GetModuleHandleW(nullptr), this);
        if (!m_hwnd)
            return nullptr;

        auto S = [this](int v) { return ScalePx(v, m_dpi); };
        m_hFontBold = CreateUiFont(92, m_dpi, true);
        m_hFontBody = CreateUiFont(88, m_dpi, false);
        m_hFontSmall = CreateUiFont(82, m_dpi, false);
        m_hFontMono = CreateUiFont(90, m_dpi, false, L"Consolas");

        m_hLblTitle = CreateWindowExW(0, L"STATIC", L"預覽", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            0, 0, 100, S(24), m_hwnd, nullptr, nullptr, nullptr);
        SendMessageW(m_hLblTitle, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBold), TRUE);

        m_hBtnCopy = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | BS_OWNERDRAW,
            0, 0, S(28), S(28), m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnCopy)), nullptr, nullptr);
        SubclassHoverButton(m_hBtnCopy);
        CreateTooltipForControl(m_hwnd, m_hBtnCopy, L"複製預覽文字");

        m_hBtnExternal = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            0, 0, S(28), S(28), m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnExternal)), nullptr, nullptr);
        SubclassHoverButton(m_hBtnExternal);
        CreateTooltipForControl(m_hwnd, m_hBtnExternal, L"以外部程式開啟");
        EnableWindow(m_hBtnExternal, FALSE);

        m_hLblCardTitle = CreateWindowExW(0, L"STATIC", L"即時預覽", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 100, S(24), m_hwnd, nullptr, nullptr, nullptr);
        SendMessageW(m_hLblCardTitle, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBold), TRUE);

        m_hLblCardBody = CreateWindowExW(0, L"STATIC", L"選取檔案以即時預覽內容", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
            0, 0, 100, S(60), m_hwnd, nullptr, nullptr, nullptr);
        SendMessageW(m_hLblCardBody, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);

        m_hBtnCardAction = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | BS_OWNERDRAW,
            0, 0, S(104), S(30), m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnCardAction)), nullptr, nullptr);
        SendMessageW(m_hBtnCardAction, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBold), TRUE);
        SubclassHoverButton(m_hBtnCardAction);

        m_hLblFooter = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
            0, 0, 100, S(20), m_hwnd, nullptr, nullptr, nullptr);
        SendMessageW(m_hLblFooter, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontSmall), TRUE);

        LayoutChildren();
        return m_hwnd;
    }

    void PreviewPane::EnsureRichEditCreated()
    {
        if (m_hRichEdit)
            return;

        if (!m_richEditLoaded)
        {
            LoadLibraryW(L"Msftedit.dll");
            m_richEditLoaded = true;
        }

        const auto& t = GetTheme();
        m_hRichEdit = CreateWindowExW(
            0, MSFTEDIT_CLASS, L"",
            WS_CHILD | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL,
            0, 0, 100, 100, m_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (m_hRichEdit)
        {
            SendMessageW(m_hRichEdit, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontMono), TRUE);
            SendMessageW(m_hRichEdit, EM_SETBKGNDCOLOR, 0, t.surface);
            CHARFORMAT2W cf{};
            cf.cbSize = sizeof(cf);
            cf.dwMask = CFM_COLOR;
            cf.crTextColor = t.textPrimary;
            SendMessageW(m_hRichEdit, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
            LayoutChildren();
        }
    }

    void PreviewPane::ApplyDpiScale(float dpi)
    {
        m_dpi = dpi;
        if (!m_hwnd)
            return;

        auto replaceFont = [](HWND h, HFONT& slot, HFONT next) {
            if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
            if (slot) DeleteObject(slot);
            slot = next;
        };

        replaceFont(m_hLblTitle, m_hFontBold, CreateUiFont(92, m_dpi, true));
        replaceFont(m_hLblCardBody, m_hFontBody, CreateUiFont(88, m_dpi, false));
        replaceFont(m_hLblFooter, m_hFontSmall, CreateUiFont(82, m_dpi, false));
        replaceFont(m_hRichEdit, m_hFontMono, CreateUiFont(90, m_dpi, false, L"Consolas"));

        SendMessageW(m_hLblCardTitle, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBold), TRUE);
        SendMessageW(m_hBtnCardAction, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBold), TRUE);
        SendMessageW(m_hBtnCopy, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontSmall), TRUE);
        SendMessageW(m_hBtnExternal, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontSmall), TRUE);

        LayoutChildren();
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void PreviewPane::LayoutChildren()
    {
        if (!m_hwnd) return;
        RECT cr{};
        GetClientRect(m_hwnd, &cr);
        const int w = cr.right - cr.left;
        const int h = cr.bottom - cr.top;
        auto S = [this](int v) { return ScalePx(v, m_dpi); };

        const int hdrH = S(38);
        const int ftrH = S(26);
        const int pad = S(10);
        const int btnSz = S(26);

        MoveWindow(m_hBtnExternal, std::max(0, w - S(8) - btnSz), (hdrH - btnSz) / 2, btnSz, btnSz, TRUE);
        MoveWindow(m_hBtnCopy, std::max(0, w - S(8) - btnSz * 2 - S(4)), (hdrH - btnSz) / 2, btnSz, btnSz, TRUE);
        MoveWindow(m_hLblTitle, pad + S(24), (hdrH - S(20)) / 2, std::max(20, w - pad - S(24) - btnSz * 2 - S(20)), S(20), TRUE);

        const int outerPad = S(6);
        const int contentY = hdrH + outerPad;
        const int contentH = std::max(10, h - hdrH - ftrH - outerPad * 2);
        const int cardPad = S(14);
        MoveWindow(m_hLblCardTitle, outerPad + cardPad, contentY + cardPad, std::max(20, w - outerPad * 2 - cardPad * 2), S(22), TRUE);
        MoveWindow(m_hLblCardBody, outerPad + cardPad, contentY + cardPad + S(28), std::max(20, w - outerPad * 2 - cardPad * 2), std::max(20, contentH - cardPad * 2 - S(68)), TRUE);
        MoveWindow(m_hBtnCardAction, outerPad + cardPad, std::max(contentY + cardPad + S(32), contentY + contentH - cardPad - S(30)), S(112), S(30), TRUE);

        if (m_hRichEdit)
            MoveWindow(m_hRichEdit, outerPad + 1, contentY + 1, std::max(10, w - outerPad * 2 - 2), std::max(10, contentH - 2), TRUE);

        MoveWindow(m_hLblFooter, pad, std::max(0, h - ftrH + S(4)), std::max(20, w - pad * 2), ftrH - S(6), TRUE);
    }

    void PreviewPane::ClearImage()
    {
        if (m_hBitmap)
        {
            DeleteObject(m_hBitmap);
            m_hBitmap = nullptr;
        }
        m_imgW = 0;
        m_imgH = 0;
        m_showImage = false;
    }

    void PreviewPane::HideAllContent()
    {
        ShowWindow(m_hLblCardTitle, SW_HIDE);
        ShowWindow(m_hLblCardBody, SW_HIDE);
        ShowWindow(m_hBtnCardAction, SW_HIDE);
        if (m_hRichEdit) ShowWindow(m_hRichEdit, SW_HIDE);
        m_showImage = false;
    }

    void PreviewPane::SetHeader(const std::wstring& title, bool enableExternal, bool showCopy)
    {
        SetWindowTextW(m_hLblTitle, title.c_str());
        EnableWindow(m_hBtnExternal, enableExternal);
        ShowWindow(m_hBtnCopy, showCopy ? SW_SHOW : SW_HIDE);
    }

    void PreviewPane::ShowCardMode(const std::wstring& title, const std::wstring& details, const std::wstring& actionText, std::function<void()> callback)
    {
        HideAllContent();
        SetWindowTextW(m_hLblCardTitle, title.c_str());
        SetWindowTextW(m_hLblCardBody, details.c_str());
        ShowWindow(m_hLblCardTitle, SW_SHOW);
        ShowWindow(m_hLblCardBody, SW_SHOW);
        m_cardCallback = std::move(callback);
        if (!actionText.empty() && m_cardCallback)
        {
            SetWindowTextW(m_hBtnCardAction, actionText.c_str());
            ShowWindow(m_hBtnCardAction, SW_SHOW);
        }
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

        namespace
        {
            bool IsSafePreviewFileName(const std::wstring& name)
            {
                if (name.empty() || name == L"." || name == L"..")
                    return false;
                for (wchar_t ch : name)
                {
                    if (ch < 0x20 || ch == L'/' || ch == L'\\' || ch == L':')
                        return false;
                }
                return true;
            }
        }

    void PreviewPane::ShowEmpty(const std::wstring& message)
    {
        m_generation->fetch_add(1);
        ClearImage();
        m_textBuffer.clear();
        SetHeader(L"預覽", false, false);
        SetWindowTextW(m_hLblFooter, L"");
        ShowCardMode(L"即時預覽", message, L"", nullptr);
    }

    void PreviewPane::ShowFolderSummary(const ArchiveEntry& folder, const std::vector<ArchiveEntry>& allEntries)
    {
        m_generation->fetch_add(1);
        ClearImage();
        m_textBuffer.clear();
        SetHeader(folder.name, false, false);

        const std::wstring prefix = folder.fullPath + L"\\";
        int files = 0, dirs = 0;
        int64_t raw = 0, packed = 0;
        for (const auto& e : allEntries)
        {
            if (e.fullPath.size() > prefix.size() &&
                EqualsIgnoreCase(e.fullPath.substr(0, prefix.size()), prefix))
            {
                if (e.isDirectory) ++dirs;
                else { ++files; raw += e.size; packed += e.packedSize; }
            }
        }

        std::wstring details = L"內含：" + std::to_wstring(files) + L" 個檔案、" + std::to_wstring(dirs) + L" 個資料夾\n" +
            L"原始大小：" + FormatBytes(raw) + L"\n壓縮大小：" + FormatBytes(packed);
        SetWindowTextW(m_hLblFooter, (L"資料夾 • " + std::to_wstring(files) + L" 個檔案").c_str());
        ShowCardMode(folder.name, details, L"", nullptr);
    }

    void PreviewPane::ShowEntryAsync(
        const SevenZipInfo& info,
        const std::wstring& archivePath,
        const ArchiveEntry& entry,
        const std::wstring& tempRoot,
        const std::wstring& mcpArg,
        const std::wstring& password,
        bool forceLargeLoad)
    {
        const uint64_t gen = m_generation->fetch_add(1) + 1;
        m_lastInfo = info;
        m_lastArchive = archivePath;
        m_lastEntry = entry;
        m_lastTempRoot = tempRoot;
        m_lastMcp = mcpArg;
        m_lastPwd = password;

        ClearImage();
        m_textBuffer.clear();

        if (!IsSafePreviewFileName(entry.name))
        {
            SetHeader(entry.name, false, false);
            SetWindowTextW(m_hLblFooter, L"");
            ShowCardMode(L"不安全的檔名", L"基於安全性考量，已略過包含異常路徑字元的檔案預覽。", L"", nullptr);
            return;
        }

        if (entry.isEncrypted && password.empty())
        {
            SetHeader(entry.name, true, false);
            SetWindowTextW(m_hLblFooter, FormatBytes(entry.size).c_str());
            ShowCardMode(
                L"檔案已加密",
                L"大小：" + FormatBytes(entry.size) + L"\n\n此檔案受密碼保護，請雙擊或點下方按鈕輸入密碼。",
                L"輸入密碼",
                [this]() { if (onRequestPasswordPrompt) onRequestPasswordPrompt(); });
            return;
        }

        const std::wstring ext = GetExtensionLower(entry.name);
        const bool isImg = IsImageExt(ext);
        const bool isTxt = IsTextExt(ext);

        if (!forceLargeLoad && ((isImg && entry.size > kMaxImageBytes) || (!isImg && !isTxt && entry.size > kMaxAutoBinaryBytes)))
        {
            SetHeader(entry.name, true, false);
            SetWindowTextW(m_hLblFooter, FormatBytes(entry.size).c_str());
            ShowCardMode(
                L"檔案較大",
                L"原始大小：" + FormatBytes(entry.size) + L"\n已暫停自動預覽。",
                L"仍要載入預覽",
                [this]() { ShowEntryAsync(m_lastInfo, m_lastArchive, m_lastEntry, m_lastTempRoot, m_lastMcp, m_lastPwd, true); });
            return;
        }

        SetHeader(entry.name, true, false);
        SetWindowTextW(m_hLblFooter, L"載入預覽中...");
        ShowCardMode(L"載入中...", entry.name, L"", nullptr);

        HWND hwnd = m_hwnd;
        auto genToken = m_generation;
        std::thread([genToken, hwnd, gen, info, archivePath, entry, tempRoot, mcpArg, password, isImg, isTxt]() {
            auto* payload = new PreviewResultPayload();
            payload->generation = gen;

            // Extract single entry to temp
            const std::wstring outDir = tempRoot + L"\\" + std::to_wstring(gen);
            CreateDirectoryW(tempRoot.c_str(), nullptr);
            CreateDirectoryW(outDir.c_str(), nullptr);

            std::wstring args = L"e -y -sccUTF-8 -mmt=on ";
            if (info.SupportsMcp() && !mcpArg.empty())
                args.append(mcpArg).push_back(L' ');
            args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(password)).append(L"\" ");
            args.append(L"-o\"").append(outDir).append(L"\" ");
            args.append(L"-- \"").append(archivePath).append(L"\" \"").append(entry.fullPath).push_back(L'"');

            const auto res = SevenZipEngine::RunProcessCapture(info.cliPath, args);
            if (genToken->load() != gen)
            {
                delete payload;
                return;
            }

            const std::wstring extracted = outDir + L"\\" + entry.name;
            if (res.exitCode != 0 || !FileExistsW(extracted))
            {
                payload->failed = true;
                payload->errorMsg = entry.isEncrypted ? L"密碼錯誤或無法解密此檔案。" : L"無法解壓預覽此檔案。";
                PostMessageW(hwnd, kMsgPreviewReady, 0, reinterpret_cast<LPARAM>(payload));
                return;
            }

            if (isImg)
            {
                int w = 0, h = 0;
                HBITMAP hb = DecodeImageWic(extracted, w, h);
                if (hb)
                {
                    payload->isImage = true;
                    payload->hBitmap = hb;
                    payload->imgW = w;
                    payload->imgH = h;
                    payload->footer = std::to_wstring(w) + L" × " + std::to_wstring(h) + L" px • " + FormatBytes(entry.size);
                    PostMessageW(hwnd, kMsgPreviewReady, 0, reinterpret_cast<LPARAM>(payload));
                    return;
                }
            }

            HANDLE hFile = CreateFileW(extracted.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE)
            {
                LARGE_INTEGER li{};
                GetFileSizeEx(hFile, &li);
                const size_t toRead = static_cast<size_t>(std::min<int64_t>(li.QuadPart, static_cast<int64_t>(kMaxTextBytes)));
                std::vector<uint8_t> data(toRead);
                DWORD rd = 0;
                if (toRead > 0) ReadFile(hFile, data.data(), static_cast<DWORD>(toRead), &rd, nullptr);
                data.resize(rd);
                CloseHandle(hFile);

                bool hasNull = false;
                if (!isTxt)
                {
                    const size_t probe = std::min<size_t>(data.size(), 8192);
                    for (size_t i = 0; i < probe; ++i)
                        if (data[i] == 0) { hasNull = true; break; }
                }

                if (!hasNull)
                {
                    std::wstring enc;
                    payload->text = DecodeTextSmart(data, mcpArg, enc);
                    payload->footer = FormatBytes(entry.size) + L" • " + enc;
                }
                else
                {
                    payload->text = L"檔案：" + entry.name + L"\r\n大小：" + FormatBytes(entry.size) +
                        L"\r\n修改：" + entry.modified + L"\r\nCRC：" + entry.crc +
                        L"\r\n────────────────────────────────\r\n" + FormatHexDump(data);
                    payload->footer = FormatBytes(entry.size) + L" • Hex (2 KB)";
                }
            }

            if (genToken->load() != gen)
            {
                if (payload->hBitmap) DeleteObject(payload->hBitmap);
                delete payload;
                return;
            }
            PostMessageW(hwnd, kMsgPreviewReady, 0, reinterpret_cast<LPARAM>(payload));
        }).detach();
    }

    void PreviewPane::Destroy()
    {
        m_generation->fetch_add(1);
        ClearImage();
        if (m_hwnd)
        {
            DestroyWindow(m_hwnd);
            m_hwnd = nullptr;
        }
    }

    LRESULT CALLBACK PreviewPane::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        PreviewPane* self = nullptr;
        if (msg == WM_CREATE)
        {
            self = reinterpret_cast<PreviewPane*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->m_hwnd = hwnd;
            return 0;
        }
        self = reinterpret_cast<PreviewPane*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self)
            return self->HandleMessage(msg, wParam, lParam);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT PreviewPane::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        const auto& t = GetTheme();

        switch (msg)
        {
        case WM_SIZE:
            LayoutChildren();
            InvalidateRect(m_hwnd, nullptr, FALSE);
            return 0;

        case WM_CTLCOLORSTATIC:
        {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND hCtrl = reinterpret_cast<HWND>(lParam);
            SetBkMode(hdc, TRANSPARENT);
            if (hCtrl == m_hLblFooter)
            {
                SetTextColor(hdc, t.textSecondary);
                return reinterpret_cast<LRESULT>(t.hBrSurfaceAlt);
            }
            if (hCtrl == m_hLblCardBody)
                SetTextColor(hdc, t.textSecondary);
            else
                SetTextColor(hdc, t.textPrimary);
            return reinterpret_cast<LRESULT>(t.hBrSurface);
        }

        case WM_DRAWITEM:
        {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (dis->CtlID == kIdBtnCopy)
                DrawFluentButton(dis, L"copy", false, true, false, m_dpi);
            else if (dis->CtlID == kIdBtnExternal)
                DrawFluentButton(dis, L"external", false, true, false, m_dpi);
            else
                DrawFluentButton(dis, nullptr, dis->CtlID == kIdBtnCardAction, false, false, m_dpi);
            return TRUE;
        }

        case WM_COMMAND:
        {
            const int id = LOWORD(wParam);
            if (id == kIdBtnExternal && onRequestExternalOpen)
                onRequestExternalOpen();
            else if (id == kIdBtnCardAction && m_cardCallback)
                m_cardCallback();
            else if (id == kIdBtnCopy && !m_textBuffer.empty())
            {
                if (OpenClipboard(m_hwnd))
                {
                    EmptyClipboard();
                    const size_t bytes = (m_textBuffer.size() + 1) * sizeof(wchar_t);
                    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
                    if (hMem)
                    {
                        void* dst = GlobalLock(hMem);
                        std::memcpy(dst, m_textBuffer.c_str(), bytes);
                        GlobalUnlock(hMem);
                        SetClipboardData(CF_UNICODETEXT, hMem);
                    }
                    CloseClipboard();
                    SetWindowTextW(m_hLblFooter, L"已複製預覽文字到剪貼簿");
                }
            }
            return 0;
        }

        case kMsgPreviewReady:
        {
            auto* payload = reinterpret_cast<PreviewResultPayload*>(lParam);
            if (!payload) return 0;
            if (payload->generation != m_generation->load())
            {
                if (payload->hBitmap) DeleteObject(payload->hBitmap);
                delete payload;
                return 0;
            }

            if (payload->failed)
            {
                SetWindowTextW(m_hLblFooter, L"預覽失敗");
                ShowCardMode(L"無法預覽", payload->errorMsg, L"", nullptr);
            }
            else if (payload->isImage && payload->hBitmap)
            {
                HideAllContent();
                ClearImage();
                m_hBitmap = payload->hBitmap;
                m_imgW = payload->imgW;
                m_imgH = payload->imgH;
                m_showImage = true;
                SetHeader(m_lastEntry.name, true, false);
                SetWindowTextW(m_hLblFooter, payload->footer.c_str());
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            else
            {
                HideAllContent();
                EnsureRichEditCreated();
                m_textBuffer = payload->text;
                if (m_hRichEdit)
                {
                    SetWindowTextW(m_hRichEdit, m_textBuffer.c_str());
                    ShowWindow(m_hRichEdit, SW_SHOW);
                }
                SetHeader(m_lastEntry.name, true, !m_textBuffer.empty());
                SetWindowTextW(m_hLblFooter, payload->footer.c_str());
            }

            delete payload;
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps{};
            HDC targetHdc = BeginPaint(m_hwnd, &ps);
            RECT cr{};
            GetClientRect(m_hwnd, &cr);
            {
                DoubleBufferDC db(targetHdc, cr);
                HDC hdc = db.Get();
                const int hdrH = ScalePx(38, m_dpi);
                const int ftrH = ScalePx(26, m_dpi);
                const int outerPad = ScalePx(6, m_dpi);

                // Outer SidebarBg background
                FillRect(hdc, &cr, t.hBrSidebar);

                // Header strip (Surface) + preview icon
                RECT hdrRc{ 0, 0, cr.right, hdrH };
                FillRect(hdc, &hdrRc, t.hBrSurface);
                const int icoSz = ScalePx(16, m_dpi);
                DrawVectorIcon(hdc, L"preview", ScalePx(10, m_dpi), (hdrH - icoSz) / 2, icoSz, t.textPrimary);

                // Footer strip (SurfaceAlt)
                RECT ftrRc{ 0, cr.bottom - ftrH, cr.right, cr.bottom };
                FillRect(hdc, &ftrRc, t.hBrSurfaceAlt);

                // Inner 1px-bordered Surface card
                RECT cardRc{ outerPad, hdrH + outerPad, cr.right - outerPad, cr.bottom - ftrH - outerPad };
                if (cardRc.right > cardRc.left && cardRc.bottom > cardRc.top)
                    DrawFlatBorderFrame(hdc, cardRc, t.surface, t.border);

                // Separator lines
                HPEN pen = CreatePen(PS_SOLID, 1, t.border);
                HGDIOBJ oldPen = SelectObject(hdc, pen);
                MoveToEx(hdc, 0, hdrH, nullptr);
                LineTo(hdc, cr.right, hdrH);
                MoveToEx(hdc, 0, cr.bottom - ftrH, nullptr);
                LineTo(hdc, cr.right, cr.bottom - ftrH);
                SelectObject(hdc, oldPen);
                DeleteObject(pen);

                if (m_showImage && m_hBitmap && m_imgW > 0 && m_imgH > 0)
                {
                    const int pad = outerPad + ScalePx(6, m_dpi);
                    const int areaX = pad;
                    const int areaY = hdrH + pad;
                    const int areaW = std::max(1, static_cast<int>(cr.right - pad * 2));
                    const int areaH = std::max(1, static_cast<int>(cr.bottom - hdrH - ftrH - pad * 2));

                    const double scale = std::min(static_cast<double>(areaW) / m_imgW, static_cast<double>(areaH) / m_imgH);
                    const int drawW = std::max(1, static_cast<int>(m_imgW * scale));
                    const int drawH = std::max(1, static_cast<int>(m_imgH * scale));
                    const int drawX = areaX + (areaW - drawW) / 2;
                    const int drawY = areaY + (areaH - drawH) / 2;

                    HDC memDC = CreateCompatibleDC(hdc);
                    HGDIOBJ oldBmp = SelectObject(memDC, m_hBitmap);
                    SetStretchBltMode(hdc, HALFTONE);
                    StretchBlt(hdc, drawX, drawY, drawW, drawH, memDC, 0, 0, m_imgW, m_imgH, SRCCOPY);
                    SelectObject(memDC, oldBmp);
                    DeleteDC(memDC);
                }
            }
            EndPaint(m_hwnd, &ps);
            return 0;
        }

        case WM_NCDESTROY:
            ClearImage();
            if (m_hFontBold) DeleteObject(m_hFontBold);
            if (m_hFontBody) DeleteObject(m_hFontBody);
            if (m_hFontSmall) DeleteObject(m_hFontSmall);
            if (m_hFontMono) DeleteObject(m_hFontMono);
            break;
        }

        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }
}
