#include "ZipFastReader.h"

#include <algorithm>
#include <cstring>
#include <span>
#include <unordered_set>

namespace smart7z
{
    namespace
    {
        constexpr uint32_t kSigEocd = 0x06054b50;
        constexpr uint32_t kSigZip64Locator = 0x07064b50;
        constexpr uint32_t kSigZip64Eocd = 0x06064b50;
        constexpr uint32_t kSigCentralDir = 0x02014b50;

        constexpr size_t kMaxEocdComment = 65535;
        constexpr size_t kEocdMinLen = 22;
        constexpr size_t kZip64LocatorLen = 20;
        constexpr size_t kZip64EocdMinLen = 56;
        constexpr size_t kCentralDirMinLen = 46;
        constexpr size_t kMaxSamples = 50;
        constexpr uint64_t kMaxCdReadBytes = 64ULL * 1024 * 1024;
        constexpr uint64_t kMaxEntries = 200000ULL;

        inline uint16_t ReadU16(std::span<const uint8_t> buf, size_t off)
        {
            uint16_t v = 0;
            std::memcpy(&v, buf.data() + off, sizeof(v));
            return v;
        }

        inline uint32_t ReadU32(std::span<const uint8_t> buf, size_t off)
        {
            uint32_t v = 0;
            std::memcpy(&v, buf.data() + off, sizeof(v));
            return v;
        }

        inline uint64_t ReadU64(std::span<const uint8_t> buf, size_t off)
        {
            uint64_t v = 0;
            std::memcpy(&v, buf.data() + off, sizeof(v));
            return v;
        }

        bool IsJunkTopLevel(const std::wstring& name)
        {
            static const wchar_t* const kJunk[] = {
                L"__MACOSX", L".DS_Store", L"Thumbs.db", L"desktop.ini"
            };
            for (const wchar_t* j : kJunk)
            {
                if (EqualsIgnoreCase(name, j))
                    return true;
            }
            return false;
        }

        bool ContainsHighByte(std::span<const uint8_t> bytes)
        {
            for (uint8_t b : bytes)
            {
                if (b >= 0x80)
                    return true;
            }
            return false;
        }

        bool TryStrictDecode(UINT codePage, std::span<const uint8_t> bytes, std::wstring& outText)
        {
            outText.clear();
            if (bytes.empty())
                return true;

            const DWORD flags = MB_ERR_INVALID_CHARS;
            const int needed = MultiByteToWideChar(
                codePage, flags, reinterpret_cast<const char*>(bytes.data()),
                static_cast<int>(bytes.size()), nullptr, 0);
            if (needed <= 0)
                return false;

            outText.resize(static_cast<size_t>(needed));
            const int written = MultiByteToWideChar(
                codePage, flags, reinterpret_cast<const char*>(bytes.data()),
                static_cast<int>(bytes.size()), outText.data(), needed);
            if (written != needed)
            {
                outText.clear();
                return false;
            }
            return true;
        }

        bool IsValidUtf8(std::span<const uint8_t> bytes)
        {
            std::wstring tmp;
            return TryStrictDecode(CP_UTF8, bytes, tmp);
        }

        bool IsCjkIdeograph(wchar_t c)
        {
            return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF);
        }

        bool IsJapaneseKana(wchar_t c)
        {
            return (c >= 0x3040 && c <= 0x309F) || (c >= 0x30A0 && c <= 0x30FF);
        }

        bool IsHalfWidthKatakana(wchar_t c)
        {
            return c >= 0xFF65 && c <= 0xFF9F;
        }

        bool IsAsciiPathSafe(wchar_t c)
        {
            return (c >= L' ' && c <= L'~');
        }

