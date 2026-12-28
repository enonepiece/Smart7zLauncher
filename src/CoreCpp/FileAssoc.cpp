#include "FileAssoc.h"

#include "SevenZipEngine.h"

#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

namespace smart7z
{
    namespace
    {
        constexpr const wchar_t* kAppKeyName = L"Smart7zLauncher";
        constexpr const wchar_t* kCapabilitiesSubKey = L"Software\\Smart7zLauncher\\Capabilities";
        constexpr const wchar_t* kRegisteredAppsSubKey = L"Software\\RegisteredApplications";
        constexpr const wchar_t* kClassesSubKey = L"Software\\Classes";
        constexpr const wchar_t* kAppExeSubKey = L"Software\\Classes\\Applications\\Smart7zLauncher.exe";
        constexpr const wchar_t* kPackageFamilyPrefix = L"Smart7zLauncher.ShellExt";

        // Matches ResourceIds.h without creating a header dependency from CoreCpp -> LauncherCpp
        int GetIconResourceIdForExt(const std::wstring& cleanExt)
        {
            if (cleanExt == L"zip") return 201;
            if (cleanExt == L"7z")  return 202;
            if (cleanExt == L"rar") return 203;
            if (cleanExt == L"tar") return 204;
            if (cleanExt == L"gz")  return 205;
            if (cleanExt == L"xz")  return 206;
            if (cleanExt == L"bz2") return 207;
            if (cleanExt == L"iso") return 208;
            if (cleanExt == L"001") return 209;
            return 0;
        }

        bool ExtractRcDataToFile(int resId, const std::wstring& outPath)
        {
            HMODULE hMod = GetModuleHandleW(nullptr);
            HRSRC hRes = FindResourceW(hMod, MAKEINTRESOURCEW(resId), RT_RCDATA);
            if (!hRes)
                return false;
            HGLOBAL hData = LoadResource(hMod, hRes);
            if (!hData)
                return false;
            const void* ptr = LockResource(hData);
            const DWORD size = SizeofResource(hMod, hRes);
            if (!ptr || size == 0)
                return false;

            HANDLE hFile = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile == INVALID_HANDLE_VALUE)
                return false;
            DWORD written = 0;
            const BOOL ok = WriteFile(hFile, ptr, size, &written, nullptr);
            CloseHandle(hFile);
            return ok && written == size;
        }

        void SetRegString(HKEY root, const std::wstring& subKey, const wchar_t* name, const std::wstring& value)
        {
            HKEY hKey = nullptr;
            if (RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS)
            {
                RegSetValueExW(hKey, name, 0, REG_SZ,
                    reinterpret_cast<const BYTE*>(value.c_str()),
                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
                RegCloseKey(hKey);
            }
        }

        std::wstring GetRegString(HKEY root, const std::wstring& subKey, const wchar_t* name)
        {
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(root, subKey.c_str(), 0, KEY_READ, &hKey) != ERROR_SUCCESS)
                return {};
            DWORD type = 0, size = 0;
            std::wstring out;
            if (RegQueryValueExW(hKey, name, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
                type == REG_SZ && size >= sizeof(wchar_t))
            {
                out.resize(size / sizeof(wchar_t));
                if (RegQueryValueExW(hKey, name, nullptr, &type, reinterpret_cast<LPBYTE>(out.data()), &size) == ERROR_SUCCESS)
                {
                    while (!out.empty() && out.back() == L'\0') out.pop_back();
                }
                else
                {
                    out.clear();
                }
            }
            RegCloseKey(hKey);
            return out;
        }

        std::wstring CleanExt(const std::wstring& ext)
        {
            std::wstring s = ToLowerAscii(ext);
            while (!s.empty() && s.front() == L'.') s.erase(s.begin());
            return s;
        }

        void RegisterProgId(const std::wstring& progId, const std::wstring& friendlyName, const std::wstring& iconSpec, const std::wstring& exePath)
        {
            const std::wstring base = std::wstring(kClassesSubKey) + L"\\" + progId;
            SetRegString(HKEY_CURRENT_USER, base, nullptr, friendlyName);
            SetRegString(HKEY_CURRENT_USER, base + L"\\DefaultIcon", nullptr, iconSpec);

            SetRegString(HKEY_CURRENT_USER, base + L"\\shell\\open", nullptr, L"以 Smart7zLauncher 檢視");
            SetRegString(HKEY_CURRENT_USER, base + L"\\shell\\open", L"Icon", L"\"" + exePath + L"\",0");
            SetRegString(HKEY_CURRENT_USER, base + L"\\shell\\open\\command", nullptr, L"\"" + exePath + L"\" --view \"%1\"");

            SetRegString(HKEY_CURRENT_USER, base + L"\\shell\\smart_extract", nullptr, L"智慧解壓縮 (Smart7z)");
            SetRegString(HKEY_CURRENT_USER, base + L"\\shell\\smart_extract", L"Icon", L"\"" + exePath + L"\",0");
            SetRegString(HKEY_CURRENT_USER, base + L"\\shell\\smart_extract\\command", nullptr, L"\"" + exePath + L"\" \"%1\"");
        }

        void CleanupExtensionKey(const std::wstring& ext)
        {
            const std::wstring extKeyPath = std::wstring(kClassesSubKey) + L"\\" + ext;
            const std::wstring extProgId = FileAssoc::GetProgIdForExtension(ext);
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, extKeyPath.c_str(), 0, KEY_READ | KEY_WRITE, &hKey) == ERROR_SUCCESS)
            {
                const std::wstring cur = GetRegString(HKEY_CURRENT_USER, extKeyPath, nullptr);
                if (EqualsIgnoreCase(cur, FileAssoc::kLegacyProgId) || EqualsIgnoreCase(cur, extProgId))
                {
                    RegDeleteValueW(hKey, nullptr);
                }
                RegCloseKey(hKey);
            }

