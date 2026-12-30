#include "../CoreTypes.h"
#include "../PasswordStore.h"
#include "../SevenZipEngine.h"
#include "../UiSettings.h"
#include "../UpdateChecker.h"
#include "../ZipFastReader.h"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace smart7z;

namespace
{
    int g_passed = 0;
    int g_failed = 0;

    void Check(bool cond, const wchar_t* label)
    {
        if (cond)
        {
            ++g_passed;
            wprintf(L"  [PASS] %s\n", label);
        }
        else
        {
            ++g_failed;
            wprintf(L"  [FAIL] %s\n", label);
        }
    }

    std::vector<uint8_t> EncodeStringToCp(const std::wstring& s, UINT cp)
    {
        int n = WideCharToMultiByte(cp, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
        std::vector<uint8_t> out(static_cast<size_t>(n > 0 ? n : 0));
        if (n > 0)
        {
            WideCharToMultiByte(cp, 0, s.c_str(), static_cast<int>(s.size()),
                reinterpret_cast<char*>(out.data()), n, nullptr, nullptr);
        }
        return out;
    }

    void AppendU16(std::vector<uint8_t>& buf, uint16_t v)
    {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    }

    void AppendU32(std::vector<uint8_t>& buf, uint32_t v)
    {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    }

    std::wstring WriteSyntheticZip(const wchar_t* fileName, const std::vector<std::pair<std::vector<uint8_t>, bool>>& entries)
    {
        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempDir);
        std::wstring path = std::wstring(tempDir) + fileName;

        std::vector<uint8_t> data;
        // Central directory only is enough for ZipFastReader parsing tests
        uint32_t cdOffset = 0;
        for (const auto& kv : entries)
        {
            const auto& name = kv.first;
            const bool utf8Flag = kv.second;
            AppendU32(data, 0x02014b50); // CD signature
            AppendU16(data, 20);         // version made by
            AppendU16(data, 20);         // version needed
            AppendU16(data, utf8Flag ? 0x0800 : 0x0000);
            AppendU16(data, 0);          // method
            AppendU16(data, 0x6000);     // modTime
            AppendU16(data, 0x5821);     // modDate
            AppendU32(data, 0x12345678); // crc
            AppendU32(data, 100);        // comp size
            AppendU32(data, 200);        // uncomp size
            AppendU16(data, static_cast<uint16_t>(name.size()));
            AppendU16(data, 0);          // extra len
            AppendU16(data, 0);          // comment len
            AppendU16(data, 0);          // disk start
            AppendU16(data, 0);          // int attr
            AppendU32(data, 0x20);       // ext attr (Archive)
            AppendU32(data, 0);          // local header offset
            data.insert(data.end(), name.begin(), name.end());
        }
        uint32_t cdSize = static_cast<uint32_t>(data.size()) - cdOffset;

        AppendU32(data, 0x06054b50); // EOCD signature
        AppendU16(data, 0);          // disk num
        AppendU16(data, 0);          // cd disk
        AppendU16(data, static_cast<uint16_t>(entries.size()));
        AppendU16(data, static_cast<uint16_t>(entries.size()));
        AppendU32(data, cdSize);
        AppendU32(data, cdOffset);
        AppendU16(data, 0);          // comment len

        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            WriteFile(h, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
            CloseHandle(h);
        }
        return path;
    }

    std::wstring WriteRawTempFile(const wchar_t* fileName, const std::vector<uint8_t>& bytes)
    {
        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempDir);
        std::wstring path = std::wstring(tempDir) + fileName;
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE)
        {
            DWORD written = 0;
            if (!bytes.empty())
                WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
            CloseHandle(h);
        }
        return path;
    }
}

