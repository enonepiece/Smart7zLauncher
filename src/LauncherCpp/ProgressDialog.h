#pragma once

#include "../CoreCpp/CoreTypes.h"

namespace smart7z::ui
{
    struct ProgressResult
    {
        int exitCode = -1;
        std::string stderrUtf8;
        bool wasCancelled = false;
        bool openFolderAfter = false;
    };

    ProgressResult RunSevenZipWithProgress(
        HWND owner,
        const std::wstring& title,
        const std::wstring& archiveLabel,
        const std::wstring& cliPath,
        const std::wstring& arguments,
        const std::wstring& workingDir,
        bool showOpenFolderCheckbox = false);
}
