#pragma once

#include "CoreTypes.h"

namespace smart7z
{
    struct ZipQuickAnalysis
    {
        std::wstring mcpArg;
        int detectedCodePage = 0;
        bool hasValidStructure = false;
        bool shouldCreateSubFolder = true;
        bool hasEncryptedEntries = false;
        std::vector<std::wstring> topLevelItems;
    };

    class ZipFastReader
    {
    public:
        static ZipQuickAnalysis AnalyzeZip(const std::wstring& filePath);
        static std::wstring DetectMcpArgument(const std::wstring& filePath);

        static bool TryFastListZipEntries(
            const std::wstring& filePath,
            bool autoDetectEncoding,
            const std::wstring& forcedMcpArg,
            std::wstring& outResolvedMcpArg,
            ArchiveListResult& outResult);

        // Exposed for unit testing legacy encoding scoring directly on raw byte samples
        static int SelectBestCodePage(const std::vector<std::vector<uint8_t>>& samples);
    };
}
