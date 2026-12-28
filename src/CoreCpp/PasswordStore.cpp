#include "PasswordStore.h"

#include "SevenZipEngine.h"

#include <wincrypt.h>
#include <unordered_set>

#pragma comment(lib, "crypt32.lib")

namespace smart7z
{
    namespace
    {
        constexpr const wchar_t* kRegPath = L"Software\\Smart7zLauncher\\Security";
        constexpr const wchar_t* kValName = L"SavedPasswords";
    }

    std::wstring PasswordStore::EncryptToBase64(const std::wstring& plainText)
    {
        if (plainText.empty())
            return {};

        const std::string utf8 = WideToUtf8(plainText);
        DATA_BLOB inBlob{};
        inBlob.cbData = static_cast<DWORD>(utf8.size());
        inBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(utf8.data()));

        DATA_BLOB outBlob{};
        if (!CryptProtectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
            return {};

        DWORD b64Len = 0;
        CryptBinaryToStringW(outBlob.pbData, outBlob.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &b64Len);
        std::wstring b64;
        if (b64Len > 0)
        {
            b64.resize(b64Len);
            if (CryptBinaryToStringW(outBlob.pbData, outBlob.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, b64.data(), &b64Len))
            {
                while (!b64.empty() && b64.back() == L'\0')
                    b64.pop_back();
            }
            else
            {
                b64.clear();
            }
        }

        LocalFree(outBlob.pbData);
        return b64;
    }

    std::wstring PasswordStore::DecryptFromBase64(const std::wstring& base64Cipher)
    {
        if (base64Cipher.empty())
            return {};

        DWORD binLen = 0;
        if (!CryptStringToBinaryW(base64Cipher.c_str(), static_cast<DWORD>(base64Cipher.size()), CRYPT_STRING_BASE64, nullptr, &binLen, nullptr, nullptr) || binLen == 0)
            return {};

        std::vector<BYTE> cipher(binLen);
        if (!CryptStringToBinaryW(base64Cipher.c_str(), static_cast<DWORD>(base64Cipher.size()), CRYPT_STRING_BASE64, cipher.data(), &binLen, nullptr, nullptr))
            return {};

        DATA_BLOB inBlob{};
        inBlob.cbData = binLen;
        inBlob.pbData = cipher.data();

        DATA_BLOB outBlob{};
        if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
            return {};

        const std::string utf8(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
        SecureZeroMemory(outBlob.pbData, outBlob.cbData);
        LocalFree(outBlob.pbData);
        return Utf8ToWide(utf8);
    }

    std::vector<std::wstring> PasswordStore::LoadPasswords()
    {
        std::vector<std::wstring> result;
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return result;

        DWORD type = 0;
        DWORD size = 0;
        if (RegQueryValueExW(hKey, kValName, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
            type == REG_MULTI_SZ && size >= sizeof(wchar_t))
        {
            std::wstring multi(size / sizeof(wchar_t), L'\0');
            if (RegQueryValueExW(hKey, kValName, nullptr, &type, reinterpret_cast<LPBYTE>(multi.data()), &size) == ERROR_SUCCESS)
            {
                std::unordered_set<std::wstring> seen;
                const wchar_t* p = multi.c_str();
                const wchar_t* end = multi.c_str() + multi.size();
                while (p < end && *p != L'\0')
                {
                    std::wstring b64(p);
                    p += b64.size() + 1;
                    std::wstring plain = DecryptFromBase64(b64);
                    if (!plain.empty() && seen.insert(plain).second)
                        result.push_back(std::move(plain));
                }
            }
        }

        RegCloseKey(hKey);
        return result;
    }

    void PasswordStore::SavePasswords(const std::vector<std::wstring>& passwords)
    {
        std::wstring multi;
        std::unordered_set<std::wstring> seen;
        for (const auto& pwd : passwords)
        {
            if (pwd.empty() || !seen.insert(pwd).second)
                continue;
            const std::wstring b64 = EncryptToBase64(pwd);
            if (!b64.empty())
            {
                multi.append(b64);
                multi.push_back(L'\0');
            }
        }
        multi.push_back(L'\0');

        HKEY hKey = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegPath, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS)
        {
            RegSetValueExW(
                hKey,
                kValName,
                0,
                REG_MULTI_SZ,
                reinterpret_cast<const BYTE*>(multi.data()),
                static_cast<DWORD>(multi.size() * sizeof(wchar_t)));
            RegCloseKey(hKey);
        }
    }

    void PasswordStore::ClearAll()
    {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegPath, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
        {
            RegDeleteValueW(hKey, kValName);
            RegCloseKey(hKey);
        }
    }

    std::wstring PasswordStore::TryFindWorkingPassword(
        const SevenZipInfo& info,
        const std::wstring& archivePath,
        const std::wstring& mcpArg,
        const std::wstring& sampleEntryPath)
    {
        const auto saved = LoadPasswords();
        for (const auto& pwd : saved)
        {
            std::wstring args = L"t -y -sccUTF-8 -mmt=on ";
            if (info.SupportsMcp() && !mcpArg.empty())
                args.append(mcpArg).push_back(L' ');
            args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(pwd)).append(L"\" ");
            args.append(L"-- \"").append(archivePath).push_back(L'"');
            if (!sampleEntryPath.empty())
                args.append(L" \"").append(sampleEntryPath).push_back(L'"');

            const auto res = SevenZipEngine::RunProcessCapture(info.cliPath, args);
            if (res.exitCode == 0)
                return pwd;
        }
        return {};
    }
}
