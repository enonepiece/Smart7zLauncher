#pragma once

#include "CoreTypes.h"

namespace smart7z
{
    struct UiSettings
    {
        int windowWidth = 1160;
        int windowHeight = 720;
        bool windowMaximized = false;
        int outerSplitterDistance = 240;
        int leftSplitterDistance = 180;
        bool previewVisible = true;
        bool openFolderAfterExtract = false;
        std::wstring themeMode = L"Auto"; // Auto, Light, Dark

        // Remembered compression settings
        std::wstring lastCompressFormat = L".zip";
        int lastCompressLevel = 2; // 0=Store, 1=Fast, 2=Normal, 3=Ultra
        std::wstring lastZipEncryption = L"AES256";
        bool lastEncrypt7zNames = false;
        int lastSplitVolumeIndex = 0;

        // Cached 7-Zip location
        std::wstring cachedSevenZipPath;
        int cachedSevenZipMajor = 0;

        // 7-Zip update check state
        std::wstring lastSevenZipUpdateCheckDate;
        std::wstring ignoredSevenZipVersion;

        static UiSettings Load(const wchar_t* subKey = L"Software\\Smart7zLauncher\\UI");
        void Save(const wchar_t* subKey = L"Software\\Smart7zLauncher\\UI") const;
    };
}