            HKEY hOwp = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, (extKeyPath + L"\\OpenWithProgids").c_str(), 0, KEY_SET_VALUE, &hOwp) == ERROR_SUCCESS)
            {
                RegDeleteValueW(hOwp, FileAssoc::kLegacyProgId);
                RegDeleteValueW(hOwp, extProgId.c_str());
                RegCloseKey(hOwp);
            }
        }

        bool RunElevatedPowerShell(const std::wstring& scriptContent, HWND owner)
        {
            wchar_t tempDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tempDir);
            const std::wstring ps1Path = std::wstring(tempDir) + L"Smart7zMenu_" + std::to_wstring(GetTickCount64()) + L".ps1";

            // Write UTF-8 with BOM for Windows PowerShell 5.1
            std::string body = "\xEF\xBB\xBF" + WideToUtf8(scriptContent);
            HANDLE h = CreateFileW(ps1Path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
                return false;
            DWORD written = 0;
            WriteFile(h, body.data(), static_cast<DWORD>(body.size()), &written, nullptr);
            CloseHandle(h);

            const std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -File \"" + ps1Path + L"\"";
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.hwnd = owner;
            sei.lpVerb = L"runas";
            sei.lpFile = L"powershell.exe";
            sei.lpParameters = params.c_str();
            sei.nShow = SW_HIDE;

            bool ok = false;
            if (ShellExecuteExW(&sei) && sei.hProcess)
            {
                WaitForSingleObject(sei.hProcess, 120000);
                DWORD exitCode = 1;
                GetExitCodeProcess(sei.hProcess, &exitCode);
                CloseHandle(sei.hProcess);
                ok = (exitCode == 0);
            }
            DeleteFileW(ps1Path.c_str());
            return ok;
        }
    }

    const std::vector<std::wstring>& FileAssoc::SupportedExtensions()
    {
        static const std::vector<std::wstring> kExts = {
            L".zip", L".7z", L".rar", L".tar", L".gz", L".xz", L".bz2", L".iso", L".001"
        };
        return kExts;
    }

    std::wstring FileAssoc::GetProgIdForExtension(const std::wstring& ext)
    {
        const std::wstring c = CleanExt(ext);
        if (c.empty())
            return kLegacyProgId;
        return std::wstring(kLegacyProgId) + L"." + c;
    }

    std::wstring FileAssoc::GetFriendlyNameForExtension(const std::wstring& ext)
    {
        const std::wstring c = CleanExt(ext);
        if (c == L"zip") return L"ZIP 壓縮檔 (Smart7z)";
        if (c == L"7z")  return L"7Z 壓縮檔 (Smart7z)";
        if (c == L"rar") return L"RAR 壓縮檔 (Smart7z)";
        if (c == L"tar") return L"TAR 封存檔 (Smart7z)";
        if (c == L"gz")  return L"GZ 壓縮檔 (Smart7z)";
        if (c == L"xz")  return L"XZ 壓縮檔 (Smart7z)";
        if (c == L"bz2") return L"BZ2 壓縮檔 (Smart7z)";
        if (c == L"iso") return L"ISO 光碟映像檔 (Smart7z)";
        if (c == L"001") return L"分卷壓縮檔 (Smart7z)";
        return ToLowerAscii(c) + L" 壓縮檔 (Smart7z)";
    }

    std::wstring FileAssoc::GetIconsDirectory()
    {
        wchar_t localApp[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localApp)))
        {
            return std::wstring(localApp) + L"\\Smart7zLauncher\\Icons";
        }
        return {};
    }

    void FileAssoc::RegisterAssociations(const std::vector<std::wstring>& extensions, const std::wstring& exePath)
    {
        if (exePath.empty())
            return;

        std::unordered_set<std::wstring> selected;
        for (const auto& e : extensions)
        {
            std::wstring norm = ToLowerAscii(e);
            if (!norm.empty() && norm.front() != L'.')
                norm.insert(norm.begin(), L'.');
            if (!norm.empty())
                selected.insert(norm);
        }

        // Legacy fallback ProgID
        RegisterProgId(kLegacyProgId, L"Smart7zLauncher 壓縮檔", L"\"" + exePath + L"\",0", exePath);

        const std::wstring iconsDir = GetIconsDirectory();
        if (!iconsDir.empty())
        {
            std::error_code ec;
            fs::create_directories(iconsDir, ec);
        }

        // Per-extension ProgIDs & icons
        for (const auto& ext : selected)
        {
            const std::wstring clean = CleanExt(ext);
            const std::wstring extProgId = GetProgIdForExtension(ext);
            std::wstring iconSpec = L"\"" + exePath + L"\",0";
            const int resId = GetIconResourceIdForExt(clean);
            if (resId > 0 && !iconsDir.empty())
            {
                const std::wstring icoPath = iconsDir + L"\\" + clean + L".ico";
                if (ExtractRcDataToFile(resId, icoPath) || FileExistsW(icoPath))
                    iconSpec = L"\"" + icoPath + L"\",0";
            }
            RegisterProgId(extProgId, GetFriendlyNameForExtension(ext), iconSpec, exePath);
        }

        // Applications\Smart7zLauncher.exe
        SetRegString(HKEY_CURRENT_USER, kAppExeSubKey, L"FriendlyAppName", L"Smart7zLauncher");
        SetRegString(HKEY_CURRENT_USER, std::wstring(kAppExeSubKey) + L"\\DefaultIcon", nullptr, L"\"" + exePath + L"\",0");
        SetRegString(HKEY_CURRENT_USER, std::wstring(kAppExeSubKey) + L"\\shell\\open\\command", nullptr, L"\"" + exePath + L"\" --view \"%1\"");
        RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kAppExeSubKey) + L"\\SupportedTypes").c_str());
        for (const auto& ext : selected)
        {
            SetRegString(HKEY_CURRENT_USER, std::wstring(kAppExeSubKey) + L"\\SupportedTypes", ext.c_str(), L"");
        }

        // Capabilities & RegisteredApplications
        RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kCapabilitiesSubKey) + L"\\FileAssociations").c_str());
        SetRegString(HKEY_CURRENT_USER, kCapabilitiesSubKey, L"ApplicationName", L"Smart7zLauncher");
        SetRegString(HKEY_CURRENT_USER, kCapabilitiesSubKey, L"ApplicationDescription", L"Windows 11 智慧解壓縮與壓縮檔內容檢視工具");
        for (const auto& ext : selected)
        {
            SetRegString(HKEY_CURRENT_USER, std::wstring(kCapabilitiesSubKey) + L"\\FileAssociations", ext.c_str(), GetProgIdForExtension(ext));
        }
        SetRegString(HKEY_CURRENT_USER, kRegisteredAppsSubKey, kAppKeyName, kCapabilitiesSubKey);

        // Per-extension default + OpenWithProgids
        for (const auto& ext : SupportedExtensions())
        {
            const std::wstring extProgId = GetProgIdForExtension(ext);
            const std::wstring extKey = std::wstring(kClassesSubKey) + L"\\" + ext;
            if (selected.count(ext) > 0)
            {
                SetRegString(HKEY_CURRENT_USER, extKey, nullptr, extProgId);
                SetRegString(HKEY_CURRENT_USER, extKey + L"\\OpenWithProgids", extProgId.c_str(), L"");
            }
            else
            {
                CleanupExtensionKey(ext);
                RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kClassesSubKey) + L"\\" + extProgId).c_str());
            }
        }

        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    void FileAssoc::UnregisterAll()
    {
        for (const auto& ext : SupportedExtensions())
        {
            CleanupExtensionKey(ext);
            RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kClassesSubKey) + L"\\" + GetProgIdForExtension(ext)).c_str());
        }
        RegDeleteTreeW(HKEY_CURRENT_USER, (std::wstring(kClassesSubKey) + L"\\" + kLegacyProgId).c_str());
        RegDeleteTreeW(HKEY_CURRENT_USER, kAppExeSubKey);
        RegDeleteTreeW(HKEY_CURRENT_USER, kCapabilitiesSubKey);

        HKEY hRegApps = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegisteredAppsSubKey, 0, KEY_SET_VALUE, &hRegApps) == ERROR_SUCCESS)
        {
            RegDeleteValueW(hRegApps, kAppKeyName);
            RegCloseKey(hRegApps);
        }

        const std::wstring iconsDir = GetIconsDirectory();
        if (!iconsDir.empty() && DirectoryExistsW(iconsDir))
        {
            std::error_code ec;
            fs::remove_all(iconsDir, ec);
        }

        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    std::unordered_set<std::wstring> FileAssoc::GetRegisteredExtensions()
    {
        std::unordered_set<std::wstring> result;
        const std::wstring faPath = std::wstring(kCapabilitiesSubKey) + L"\\FileAssociations";
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, faPath.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS)
        {
            DWORD idx = 0;
            wchar_t valName[128]{};
            DWORD nameLen = 128;
            DWORD type = 0;
            wchar_t data[256]{};
            DWORD dataBytes = sizeof(data);
            while (RegEnumValueW(hKey, idx++, valName, &nameLen, nullptr, &type, reinterpret_cast<LPBYTE>(data), &dataBytes) == ERROR_SUCCESS)
            {
                if (type == REG_SZ)
                {
                    const std::wstring ext = ToLowerAscii(valName);
                    const std::wstring prog = data;
                    if (EqualsIgnoreCase(prog, kLegacyProgId) || EqualsIgnoreCase(prog, GetProgIdForExtension(ext)))
                        result.insert(ext);
                }
                nameLen = 128;
                dataBytes = sizeof(data);
            }
            RegCloseKey(hKey);
        }
        return result;
    }

    void FileAssoc::OpenWindowsDefaultAppsSettings()
    {
        const std::wstring url = std::wstring(L"ms-settings:defaultapps?registeredAppUser=") + kAppKeyName;
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        {
            ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    bool FileAssoc::IsWin11ContextMenuRegistered()
    {
        const std::wstring cmd = L"-NoProfile -NonInteractive -Command \"if (Get-AppxPackage -Name '" +
            std::wstring(kPackageFamilyPrefix) + L"' -ErrorAction SilentlyContinue) { exit 0 } else { exit 1 }\"";
        const auto res = SevenZipEngine::RunProcessCapture(L"powershell.exe", cmd);
        return res.exitCode == 0;
    }

    bool FileAssoc::InstallWin11ContextMenuInteractive(HWND owner)
    {
        wchar_t exeBuf[MAX_PATH * 2]{};
        GetModuleFileNameW(nullptr, exeBuf, MAX_PATH * 2);
        const std::wstring distDir = GetParentDir(exeBuf);
        const std::wstring shellDll = distDir + L"\\Smart7zShellExt.dll";
        if (!FileExistsW(shellDll))
        {
            MessageBoxW(owner, L"找不到同目錄下的 Smart7zShellExt.dll，無法註冊 Windows 11 右鍵選單。", L"錯誤", MB_OK | MB_ICONERROR);
            return false;
        }

        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempDir);
        const std::wstring stageDir = std::wstring(tempDir) + L"Smart7zSparseStage";
        const std::wstring assetsDir = stageDir + L"\\Assets";
        std::error_code ec;
        fs::remove_all(stageDir, ec);
        fs::create_directories(assetsDir, ec);

        const bool extracted =
            ExtractRcDataToFile(301, stageDir + L"\\AppxManifest.xml") &&
            ExtractRcDataToFile(302, assetsDir + L"\\StoreLogo.png") &&
            ExtractRcDataToFile(303, assetsDir + L"\\Square44x44Logo.png") &&
            ExtractRcDataToFile(304, assetsDir + L"\\Square150x150Logo.png");

        if (!extracted)
        {
            MessageBoxW(owner, L"釋出 Sparse Package 內嵌資源失敗。", L"錯誤", MB_OK | MB_ICONERROR);
            return false;
        }

        const std::wstring msixPath = std::wstring(tempDir) + L"Smart7zSparse.msix";
        const std::wstring psScript =
            L"$ErrorActionPreference = 'Stop'\n"
            L"$stage = '" + stageDir + L"'\n"
            L"$msix = '" + msixPath + L"'\n"
            L"$extLoc = '" + distDir + L"'\n"
            L"$sdkRoot = 'C:\\Program Files (x86)\\Windows Kits\\10\\bin'\n"
            L"$makeappx = Get-ChildItem $sdkRoot -Recurse -Filter 'makeappx.exe' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -like '*\\x64\\*' } | Sort-Object FullName -Descending | Select-Object -First 1\n"
            L"$signtool = Get-ChildItem $sdkRoot -Recurse -Filter 'signtool.exe' -ErrorAction SilentlyContinue | Where-Object { $_.FullName -like '*\\x64\\*' } | Sort-Object FullName -Descending | Select-Object -First 1\n"
            L"if (-not $makeappx -or -not $signtool) { throw 'Windows SDK makeappx/signtool not found' }\n"
            L"$cert = Get-ChildItem Cert:\\LocalMachine\\My | Where-Object { $_.Subject -eq 'CN=Smart7zLauncherDev' } | Select-Object -First 1\n"
            L"if (-not $cert) { $cert = New-SelfSignedCertificate -Type Custom -Subject 'CN=Smart7zLauncherDev' -KeyUsage DigitalSignature -CertStoreLocation 'Cert:\\LocalMachine\\My' -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3','2.5.29.19={text}') }\n"
            L"$cer = Join-Path $env:TEMP 'Smart7zLauncherDev.cer'\n"
            L"Export-Certificate -Cert $cert -FilePath $cer -Force | Out-Null\n"
            L"Import-Certificate -FilePath $cer -CertStoreLocation 'Cert:\\LocalMachine\\TrustedPeople' | Out-Null\n"
            L"if (Test-Path $msix) { Remove-Item $msix -Force }\n"
            L"& $makeappx.FullName pack /d $stage /p $msix /nv /o | Out-Null\n"
            L"& $signtool.FullName sign /fd SHA256 /sha1 $cert.Thumbprint $msix | Out-Null\n"
            L"Get-AppxPackage -Name 'Smart7zLauncher.ShellExt' -ErrorAction SilentlyContinue | Remove-AppxPackage -ErrorAction SilentlyContinue\n"
            L"Add-AppxPackage -Path $msix -ExternalLocation $extLoc\n"
            L"Remove-Item $cer -Force -ErrorAction SilentlyContinue\n";

        const bool ok = RunElevatedPowerShell(psScript, owner);
        fs::remove_all(stageDir, ec);
        if (ok)
        {
            MessageBoxW(owner, L"已成功註冊 Windows 11 原生右鍵選單（Smart7z）！\n若未立即出現，請重新啟動檔案總管或至「設定 → 個人化 → 右鍵選單」開啟顯示。", L"安裝成功", MB_OK | MB_ICONINFORMATION);
        }
        return ok;
    }

    bool FileAssoc::UninstallWin11ContextMenuInteractive(HWND owner)
    {
        const std::wstring psScript =
            L"Get-AppxPackage -Name 'Smart7zLauncher.ShellExt' -ErrorAction SilentlyContinue | Remove-AppxPackage -ErrorAction SilentlyContinue\n"
            L"Get-ChildItem Cert:\\LocalMachine\\TrustedPeople | Where-Object { $_.Subject -eq 'CN=Smart7zLauncherDev' } | Remove-Item -ErrorAction SilentlyContinue\n";
        const bool ok = RunElevatedPowerShell(psScript, owner);
        if (ok)
        {
            MessageBoxW(owner, L"已移除 Windows 11 原生右鍵選單。", L"移除完成", MB_OK | MB_ICONINFORMATION);
        }
        return ok;
    }
}
