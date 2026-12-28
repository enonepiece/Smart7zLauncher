#pragma once

#include "CoreTypes.h"

#include <unordered_set>

namespace smart7z
{
    class FileAssoc
    {
    public:
        static constexpr const wchar_t* kLegacyProgId = L"Smart7zLauncher.Archive";

        static const std::vector<std::wstring>& SupportedExtensions();
        static std::wstring GetProgIdForExtension(const std::wstring& ext);
        static std::wstring GetFriendlyNameForExtension(const std::wstring& ext);
        static std::wstring GetIconsDirectory();

        static void RegisterAssociations(const std::vector<std::wstring>& extensions, const std::wstring& exePath);
        static void UnregisterAll();
        static std::unordered_set<std::wstring> GetRegisteredExtensions();
        static void OpenWindowsDefaultAppsSettings();

        static bool IsWin11ContextMenuRegistered();
        static bool InstallWin11ContextMenuInteractive(HWND owner);
        static bool UninstallWin11ContextMenuInteractive(HWND owner);
    };
}
