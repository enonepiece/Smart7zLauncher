#pragma once

#include "CoreTypes.h"

#include <compare>
#include <optional>

namespace smart7z
{
    struct Version2
    {
        int major = 0;
        int minor = 0;

        bool IsValid() const { return major > 0 || minor > 0; }
        std::wstring Format() const;

        auto operator<=>(const Version2&) const = default;
    };

    class UpdateChecker
    {
    public:
        static constexpr const wchar_t* kOfficialDownloadUrl = L"https://www.7-zip.org/download.html";

        static std::optional<Version2> GetInstalledSevenZipVersion(const std::wstring& cliPath);
        static std::optional<Version2> ParseLatestStableVersionFromHtml(const std::string& html);
        static std::optional<Version2> FetchLatestOfficialVersion(DWORD timeoutMs = 5000);
    };
}
