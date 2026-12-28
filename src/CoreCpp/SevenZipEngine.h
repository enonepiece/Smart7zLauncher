#pragma once

#include "CoreTypes.h"

#include <optional>

namespace smart7z
{
    struct ProcessRunResult
    {
        int exitCode = -1;
        std::string stdoutUtf8;
        std::string stderrUtf8;
    };

    class SevenZipEngine
    {
    public:
        static std::optional<SevenZipInfo> LocateSevenZip(bool allowCache = true);

        static std::wstring GetArchiveBaseName(const std::wstring& archivePath);
        static bool IsCompoundTarArchive(const std::wstring& path);
        static std::vector<std::wstring> FindSplitArchiveVolumes(const std::wstring& archivePath);

        static std::wstring GetUniqueDirectoryPath(const std::wstring& parentDir, const std::wstring& baseName);
        static std::wstring GetUniqueArchivePath(const std::wstring& parentDir, const std::wstring& baseName, const std::wstring& ext);

        static bool CheckDiskFreeSpace(const std::wstring& targetDir, uint64_t requiredBytes, uint64_t& outAvailableBytes);
        static bool MoveFilesToRecycleBin(const std::vector<std::wstring>& paths);

        static ProcessRunResult RunProcessCapture(
            const std::wstring& exePath,
            const std::wstring& arguments,
            const std::wstring& workingDir = L"");

        static ArchiveListResult ListArchiveEntries(
            const SevenZipInfo& info,
            const std::wstring& archivePath,
            const std::wstring& mcpArg,
            const std::wstring& password = L"");

        static bool ShouldCreateSubFolderFast(
            const SevenZipInfo& info,
            const std::wstring& archivePath,
            const std::wstring& mcpArg,
            const std::wstring& password = L"");

        static std::wstring EscapePasswordForCmd(const std::wstring& password);

        static std::wstring BuildExtractArgs(
            const SevenZipInfo& info,
            const std::wstring& archivePath,
            const std::wstring& targetDir,
            const std::wstring& mcpArg,
            const std::wstring& password = L"",
            const std::wstring& overwriteFlag = L"-aou");

        static std::wstring BuildCompressArgs(
            const CompressOptions& opts,
            const std::wstring& listFilePath);
    };
}