        int ScoreDecodedCandidate(int codePage, std::span<const uint8_t> raw, std::wstring_view text)
        {
            int score = 0;

            for (wchar_t c : text)
            {
                if (c < 0x20 || c == 0x7F || c == 0xFFFD)
                    return -100000;

                if (IsJapaneseKana(c))
                {
                    score += (codePage == 932) ? 18 : -10;
                }
                else if (IsCjkIdeograph(c))
                {
                    score += 6;
                }
                else if (IsHalfWidthKatakana(c))
                {
                    score -= 6;
                }
                else if (c >= 0xE000 && c <= 0xF8FF)
                {
                    score -= 25;
                }
                else if (c >= 0x3000 && c <= 0x303F)
                {
                    score += 3;
                }
                else if (c >= 0xFF01 && c <= 0xFF60)
                {
                    score += 2;
                }
                else if (IsAsciiPathSafe(c))
                {
                    score += 1;
                }
                else
                {
                    score -= 4;
                }
            }

            // Raw byte range bonuses for GB2312 Level-1 (CP936) and Big5 Level-1 (CP950)
            if (codePage == 936)
            {
                for (size_t i = 0; i + 1 < raw.size(); ++i)
                {
                    const uint8_t b1 = raw[i];
                    const uint8_t b2 = raw[i + 1];
                    if (b1 >= 0xB0 && b1 <= 0xD7 && b2 >= 0xA1 && b2 <= 0xFE)
                    {
                        score += 5;
                        ++i;
                    }
                    else if (b1 >= 0x80)
                    {
                        ++i;
                    }
                }
            }
            else if (codePage == 950)
            {
                for (size_t i = 0; i + 1 < raw.size(); ++i)
                {
                    const uint8_t b1 = raw[i];
                    const uint8_t b2 = raw[i + 1];
                    if (b1 >= 0xA4 && b1 <= 0xC6 && ((b2 >= 0x40 && b2 <= 0x7E) || (b2 >= 0xA1 && b2 <= 0xFE)))
                    {
                        score += 5;
                        ++i;
                    }
                    else if (b1 >= 0x80)
                    {
                        ++i;
                    }
                }
            }

            return score;
        }

