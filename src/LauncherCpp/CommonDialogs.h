#pragma once

#include "../CoreCpp/CoreTypes.h"
#include <optional>

namespace smart7z::ui
{
    std::optional<std::wstring> ShowPasswordDialog(
        HWND owner,
        const std::wstring& title,
        const std::wstring& prompt,
        const std::wstring& initialValue = L"");

    // Returns "-aoa", "-aos", "-aou", or empty string if cancelled
    std::wstring ShowOverwriteDialog(
        HWND owner,
        const std::wstring& conflictSummary);

    void ShowMissingSevenZipDialog();

    void ShowUpdateAvailableDialog(
        HWND owner,
        const std::wstring& installedVer,
        const std::wstring& latestVer,
        bool belowMcp);
}
