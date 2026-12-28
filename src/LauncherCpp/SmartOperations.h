#pragma once

#include "../CoreCpp/CoreTypes.h"

namespace smart7z::ui
{
    int SmartExtract(
        const SevenZipInfo& info,
        const std::wstring& archivePath,
        const std::wstring& mcpArg,
        bool deleteAfter,
        const std::wstring& password = L"",
        HWND owner = nullptr,
        const std::wstring& batchLabel = L"");

    int QuickCompressToZip(
        const SevenZipInfo& info,
        const std::vector<std::wstring>& sourcePaths,
        HWND owner = nullptr);
}