        bool ReadAt(HANDLE hFile, uint64_t offset, std::span<uint8_t> out)
        {
            LARGE_INTEGER li{};
            li.QuadPart = static_cast<LONGLONG>(offset);
            if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN))
                return false;

            size_t totalRead = 0;
            while (totalRead < out.size())
            {
                const DWORD toRead = static_cast<DWORD>(std::min<size_t>(out.size() - totalRead, 4 * 1024 * 1024));
                DWORD readNow = 0;
                if (!ReadFile(hFile, out.data() + totalRead, toRead, &readNow, nullptr) || readNow == 0)
                    return false;
                totalRead += readNow;
            }
            return true;
        }

        struct CdHeaderInfo
        {
            uint64_t totalEntries = 0;
            uint64_t cdSize = 0;
            uint64_t cdOffset = 0;
            bool isMultiDisk = false;
        };

        bool LocateCentralDirectory(HANDLE hFile, uint64_t fileLength, CdHeaderInfo& outInfo)
        {
            if (fileLength < kEocdMinLen)
                return false;

            const size_t searchLen = static_cast<size_t>(std::min<uint64_t>(fileLength, kMaxEocdComment + kEocdMinLen));
            const uint64_t searchStart = fileLength - searchLen;
            std::vector<uint8_t> tail(searchLen);
            if (!ReadAt(hFile, searchStart, tail))
                return false;

            const std::span<const uint8_t> tailSpan(tail);
            ptrdiff_t eocdPos = -1;
            for (ptrdiff_t i = static_cast<ptrdiff_t>(searchLen - kEocdMinLen); i >= 0; --i)
            {
                if (ReadU32(tailSpan, static_cast<size_t>(i)) == kSigEocd)
                {
                    const uint16_t commentLen = ReadU16(tailSpan, static_cast<size_t>(i) + 20);
                    if (static_cast<size_t>(i) + kEocdMinLen + commentLen <= searchLen)
                    {
                        eocdPos = i;
                        break;
                    }
                }
            }

            if (eocdPos < 0)
                return false;

            const size_t ep = static_cast<size_t>(eocdPos);
            const uint16_t diskNum = ReadU16(tailSpan, ep + 4);
            const uint16_t cdStartDisk = ReadU16(tailSpan, ep + 6);
            if ((diskNum != 0 && diskNum != 0xFFFF) || (cdStartDisk != 0 && cdStartDisk != 0xFFFF))
            {
                outInfo.isMultiDisk = true;
                return false;
            }

            const uint64_t eocdOffset = searchStart + ep;
            uint64_t totalEntries = ReadU16(tailSpan, ep + 10);
            uint64_t cdSize = ReadU32(tailSpan, ep + 12);
            uint64_t cdOffset = ReadU32(tailSpan, ep + 16);

            // Handle ZIP64
            if ((totalEntries == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF) &&
                eocdOffset >= kZip64LocatorLen)
            {
                uint8_t locator[kZip64LocatorLen]{};
                if (ReadAt(hFile, eocdOffset - kZip64LocatorLen, locator) &&
                    ReadU32(locator, 0) == kSigZip64Locator)
                {
                    const uint64_t zip64EocdOffset = ReadU64(locator, 8);
                    if (zip64EocdOffset <= fileLength && kZip64EocdMinLen <= fileLength - zip64EocdOffset)
                    {
                        uint8_t z64[kZip64EocdMinLen]{};
                        if (ReadAt(hFile, zip64EocdOffset, z64) &&
                            ReadU32(z64, 0) == kSigZip64Eocd)
                        {
                            totalEntries = ReadU64(z64, 32);
                            cdSize = ReadU64(z64, 40);
                            cdOffset = ReadU64(z64, 48);
                        }
                    }
                }
            }

            if (cdOffset >= fileLength || cdSize > kMaxCdReadBytes || cdSize > fileLength - cdOffset)
                return false;

            outInfo.totalEntries = std::min(totalEntries, kMaxEntries);
            outInfo.cdSize = cdSize;
            outInfo.cdOffset = cdOffset;
            return true;
        }

        struct RawEntry
        {
            std::vector<uint8_t> nameBytes;
            bool isUtf8 = false;
            bool isEncrypted = false;
            int64_t size = 0;
            int64_t packedSize = 0;
            uint32_t crc = 0;
            uint16_t modTime = 0;
            uint16_t modDate = 0;
            uint32_t extAttr = 0;
        };

        bool ReadAllEntries(const std::wstring& filePath, std::vector<RawEntry>& outEntries, std::vector<std::vector<uint8_t>>& outSamples)
        {
            outEntries.clear();
            outSamples.clear();

            HANDLE hFile = CreateFileW(
                filePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile == INVALID_HANDLE_VALUE)
                return false;

            LARGE_INTEGER liSize{};
            if (!GetFileSizeEx(hFile, &liSize) || liSize.QuadPart < static_cast<LONGLONG>(kEocdMinLen))
            {
                CloseHandle(hFile);
                return false;
            }

            const uint64_t fileLength = static_cast<uint64_t>(liSize.QuadPart);
            CdHeaderInfo cdInfo{};
            if (!LocateCentralDirectory(hFile, fileLength, cdInfo))
            {
                CloseHandle(hFile);
                return false;
            }

            std::vector<uint8_t> cdBuf(static_cast<size_t>(cdInfo.cdSize));
            if (cdInfo.cdSize > 0 && !ReadAt(hFile, cdInfo.cdOffset, cdBuf))
            {
                CloseHandle(hFile);
                return false;
            }
            CloseHandle(hFile);

            const std::span<const uint8_t> buf(cdBuf);
            size_t pos = 0;
            outEntries.reserve(static_cast<size_t>(std::min<uint64_t>(cdInfo.totalEntries, 65536)));

            for (uint64_t idx = 0; idx < cdInfo.totalEntries && pos + kCentralDirMinLen <= buf.size(); ++idx)
            {
                if (ReadU32(buf, pos) != kSigCentralDir)
                    return false;

                const uint16_t bitFlag = ReadU16(buf, pos + 8);
                const uint16_t modTime = ReadU16(buf, pos + 12);
                const uint16_t modDate = ReadU16(buf, pos + 14);
                const uint32_t crc = ReadU32(buf, pos + 16);
                const uint32_t compSize32 = ReadU32(buf, pos + 20);
                const uint32_t uncompSize32 = ReadU32(buf, pos + 24);
                const uint16_t nameLen = ReadU16(buf, pos + 28);
                const uint16_t extraLen = ReadU16(buf, pos + 30);
                const uint16_t commentLen = ReadU16(buf, pos + 32);
                const uint32_t extAttr = ReadU32(buf, pos + 38);

                const size_t nextPos = pos + kCentralDirMinLen + nameLen + extraLen + commentLen;
                if (nextPos > buf.size())
                    return false;

                int64_t size = static_cast<int64_t>(uncompSize32);
                int64_t packedSize = static_cast<int64_t>(compSize32);

                if ((uncompSize32 == 0xFFFFFFFF || compSize32 == 0xFFFFFFFF) && extraLen >= 4)
                {
                    size_t exPos = pos + kCentralDirMinLen + nameLen;
                    const size_t exEnd = exPos + extraLen;
                    while (exPos + 4 <= exEnd)
                    {
                        const uint16_t headerId = ReadU16(buf, exPos);
                        const uint16_t dataSize = ReadU16(buf, exPos + 2);
                        exPos += 4;
                        if (exPos + dataSize > exEnd)
                            break;
                        if (headerId == 0x0001)
                        {
                            size_t fPos = exPos;
                            if (uncompSize32 == 0xFFFFFFFF && fPos + 8 <= exPos + dataSize)
                            {
                                size = static_cast<int64_t>(ReadU64(buf, fPos));
                                fPos += 8;
                            }
                            if (compSize32 == 0xFFFFFFFF && fPos + 8 <= exPos + dataSize)
                            {
                                packedSize = static_cast<int64_t>(ReadU64(buf, fPos));
                            }
                            break;
                        }
                        exPos += dataSize;
                    }
                }

                RawEntry entry{};
                entry.isUtf8 = (bitFlag & 0x0800) != 0;
                entry.isEncrypted = (bitFlag & 0x0001) != 0;
                entry.size = size;
                entry.packedSize = packedSize;
                entry.crc = crc;
                entry.modTime = modTime;
                entry.modDate = modDate;
                entry.extAttr = extAttr;
                if (nameLen > 0)
                {
                    entry.nameBytes.assign(
                        buf.data() + pos + kCentralDirMinLen,
                        buf.data() + pos + kCentralDirMinLen + nameLen);

                    if (!entry.isUtf8 && outSamples.size() < kMaxSamples &&
                        ContainsHighByte(entry.nameBytes) && !IsValidUtf8(entry.nameBytes))
                    {
                        outSamples.push_back(entry.nameBytes);
                    }
                }

                outEntries.push_back(std::move(entry));
                pos = nextPos;
            }

            return true;
        }

        std::wstring FormatDosDateTime(uint16_t dosDate, uint16_t dosTime)
        {
            if (dosDate == 0 && dosTime == 0)
                return {};
            const int year = ((dosDate >> 9) & 0x7F) + 1980;
            const int month = (dosDate >> 5) & 0x0F;
            const int day = dosDate & 0x1F;
            const int hour = (dosTime >> 11) & 0x1F;
            const int minute = (dosTime >> 5) & 0x3F;
            const int second = (dosTime & 0x1F) * 2;
            if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59)
                return {};
            wchar_t buf[32]{};
            swprintf_s(buf, L"%04d-%02d-%02d %02d:%02d:%02d", year, month, day, hour, minute, second);
            return buf;
        }

        std::wstring DecodeBytes(std::span<const uint8_t> bytes, UINT cp)
        {
            if (bytes.empty())
                return {};
            int needed = MultiByteToWideChar(cp, 0, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), nullptr, 0);
            if (needed <= 0)
                return {};
            std::wstring out(static_cast<size_t>(needed), L'\0');
            MultiByteToWideChar(cp, 0, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), out.data(), needed);
            return out;
        }
    }

    int ZipFastReader::SelectBestCodePage(const std::vector<std::vector<uint8_t>>& samples)
    {
        if (samples.empty())
            return 0;

        static constexpr int kCandidates[] = { 932, 936, 950 };
        int bestCp = 0;
        int bestScore = -1000000;

        for (int cp : kCandidates)
        {
            bool allValid = true;
            int totalScore = 0;

            for (const auto& sample : samples)
            {
                std::wstring decoded;
                if (!TryStrictDecode(static_cast<UINT>(cp), sample, decoded))
                {
                    allValid = false;
                    break;
                }
                const int s = ScoreDecodedCandidate(cp, sample, decoded);
                if (s <= -50000)
                {
                    allValid = false;
                    break;
                }
                totalScore += s;
            }

            if (allValid && totalScore > bestScore)
            {
                bestScore = totalScore;
                bestCp = cp;
            }
        }

        return bestCp;
    }

    ZipQuickAnalysis ZipFastReader::AnalyzeZip(const std::wstring& filePath)
    {
        ZipQuickAnalysis analysis;
        if (!EqualsIgnoreCase(GetExtensionLower(filePath), L".zip"))
            return analysis;

        std::vector<RawEntry> rawEntries;
        std::vector<std::vector<uint8_t>> samples;
        if (!ReadAllEntries(filePath, rawEntries, samples))
            return analysis;

        analysis.hasValidStructure = true;
        if (!samples.empty())
        {
            const int bestCp = SelectBestCodePage(samples);
            if (bestCp > 0)
            {
                analysis.detectedCodePage = bestCp;
                analysis.mcpArg = L"-mcp=" + std::to_wstring(bestCp);
            }
        }

        const UINT fallbackCp = analysis.detectedCodePage > 0 ? static_cast<UINT>(analysis.detectedCodePage) : CP_ACP;
        std::unordered_set<std::wstring> seenTopLower;

        for (const auto& raw : rawEntries)
        {
            if (raw.isEncrypted)
                analysis.hasEncryptedEntries = true;

            const bool useUtf8 = raw.isUtf8 || IsValidUtf8(raw.nameBytes);
            std::wstring decoded = DecodeBytes(raw.nameBytes, useUtf8 ? CP_UTF8 : fallbackCp);
            std::replace(decoded.begin(), decoded.end(), L'/', L'\\');
            while (!decoded.empty() && decoded.front() == L'\\')
                decoded.erase(decoded.begin());
            if (decoded.empty())
                continue;

            const size_t slash = decoded.find(L'\\');
            const std::wstring top = slash != std::wstring::npos ? decoded.substr(0, slash) : decoded;
            if (top.empty() || top == L"." || top == L".." || IsJunkTopLevel(top))
                continue;

            const std::wstring lower = ToLowerAscii(top);
            if (seenTopLower.insert(lower).second)
            {
                analysis.topLevelItems.push_back(top);
            }
        }

        analysis.shouldCreateSubFolder = analysis.topLevelItems.size() > 1;
        return analysis;
    }

    std::wstring ZipFastReader::DetectMcpArgument(const std::wstring& filePath)
    {
        return AnalyzeZip(filePath).mcpArg;
    }

    bool ZipFastReader::TryFastListZipEntries(
        const std::wstring& filePath,
        bool autoDetectEncoding,
        const std::wstring& forcedMcpArg,
        std::wstring& outResolvedMcpArg,
        ArchiveListResult& outResult)
    {
        outResolvedMcpArg = autoDetectEncoding ? L"" : forcedMcpArg;
        if (!EqualsIgnoreCase(GetExtensionLower(filePath), L".zip"))
            return false;

        std::vector<RawEntry> rawEntries;
        std::vector<std::vector<uint8_t>> samples;
        if (!ReadAllEntries(filePath, rawEntries, samples))
            return false;

        int chosenCp = 0;
        if (autoDetectEncoding)
        {
            if (!samples.empty())
            {
                chosenCp = SelectBestCodePage(samples);
                if (chosenCp > 0)
                    outResolvedMcpArg = L"-mcp=" + std::to_wstring(chosenCp);
            }
        }
        else if (forcedMcpArg.size() > 5 && EqualsIgnoreCase(forcedMcpArg.substr(0, 5), L"-mcp="))
        {
            chosenCp = _wtoi(forcedMcpArg.c_str() + 5);
        }

        const UINT fallbackCp = chosenCp > 0 ? static_cast<UINT>(chosenCp) : CP_UTF8;
        std::unordered_map<std::wstring, ArchiveEntry> entryMap;
        entryMap.reserve(rawEntries.size() + 16);

        for (const auto& raw : rawEntries)
        {
            UINT cp = CP_UTF8;
            if (autoDetectEncoding)
                cp = (raw.isUtf8 || IsValidUtf8(raw.nameBytes)) ? CP_UTF8 : fallbackCp;
            else if (chosenCp > 0)
                cp = raw.isUtf8 ? CP_UTF8 : fallbackCp;

            std::wstring decoded = DecodeBytes(raw.nameBytes, cp);
            const bool endsWithSlash = !decoded.empty() && (decoded.back() == L'/' || decoded.back() == L'\\');
            std::replace(decoded.begin(), decoded.end(), L'/', L'\\');
            while (!decoded.empty() && decoded.front() == L'\\') decoded.erase(decoded.begin());
            while (!decoded.empty() && decoded.back() == L'\\') decoded.pop_back();
            if (decoded.empty())
                continue;

            const bool isDir = endsWithSlash || ((raw.extAttr & 0x10U) != 0);
            const size_t lastSlash = decoded.find_last_of(L'\\');
            const std::wstring parent = lastSlash != std::wstring::npos ? decoded.substr(0, lastSlash) : L"";
            const std::wstring name = lastSlash != std::wstring::npos ? decoded.substr(lastSlash + 1) : decoded;

            wchar_t crcBuf[16]{};
            if (!isDir && raw.crc != 0)
                swprintf_s(crcBuf, L"%08X", raw.crc);

            ArchiveEntry entry;
            entry.fullPath = decoded;
            entry.name = name;
            entry.parentPath = parent;
            entry.isDirectory = isDir;
            entry.size = isDir ? 0 : raw.size;
            entry.packedSize = isDir ? 0 : raw.packedSize;
            entry.modified = FormatDosDateTime(raw.modDate, raw.modTime);
            entry.attributes = isDir ? L"D" : (((raw.extAttr & 0x20U) != 0) ? L"A" : L"");
            entry.crc = crcBuf;
            entry.isEncrypted = !isDir && raw.isEncrypted;

            entryMap[ToLowerAscii(decoded)] = std::move(entry);
        }

        // Synthesize missing intermediate virtual directories
        std::vector<std::pair<std::wstring, ArchiveEntry>> synthesized;
        for (const auto& kv : entryMap)
        {
            std::wstring parent = kv.second.parentPath;
            while (!parent.empty())
            {
                std::wstring key = ToLowerAscii(parent);
                if (entryMap.find(key) != entryMap.end())
                    break;

                const size_t lastSlash = parent.find_last_of(L'\\');
                const std::wstring grand = lastSlash != std::wstring::npos ? parent.substr(0, lastSlash) : L"";
                const std::wstring name = lastSlash != std::wstring::npos ? parent.substr(lastSlash + 1) : parent;

                ArchiveEntry dir;
                dir.fullPath = parent;
                dir.name = name;
                dir.parentPath = grand;
                dir.isDirectory = true;
                dir.attributes = L"D";
                synthesized.emplace_back(std::move(key), std::move(dir));
                parent = grand;
            }
        }

        for (auto& kv : synthesized)
        {
            entryMap.try_emplace(std::move(kv.first), std::move(kv.second));
        }

        outResult = ArchiveListResult{};
        outResult.success = true;
        outResult.entries.reserve(entryMap.size());
        for (auto& kv : entryMap)
        {
            const size_t idx = outResult.entries.size();
            const std::wstring parentKey = ToLowerAscii(kv.second.parentPath);
            outResult.entries.push_back(std::move(kv.second));
            outResult.entriesByParent[parentKey].push_back(idx);
        }

        return true;
    }
}
