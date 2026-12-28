#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace smart7z
{
    struct SevenZipInfo
    {
        std::wstring cliPath;
        std::wstring guiPath;
        int majorVersion = 0;
        int minorVersion = 0;

        bool SupportsMcp() const { return majorVersion >= 21; }
    };

    struct ArchiveEntry
    {
        std::wstring fullPath;
        std::wstring name;
        std::wstring parentPath;
        bool isDirectory = false;
        int64_t size = 0;
        int64_t packedSize = 0;
        std::wstring modified;
        std::wstring attributes;
        std::wstring crc;
        bool isEncrypted = false;
    };

    struct ArchiveListResult
    {
        std::vector<ArchiveEntry> entries;
        // Maps lowercase parentPath -> indices into entries
        std::unordered_map<std::wstring, std::vector<size_t>> entriesByParent;
        bool success = false;
        bool requiresPassword = false;
        std::wstring errorMessage;
    };

    struct CompressOptions
    {
        std::vector<std::wstring> sourcePaths;
        std::wstring outputPath;
        std::wstring format = L".zip";
        int compressionLevel = 5;
        std::wstring password;
        std::wstring zipEncryptionMethod = L"AES256";
        bool encrypt7zFileNames = false;
        std::wstring splitVolumeArg;
    };

    inline std::wstring Utf8ToWide(std::string_view utf8)
    {
        if (utf8.empty())
            return {};
        const int needed = MultiByteToWideChar(
            CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (needed <= 0)
            return {};
        std::wstring out(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(
            CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
        return out;
    }

    inline std::string WideToUtf8(std::wstring_view wide)
    {
        if (wide.empty())
            return {};
        const int needed = WideCharToMultiByte(
            CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
        if (needed <= 0)
            return {};
        std::string out(static_cast<size_t>(needed), '\0');
        WideCharToMultiByte(
            CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
        return out;
    }

    inline std::wstring ToLowerAscii(std::wstring_view sv)
    {
        std::wstring out(sv);
        for (wchar_t& ch : out)
        {
            if (ch >= L'A' && ch <= L'Z')
                ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
        return out;
    }

    inline bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b)
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
        {
            wchar_t ca = a[i];
            wchar_t cb = b[i];
            if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca - L'A' + L'a');
            if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb - L'A' + L'a');
            if (ca != cb)
                return false;
        }
        return true;
    }

    inline std::wstring TrimTrailingSlashes(std::wstring_view sv)
    {
        while (!sv.empty() && (sv.back() == L'\\' || sv.back() == L'/'))
            sv.remove_suffix(1);
        return std::wstring(sv);
    }

    inline std::wstring GetParentDir(std::wstring_view path)
    {
        const std::wstring trimmed = TrimTrailingSlashes(path);
        const size_t pos = trimmed.find_last_of(L"\\/");
        if (pos == std::wstring::npos)
            return {};
        return trimmed.substr(0, pos);
    }

    inline std::wstring GetFileName(std::wstring_view path)
    {
        const std::wstring trimmed = TrimTrailingSlashes(path);
        const size_t pos = trimmed.find_last_of(L"\\/");
        if (pos == std::wstring::npos)
            return trimmed;
        return trimmed.substr(pos + 1);
    }

    inline std::wstring GetExtensionLower(std::wstring_view path)
    {
        const std::wstring name = GetFileName(path);
        const size_t dot = name.find_last_of(L'.');
        if (dot == std::wstring::npos)
            return {};
        return ToLowerAscii(name.substr(dot));
    }

    inline bool FileExistsW(const std::wstring& path)
    {
        if (path.empty())
            return false;
        const DWORD attrs = GetFileAttributesW(path.c_str());
        return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

    inline bool DirectoryExistsW(const std::wstring& path)
    {
        if (path.empty())
            return false;
        const DWORD attrs = GetFileAttributesW(path.c_str());
        return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }

    inline std::wstring FormatBytes(int64_t bytes)
    {
        if (bytes < 0)
            bytes = 0;
        static const wchar_t* const kUnits[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
        double val = static_cast<double>(bytes);
        int unit = 0;
        while (val >= 1024.0 && unit < 4)
        {
            val /= 1024.0;
            ++unit;
        }
        wchar_t buf[64]{};
        if (unit == 0)
            swprintf_s(buf, L"%lld B", static_cast<long long>(bytes));
        else
            swprintf_s(buf, L"%.1f %s", val, kUnits[unit]);
        return buf;
    }
}
