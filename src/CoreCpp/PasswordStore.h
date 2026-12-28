#pragma once

#include "CoreTypes.h"

namespace smart7z
{
    class PasswordStore
    {
    public:
        static std::vector<std::wstring> LoadPasswords();
        static void SavePasswords(const std::vector<std::wstring>& passwords);
        static void ClearAll();

        static std::wstring TryFindWorkingPassword(
            const SevenZipInfo& info,
            const std::wstring& archivePath,
            const std::wstring& mcpArg,
            const std::wstring& sampleEntryPath = L"");

        // Exposed for unit testing DPAPI round-trip without touching HKCU
        static std::wstring EncryptToBase64(const std::wstring& plainText);
        static std::wstring DecryptFromBase64(const std::wstring& base64Cipher);
    };
}
