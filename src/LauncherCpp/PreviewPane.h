#pragma once

#include "../CoreCpp/CoreTypes.h"
#include <atomic>
#include <functional>
#include <memory>

namespace smart7z::ui
{
    class PreviewPane
    {
    public:
        std::function<void()> onRequestExternalOpen;
        std::function<void()> onRequestPasswordPrompt;

        HWND Create(HWND parent, float dpi);
        HWND GetHwnd() const { return m_hwnd; }
        void ApplyDpiScale(float dpi);

        void ShowEmpty(const std::wstring& message);
        void ShowFolderSummary(const ArchiveEntry& folder, const std::vector<ArchiveEntry>& allEntries);
        void ShowEntryAsync(
            const SevenZipInfo& info,
            const std::wstring& archivePath,
            const ArchiveEntry& entry,
            const std::wstring& tempRoot,
            const std::wstring& mcpArg,
            const std::wstring& password,
            bool forceLargeLoad = false);

        void Destroy();

    private:
        static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

        void LayoutChildren();
        void EnsureRichEditCreated();
        void ClearImage();
        void SetHeader(const std::wstring& title, bool enableExternal, bool showCopy);
        void ShowCardMode(const std::wstring& title, const std::wstring& details, const std::wstring& actionText, std::function<void()> callback);
        void HideAllContent();

        HWND m_hwnd = nullptr;
        HWND m_hLblTitle = nullptr;
        HWND m_hBtnCopy = nullptr;
        HWND m_hBtnExternal = nullptr;
        HWND m_hLblCardTitle = nullptr;
        HWND m_hLblCardBody = nullptr;
        HWND m_hBtnCardAction = nullptr;
        HWND m_hRichEdit = nullptr;
        HWND m_hLblFooter = nullptr;

        HFONT m_hFontBold = nullptr;
        HFONT m_hFontBody = nullptr;
        HFONT m_hFontSmall = nullptr;
        HFONT m_hFontMono = nullptr;

        float m_dpi = 1.0f;
        HBITMAP m_hBitmap = nullptr;
        int m_imgW = 0;
        int m_imgH = 0;
        bool m_showImage = false;
        bool m_richEditLoaded = false;

        std::wstring m_textBuffer;
        std::function<void()> m_cardCallback;
        std::shared_ptr<std::atomic<uint64_t>> m_generation = std::make_shared<std::atomic<uint64_t>>(0);
        SevenZipInfo m_lastInfo{};
        std::wstring m_lastArchive;
        ArchiveEntry m_lastEntry{};
        std::wstring m_lastTempRoot;
        std::wstring m_lastMcp;
        std::wstring m_lastPwd;
    };
}
