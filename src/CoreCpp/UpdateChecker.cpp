#include "UpdateChecker.h"

#include <winhttp.h>
#include <cctype>
#include <string_view>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "version.lib")

namespace smart7z
{
    namespace
    {
        std::string ToLowerAsciiA(std::string_view sv)
        {
            std::string out(sv);
            for (char& c : out)
            {
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            }
            return out;
        }

        bool ParseDigits(std::string_view html, size_t& pos, int& outValue)
        {
            outValue = 0;
            size_t count = 0;
            while (pos < html.size() && std::isdigit(static_cast<unsigned char>(html[pos])))
            {
                outValue = outValue * 10 + (html[pos] - '0');
                ++pos;
                ++count;
                if (count > 5)
                    return false;
            }
            return count > 0;
        }

        void SkipSpaces(std::string_view html, size_t& pos)
        {
            while (pos < html.size() && (html[pos] == ' ' || html[pos] == '\t' || html[pos] == '\r' || html[pos] == '\n'))
                ++pos;
        }

        bool LineIsPreRelease(std::string_view html, size_t afterVersionPos)
        {
            size_t end = afterVersionPos;
            while (end < html.size() && html[end] != '<' && html[end] != '\r' && html[end] != '\n')
                ++end;
            const std::string restLower = ToLowerAsciiA(html.substr(afterVersionPos, end - afterVersionPos));
            return restLower.find("alpha") != std::string::npos ||
                   restLower.find("beta") != std::string::npos;
        }
    }

    std::wstring Version2::Format() const
    {
        wchar_t buf[32]{};
        swprintf_s(buf, L"%d.%02d", major, minor);
        return buf;
    }

    std::optional<Version2> UpdateChecker::GetInstalledSevenZipVersion(const std::wstring& cliPath)
    {
        if (!FileExistsW(cliPath))
            return std::nullopt;

        DWORD handle = 0;
        const DWORD size = GetFileVersionInfoSizeW(cliPath.c_str(), &handle);
        if (size == 0)
            return std::nullopt;

        std::vector<uint8_t> buf(size);
        if (!GetFileVersionInfoW(cliPath.c_str(), handle, size, buf.data()))
            return std::nullopt;

        VS_FIXEDFILEINFO* ffi = nullptr;
        UINT ffiLen = 0;
        if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<LPVOID*>(&ffi), &ffiLen) || !ffi)
            return std::nullopt;

        Version2 v;
        v.major = static_cast<int>(HIWORD(ffi->dwFileVersionMS));
        v.minor = static_cast<int>(LOWORD(ffi->dwFileVersionMS));
        if (!v.IsValid())
            return std::nullopt;
        return v;
    }

    std::optional<Version2> UpdateChecker::ParseLatestStableVersionFromHtml(const std::string& html)
    {
        if (html.empty())
            return std::nullopt;

        const std::string lower = ToLowerAsciiA(html);

        // Primary: "Download 7-Zip <major>.<minor>"
        size_t pos = 0;
        while ((pos = lower.find("download", pos)) != std::string::npos)
        {
            size_t p = pos + 8;
            SkipSpaces(lower, p);
            if (lower.compare(p, 5, "7-zip") == 0)
            {
                p += 5;
                SkipSpaces(lower, p);
                int maj = 0;
                int min = 0;
                if (ParseDigits(lower, p, maj) && p < lower.size() && lower[p] == '.')
                {
                    ++p;
                    if (ParseDigits(lower, p, min) && !LineIsPreRelease(lower, p))
                    {
                        return Version2{ maj, min };
                    }
                }
            }
            ++pos;
        }

        // Fallback: "7-Zip <major>.<minor> (YYYY-MM-DD)"
        pos = 0;
        while ((pos = lower.find("7-zip", pos)) != std::string::npos)
        {
            size_t p = pos + 5;
            SkipSpaces(lower, p);
            int maj = 0;
            int min = 0;
            if (ParseDigits(lower, p, maj) && p < lower.size() && lower[p] == '.')
            {
                ++p;
                if (ParseDigits(lower, p, min))
                {
                    const size_t afterVer = p;
                    SkipSpaces(lower, p);
                    if (p + 12 <= lower.size() && lower[p] == '(' &&
                        std::isdigit(static_cast<unsigned char>(lower[p + 1])) &&
                        lower[p + 5] == '-' && lower[p + 8] == '-' && lower[p + 11] == ')' &&
                        !LineIsPreRelease(lower, afterVer))
                    {
                        return Version2{ maj, min };
                    }
                }
            }
            ++pos;
        }

        return std::nullopt;
    }

    std::optional<Version2> UpdateChecker::FetchLatestOfficialVersion(DWORD timeoutMs)
    {
        HINTERNET hSession = WinHttpOpen(
            L"Smart7zLauncher/1.0",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (!hSession)
            return std::nullopt;

        WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

        // Best-effort enable TLS 1.2+
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
        protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
        WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));

        HINTERNET hConnect = WinHttpConnect(hSession, L"www.7-zip.org", INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hConnect)
        {
            WinHttpCloseHandle(hSession);
            return std::nullopt;
        }

        HINTERNET hRequest = WinHttpOpenRequest(
            hConnect, L"GET", L"/download.html", nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!hRequest)
        {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return std::nullopt;
        }

        std::string body;
        BOOL ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        if (ok)
            ok = WinHttpReceiveResponse(hRequest, nullptr);

        if (ok)
        {
            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX) &&
                statusCode == 200)
            {
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0)
                {
                    std::string chunk(avail, '\0');
                    DWORD readNow = 0;
                    if (!WinHttpReadData(hRequest, chunk.data(), avail, &readNow) || readNow == 0)
                        break;
                    chunk.resize(readNow);
                    body.append(chunk);
                    if (body.size() > 512 * 1024)
                        break;
                }
            }
        }

        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);

        return body.empty() ? std::nullopt : ParseLatestStableVersionFromHtml(body);
    }
}