int wmain(int argc, wchar_t** argv)
{
    wprintf(L"=== Smart7z CoreCpp Unit Tests ===\n\n");

    // 1. Archive base name & utilities
    wprintf(L"[1] SevenZipEngine Path Helpers\n");
    Check(SevenZipEngine::GetArchiveBaseName(L"C:\\a\\foo.tar.gz") == L"foo", L"foo.tar.gz -> foo");
    Check(SevenZipEngine::GetArchiveBaseName(L"C:\\a\\bar.part1.rar") == L"bar", L"bar.part1.rar -> bar");
    Check(SevenZipEngine::GetArchiveBaseName(L"C:\\a\\baz.7z.001") == L"baz", L"baz.7z.001 -> baz");
    Check(SevenZipEngine::GetArchiveBaseName(L"C:\\a\\test.zip") == L"test", L"test.zip -> test");
    Check(SevenZipEngine::IsCompoundTarArchive(L"archive.tar.xz"), L"IsCompoundTarArchive(.tar.xz)");
    Check(!SevenZipEngine::IsCompoundTarArchive(L"archive.zip"), L"!IsCompoundTarArchive(.zip)");

    // 2. Locate 7-Zip & compare native ZIP reader vs 7z.exe
    wprintf(L"\n[2] LocateSevenZip & Native ZIP Reader\n");
    auto sz = SevenZipEngine::LocateSevenZip(false);
    Check(sz.has_value() && FileExistsW(sz->cliPath), L"LocateSevenZip finds local 7z.exe");
    if (sz.has_value())
    {
        wprintf(L"         7-Zip: %s (v%d.%02d)\n", sz->cliPath.c_str(), sz->majorVersion, sz->minorVersion);
        Check(sz->SupportsMcp(), L"Installed 7-Zip supports -mcp (>= 21)");
    }

    if (argc >= 2 && FileExistsW(argv[1]))
    {
        std::wstring mcp;
        ArchiveListResult fastRes;
        bool okFast = ZipFastReader::TryFastListZipEntries(argv[1], true, L"", mcp, fastRes);
        Check(okFast && fastRes.success && !fastRes.entries.empty(), L"TryFastListZipEntries succeeds on release zip");

        if (sz.has_value())
        {
            auto szRes = SevenZipEngine::ListArchiveEntries(*sz, argv[1], mcp);
            Check(szRes.success, L"7z.exe ListArchiveEntries succeeds on release zip");
            wprintf(L"         fast=%zu entries, 7z.exe=%zu entries\n", fastRes.entries.size(), szRes.entries.size());
            Check(fastRes.entries.size() == szRes.entries.size(), L"Native ZIP reader entry count matches 7z.exe");
        }
    }

    // 3. Legacy Encoding Detection (CP932, CP936, CP950, UTF-8)
    wprintf(L"\n[3] Legacy ZIP Encoding Detection\n");
    {
        auto jpBytes = EncodeStringToCp(L"テスト資料/こんにちは世界.txt", 932);
        auto jpZip = WriteSyntheticZip(L"smart7z_test_jp.zip", { { jpBytes, false } });
        Check(ZipFastReader::DetectMcpArgument(jpZip) == L"-mcp=932", L"Shift-JIS -> -mcp=932");
        DeleteFileW(jpZip.c_str());

        auto scBytes = EncodeStringToCp(L"测试文件/我们都是好朋友.txt", 936);
        auto scZip = WriteSyntheticZip(L"smart7z_test_sc.zip", { { scBytes, false } });
        Check(ZipFastReader::DetectMcpArgument(scZip) == L"-mcp=936", L"GBK -> -mcp=936");
        DeleteFileW(scZip.c_str());

        auto tcBytes = EncodeStringToCp(L"測試檔案/這是一個繁體中文檔名.txt", 950);
        auto tcZip = WriteSyntheticZip(L"smart7z_test_tc.zip", { { tcBytes, false } });
        Check(ZipFastReader::DetectMcpArgument(tcZip) == L"-mcp=950", L"Big5 -> -mcp=950");
        DeleteFileW(tcZip.c_str());

        auto u8Bytes = EncodeStringToCp(L"中文/UTF8_檔名.txt", CP_UTF8);
        auto u8Zip = WriteSyntheticZip(L"smart7z_test_u8.zip", { { u8Bytes, true } });
        Check(ZipFastReader::DetectMcpArgument(u8Zip).empty(), L"UTF-8 flag -> empty mcpArg");
        DeleteFileW(u8Zip.c_str());

        // Single-folder vs multi-folder
        auto multiZip = WriteSyntheticZip(L"smart7z_test_multi.zip", {
            { EncodeStringToCp(L"a.txt", CP_UTF8), true },
            { EncodeStringToCp(L"b.txt", CP_UTF8), true }
        });
        auto qaMulti = ZipFastReader::AnalyzeZip(multiZip);
        Check(qaMulti.hasValidStructure && qaMulti.shouldCreateSubFolder, L"Multi top-level -> create subfolder");
        DeleteFileW(multiZip.c_str());

        auto singleZip = WriteSyntheticZip(L"smart7z_test_single.zip", {
            { EncodeStringToCp(L"folder/a.txt", CP_UTF8), true },
            { EncodeStringToCp(L"folder/b.txt", CP_UTF8), true },
            { EncodeStringToCp(L"__MACOSX/._a.txt", CP_UTF8), true }
        });
        auto qaSingle = ZipFastReader::AnalyzeZip(singleZip);
        Check(qaSingle.hasValidStructure && !qaSingle.shouldCreateSubFolder, L"Single folder (+__MACOSX) -> extract here");
        DeleteFileW(singleZip.c_str());
    }

    // 4. Malformed / truncated ZIP bounds-safety
    wprintf(L"\n[4] Malformed ZIP Bounds Safety\n");
    {
        auto emptyZip = WriteRawTempFile(L"smart7z_empty.zip", {});
        std::wstring mcp;
        ArchiveListResult r;
        Check(!ZipFastReader::TryFastListZipEntries(emptyZip, true, L"", mcp, r), L"Empty zip safely returns false");
        DeleteFileW(emptyZip.c_str());

        std::vector<uint8_t> junk(128, 0xAA);
        auto junkZip = WriteRawTempFile(L"smart7z_junk.zip", junk);
        Check(!ZipFastReader::TryFastListZipEntries(junkZip, true, L"", mcp, r), L"Garbage zip safely returns false");
        DeleteFileW(junkZip.c_str());
    }

    // 5. DPAPI round-trip (does not touch user HKCU key)
    wprintf(L"\n[5] DPAPI PasswordStore Round-Trip\n");
    {
        const std::wstring secret = L"P@ssw0rd_繁體中文_2026!";
        const std::wstring cipher = PasswordStore::EncryptToBase64(secret);
        Check(!cipher.empty() && cipher != secret, L"EncryptToBase64 produces ciphertext");
        const std::wstring plain = PasswordStore::DecryptFromBase64(cipher);
        Check(plain == secret, L"DecryptFromBase64 recovers exact UTF-16 secret");
    }

    // 6. UpdateChecker HTML parsing & live check
    wprintf(L"\n[6] UpdateChecker\n");
    {
        const std::string mockHtml =
            "<P><B>Download 7-Zip 26.02 beta (2026-12-01)</B></P>"
            "<P><B>Download 7-Zip 26.01 alpha (2026-11-01)</B></P>"
            "<P><B>Download 7-Zip 26.00 (2026-10-01)</B></P>";
        auto parsed = UpdateChecker::ParseLatestStableVersionFromHtml(mockHtml);
        Check(parsed.has_value() && parsed->major == 26 && parsed->minor == 0, L"Mock HTML skips beta/alpha -> 26.00");

        if (sz.has_value())
        {
            auto installed = UpdateChecker::GetInstalledSevenZipVersion(sz->cliPath);
            Check(installed.has_value(), L"GetInstalledSevenZipVersion reads local 7z.exe");
            auto live = UpdateChecker::FetchLatestOfficialVersion(5000);
            Check(live.has_value(), L"Live WinHTTP fetch from 7-zip.org succeeds");
            if (installed.has_value() && live.has_value())
            {
                wprintf(L"         installed=%s, latest=%s\n", installed->Format().c_str(), live->Format().c_str());
            }
        }
    }

    // 7. UiSettings isolated subkey round-trip
    wprintf(L"\n[7] UiSettings Registry Round-Trip (isolated key)\n");
    {
        const wchar_t* testKey = L"Software\\Smart7zLauncher\\CoreTests_Temp";
        UiSettings w;
        w.windowWidth = 1280;
        w.themeMode = L"Dark";
        w.lastCompressFormat = L".7z";
        w.ignoredSevenZipVersion = L"26.05";
        w.Save(testKey);

        UiSettings r = UiSettings::Load(testKey);
        Check(r.windowWidth == 1280 && r.themeMode == L"Dark" && r.lastCompressFormat == L".7z" && r.ignoredSevenZipVersion == L"26.05",
            L"UiSettings Save/Load round-trip");
        RegDeleteKeyW(HKEY_CURRENT_USER, testKey);
    }

    // 8. Security hardening tests (Windows CRT escaping & ZIP64 integer overflow)
    wprintf(L"\n[8] Security Hardening (Cmd Escaping & ZIP64 Overflow)\n");
    {
        Check(SevenZipEngine::EscapePasswordForCmd(L"plain123") == L"plain123", L"EscapePasswordForCmd plain text unchanged");
        Check(SevenZipEngine::EscapePasswordForCmd(L"abc\\") == L"abc\\\\", L"EscapePasswordForCmd doubles trailing backslash");
        Check(SevenZipEngine::EscapePasswordForCmd(L"a\"b") == L"a\\\"b", L"EscapePasswordForCmd escapes embedded quote");
        Check(SevenZipEngine::EscapePasswordForCmd(L"a\\\"b") == L"a\\\\\\\"b", L"EscapePasswordForCmd doubles backslashes before quote");

        // Malformed ZIP64: EOCD (22 bytes) preceded by ZIP64 Locator (20 bytes) with overflowing offset
        std::vector<uint8_t> mal(42, 0);
        auto putU16 = [&](size_t off, uint16_t v) { memcpy(mal.data() + off, &v, 2); };
        auto putU32 = [&](size_t off, uint32_t v) { memcpy(mal.data() + off, &v, 4); };
        auto putU64 = [&](size_t off, uint64_t v) { memcpy(mal.data() + off, &v, 8); };
        putU32(0, 0x07064b50);                  // ZIP64 Locator signature
        putU64(8, 0xFFFFFFFFFFFFFFE0ULL);       // overflowing zip64EocdOffset
        putU32(20, 0x06054b50);                 // EOCD signature
        putU16(20 + 10, 0xFFFF);                // force ZIP64 path
        putU32(20 + 12, 0xFFFFFFFF);
        putU32(20 + 16, 0xFFFFFFFF);

        auto malZip = WriteRawTempFile(L"smart7z_mal_zip64.zip", mal);
        std::wstring mcp;
        ArchiveListResult r;
        Check(!ZipFastReader::TryFastListZipEntries(malZip, true, L"", mcp, r), L"ZIP64 overflowing offset safely returns false");
        DeleteFileW(malZip.c_str());
    }

    wprintf(L"\n=== SUMMARY: %d passed, %d failed ===\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
