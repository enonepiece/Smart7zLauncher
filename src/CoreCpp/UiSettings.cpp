#include "UiSettings.h"

#include <algorithm>

namespace smart7z
{
    namespace
    {
        int ReadRegDword(HKEY hKey, const wchar_t* name, int defaultVal, int minVal, int maxVal)
        {
            DWORD value = 0;
            DWORD size = sizeof(value);
            DWORD type = 0;
            if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) != ERROR_SUCCESS)
                return defaultVal;
            if (type != REG_DWORD)
                return defaultVal;
            const int v = static_cast<int>(value);
            return std::clamp(v, minVal, maxVal);
        }

        std::wstring ReadRegString(HKEY hKey, const wchar_t* name, const std::wstring& defaultVal)
        {
            DWORD type = 0;
            DWORD size = 0;
            if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
                type != REG_SZ || size < sizeof(wchar_t))
            {
                return defaultVal;
            }

            std::wstring buf(size / sizeof(wchar_t), L'\0');
            if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &size) != ERROR_SUCCESS)
                return defaultVal;

            while (!buf.empty() && buf.back() == L'\0')
                buf.pop_back();
            return buf;
        }

        void WriteRegDword(HKEY hKey, const wchar_t* name, int value)
        {
            const DWORD dw = static_cast<DWORD>(value);
            RegSetValueExW(hKey, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
        }

        void WriteRegString(HKEY hKey, const wchar_t* name, const std::wstring& value)
        {
            const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
            RegSetValueExW(hKey, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes);
        }
    }

    UiSettings UiSettings::Load(const wchar_t* subKey)
    {
        UiSettings s;
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return s;

        s.windowWidth = ReadRegDword(hKey, L"WindowWidth", s.windowWidth, 680, 4000);
        s.windowHeight = ReadRegDword(hKey, L"WindowHeight", s.windowHeight, 420, 3000);
        s.windowMaximized = ReadRegDword(hKey, L"WindowMaximized", 0, 0, 1) == 1;
        s.outerSplitterDistance = ReadRegDword(hKey, L"OuterSplitterDistance", s.outerSplitterDistance, 160, 1200);
        s.leftSplitterDistance = ReadRegDword(hKey, L"LeftSplitterDistance", s.leftSplitterDistance, 80, 1600);
        s.previewVisible = ReadRegDword(hKey, L"PreviewVisible", 1, 0, 1) == 1;
        s.openFolderAfterExtract = ReadRegDword(hKey, L"OpenFolderAfterExtract", 0, 0, 1) == 1;

        const std::wstring theme = ReadRegString(hKey, L"ThemeMode", s.themeMode);
        if (theme == L"Auto" || theme == L"Light" || theme == L"Dark")
            s.themeMode = theme;

        const std::wstring fmt = ReadRegString(hKey, L"LastCompressFormat", s.lastCompressFormat);
        if (fmt == L".zip" || fmt == L".7z" || fmt == L".tar.gz" || fmt == L".tar.xz")
            s.lastCompressFormat = fmt;

        s.lastCompressLevel = ReadRegDword(hKey, L"LastCompressLevel", s.lastCompressLevel, 0, 3);

        const std::wstring zipEnc = ReadRegString(hKey, L"LastZipEncryption", s.lastZipEncryption);
        if (zipEnc == L"AES256" || zipEnc == L"ZipCrypto")
            s.lastZipEncryption = zipEnc;

        s.lastEncrypt7zNames = ReadRegDword(hKey, L"LastEncrypt7zNames", 0, 0, 1) == 1;
        s.lastSplitVolumeIndex = ReadRegDword(hKey, L"LastSplitVolumeIndex", s.lastSplitVolumeIndex, 0, 4);

        s.cachedSevenZipPath = ReadRegString(hKey, L"CachedSevenZipPath", L"");
        s.cachedSevenZipMajor = ReadRegDword(hKey, L"CachedSevenZipMajor", 0, 0, 999);

        s.lastSevenZipUpdateCheckDate = ReadRegString(hKey, L"LastSevenZipUpdateCheckDate", L"");
        s.ignoredSevenZipVersion = ReadRegString(hKey, L"IgnoredSevenZipVersion", L"");

        RegCloseKey(hKey);
        return s;
    }

    void UiSettings::Save(const wchar_t* subKey) const
    {
        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, subKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS)
            return;

        WriteRegDword(hKey, L"WindowWidth", std::max(680, windowWidth));
        WriteRegDword(hKey, L"WindowHeight", std::max(420, windowHeight));
        WriteRegDword(hKey, L"WindowMaximized", windowMaximized ? 1 : 0);
        WriteRegDword(hKey, L"OuterSplitterDistance", std::max(160, outerSplitterDistance));
        WriteRegDword(hKey, L"LeftSplitterDistance", std::max(80, leftSplitterDistance));
        WriteRegDword(hKey, L"PreviewVisible", previewVisible ? 1 : 0);
        WriteRegDword(hKey, L"OpenFolderAfterExtract", openFolderAfterExtract ? 1 : 0);
        WriteRegString(hKey, L"ThemeMode", themeMode.empty() ? L"Auto" : themeMode);
        WriteRegString(hKey, L"LastCompressFormat", lastCompressFormat.empty() ? L".zip" : lastCompressFormat);
        WriteRegDword(hKey, L"LastCompressLevel", std::clamp(lastCompressLevel, 0, 3));
        WriteRegString(hKey, L"LastZipEncryption", lastZipEncryption == L"ZipCrypto" ? L"ZipCrypto" : L"AES256");
        WriteRegDword(hKey, L"LastEncrypt7zNames", lastEncrypt7zNames ? 1 : 0);
        WriteRegDword(hKey, L"LastSplitVolumeIndex", std::clamp(lastSplitVolumeIndex, 0, 4));
        if (!cachedSevenZipPath.empty())
            WriteRegString(hKey, L"CachedSevenZipPath", cachedSevenZipPath);
        WriteRegDword(hKey, L"CachedSevenZipMajor", std::max(0, cachedSevenZipMajor));
        WriteRegString(hKey, L"LastSevenZipUpdateCheckDate", lastSevenZipUpdateCheckDate);
        WriteRegString(hKey, L"IgnoredSevenZipVersion", ignoredSevenZipVersion);

        RegCloseKey(hKey);
    }
}
