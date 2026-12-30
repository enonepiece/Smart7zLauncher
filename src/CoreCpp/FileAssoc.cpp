#include "FileAssoc.h"

#include "SevenZipEngine.h"

#include <shlobj.h>
#include <shellapi.h>
#include <objbase.h>
#include <wincrypt.h>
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

        std::wstring GetStartMenuShortcutPath()
        {
            PWSTR folder = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &folder)) || !folder)
                return {};
            std::wstring path = std::wstring(folder) + L"\\Smart7zLauncher.lnk";
            CoTaskMemFree(folder);
            return path;
        }

        void CreateStartMenuShortcut(const std::wstring& exePath)
        {
            const std::wstring lnkPath = GetStartMenuShortcutPath();
            if (lnkPath.empty() || exePath.empty())
                return;

            const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            const bool needUninit = SUCCEEDED(hrInit);

            IShellLinkW* psl = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&psl))) && psl)
            {
                psl->SetPath(exePath.c_str());
                psl->SetWorkingDirectory(GetParentDir(exePath).c_str());
                psl->SetIconLocation(exePath.c_str(), 0);
                psl->SetDescription(L"Smart7zLauncher - Windows 11 智慧解壓縮啟動器");

                IPersistFile* ppf = nullptr;
                if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf))) && ppf)
                {
                    ppf->Save(lnkPath.c_str(), TRUE);
                    ppf->Release();
                }
                psl->Release();
            }

            if (needUninit)
                CoUninitialize();
        }

        void RemoveStartMenuShortcut()
        {
            const std::wstring lnkPath = GetStartMenuShortcutPath();
            if (lnkPath.empty())
                return;
            std::error_code ec;
            fs::remove(lnkPath, ec);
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

        std::wstring EscapePsSingleQuoted(const std::wstring& value)
        {
            std::wstring out;
            out.reserve(value.size());
            for (wchar_t ch : value)
            {
                if (ch == L'\'')
                    out.append(L"''");
                else
                    out.push_back(ch);
            }
            return out;
        }

        std::wstring ReadUtf8FileTrimmed(const std::wstring& path)
        {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE)
                return {};
            LARGE_INTEGER sz{};
            std::string raw;
            if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0 && sz.QuadPart < 1024 * 1024)
            {
                raw.resize(static_cast<size_t>(sz.QuadPart));
                DWORD read = 0;
                if (!ReadFile(h, raw.data(), static_cast<DWORD>(raw.size()), &read, nullptr))
                    raw.clear();
                else
                    raw.resize(read);
            }
            CloseHandle(h);

            // Strip UTF-8 BOM if present
            if (raw.size() >= 3 &&
                static_cast<unsigned char>(raw[0]) == 0xEF &&
                static_cast<unsigned char>(raw[1]) == 0xBB &&
                static_cast<unsigned char>(raw[2]) == 0xBF)
            {
                raw.erase(0, 3);
            }

            std::wstring w = Utf8ToWide(raw);
            while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n' || w.back() == L' ' || w.back() == L'\t'))
                w.pop_back();
            return w;
        }

        void RestartExplorer()
        {
            SHELLEXECUTEINFOW sei{};
            sei.cbSize = sizeof(sei);
            sei.fMask = SEE_MASK_NOCLOSEPROCESS;
            sei.lpFile = L"taskkill.exe";
            sei.lpParameters = L"/F /IM explorer.exe /IM SearchHost.exe /IM StartMenuExperienceHost.exe";
            sei.nShow = SW_HIDE;
            if (ShellExecuteExW(&sei) && sei.hProcess)
            {
                WaitForSingleObject(sei.hProcess, 10000);
                CloseHandle(sei.hProcess);
            }
            ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
        }

        bool RunElevatedPowerShell(const std::wstring& scriptContent, HWND owner, std::wstring& outError, bool& outCancelled)
        {
            outError.clear();
            outCancelled = false;

            wchar_t tempDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tempDir);
            GUID guid{};
            wchar_t guidStr[64]{};
            if (SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, guidStr, 64) > 0)
            {
                // Keep alphanumeric/dash only for clean filename
            }
            else
            {
                swprintf_s(guidStr, L"%llu", GetTickCount64());
            }
            const std::wstring errLogPath = std::wstring(tempDir) + L"Smart7zMenuErr_" + guidStr + L".txt";

            const std::wstring wrapped =
                L"$ErrorActionPreference = 'Stop'\n"
                L"try {\n" +
                scriptContent +
                L"\n} catch {\n"
                L"  $_.Exception.Message | Out-File -FilePath '" + EscapePsSingleQuoted(errLogPath) + L"' -Encoding UTF8\n"
                L"  exit 1\n"
                L"}\n";

            // Encode UTF-16LE script as Base64 for -EncodedCommand (avoids writable .ps1 TOCTOU in %TEMP%)
            DWORD b64Len = 0;
            const auto* rawBytes = reinterpret_cast<const BYTE*>(wrapped.data());
            const DWORD rawLen = static_cast<DWORD>(wrapped.size() * sizeof(wchar_t));
            if (!CryptBinaryToStringW(rawBytes, rawLen, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &b64Len) || b64Len == 0)
            {
                outError = L"無法編碼 PowerShell 指令。";
                return false;
            }
            std::wstring encodedCmd(b64Len, L'\0');
            if (!CryptBinaryToStringW(rawBytes, rawLen, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encodedCmd.data(), &b64Len))
            {
                outError = L"無法編碼 PowerShell 指令。";
                return false;
            }
            while (!encodedCmd.empty() && encodedCmd.back() == L'\0')
                encodedCmd.pop_back();

            const std::wstring params = L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -EncodedCommand " + encodedCmd;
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
                const bool hasOwner = (owner != nullptr && IsWindow(owner));
                if (hasOwner) EnableWindow(owner, FALSE);
                HCURSOR oldCur = SetCursor(LoadCursorW(nullptr, IDC_WAIT));

                constexpr ULONGLONG kTimeoutMs = 120000;
                const ULONGLONG startTick = GetTickCount64();
                while (true)
                {
                    const ULONGLONG elapsed = GetTickCount64() - startTick;
                    if (elapsed >= kTimeoutMs) break;
                    const DWORD remaining = static_cast<DWORD>(kTimeoutMs - elapsed);
                    const DWORD waitRes = MsgWaitForMultipleObjects(1, &sei.hProcess, FALSE, remaining, QS_ALLINPUT);
                    if (waitRes == WAIT_OBJECT_0)
                        break;
                    if (waitRes == WAIT_OBJECT_0 + 1)
                    {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                        {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        continue;
                    }
                    break;
                }

                SetCursor(oldCur);
                if (hasOwner && IsWindow(owner))
                {
                    EnableWindow(owner, TRUE);
                    SetForegroundWindow(owner);
                }

                DWORD exitCode = STILL_ACTIVE;
                GetExitCodeProcess(sei.hProcess, &exitCode);
                CloseHandle(sei.hProcess);
                ok = (exitCode == 0);
                if (!ok)
                {
                    if (exitCode == STILL_ACTIVE)
                    {
                        outError = L"操作逾時，請稍後再試或重新啟動檔案總管後再試。";
                    }
                    else
                    {
                        outError = ReadUtf8FileTrimmed(errLogPath);
                        if (outError.empty())
                            outError = L"PowerShell 執行失敗（結束代碼：" + std::to_wstring(exitCode) + L"）。";
                    }
                }
            }
            else
            {
                const DWORD err = GetLastError();
                if (err == ERROR_CANCELLED)
                    outCancelled = true;
                else
                    outError = L"無法啟動系統管理員權限 PowerShell（錯誤代碼：" + std::to_wstring(err) + L"）。";
            }

            DeleteFileW(errLogPath.c_str());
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
        const wchar_t* kPackagesSubKey =
            L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages";
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kPackagesSubKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return false;

        const std::wstring prefix = ToLowerAscii(std::wstring(kPackageFamilyPrefix) + L"_");
        bool found = false;
        DWORD idx = 0;
        wchar_t nameBuf[512]{};
        DWORD nameLen = 512;
        while (RegEnumKeyExW(hKey, idx++, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS)
        {
            const std::wstring lower = ToLowerAscii(std::wstring(nameBuf, nameLen));
            if (lower.rfind(prefix, 0) == 0)
            {
                found = true;
                break;
            }
            nameLen = 512;
        }
        RegCloseKey(hKey);
        return found;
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

        auto extractAllAssets = [&](const std::wstring& targetDir) -> bool {
            // Only emit 256px/300px master PNGs so Windows 11 Search never picks 32/48px and upscales
            return ExtractRcDataToFile(302, targetDir + L"\\StoreLogo.png") &&
                   ExtractRcDataToFile(303, targetDir + L"\\Square44x44Logo.png") &&
                   ExtractRcDataToFile(303, targetDir + L"\\Square44x44Logo.scale-100.png") &&
                   ExtractRcDataToFile(303, targetDir + L"\\Square44x44Logo.scale-150.png") &&
                   ExtractRcDataToFile(303, targetDir + L"\\Square44x44Logo.scale-200.png") &&
                   ExtractRcDataToFile(303, targetDir + L"\\Square44x44Logo.targetsize-256.png") &&
                   ExtractRcDataToFile(303, targetDir + L"\\Square44x44Logo.targetsize-256_altform-unplated.png") &&
                   ExtractRcDataToFile(304, targetDir + L"\\Square150x150Logo.png") &&
                   ExtractRcDataToFile(304, targetDir + L"\\Square150x150Logo.scale-150.png") &&
                   ExtractRcDataToFile(304, targetDir + L"\\Square150x150Logo.scale-200.png");
        };

        const bool extracted =
            ExtractRcDataToFile(301, stageDir + L"\\AppxManifest.xml") &&
            extractAllAssets(assetsDir);

        if (!extracted)
        {
            MessageBoxW(owner, L"釋出 Sparse Package 內嵌資源失敗。", L"錯誤", MB_OK | MB_ICONERROR);
            return false;
        }

        // Also deploy Assets next to Smart7zLauncher.exe (ExternalLocation) so Start Menu / Search can resolve icons
        const std::wstring distAssetsDir = distDir + L"\\Assets";
        fs::remove_all(distAssetsDir, ec);
        ec.clear();
        fs::create_directories(distAssetsDir, ec);
        if (!ec)
        {
            extractAllAssets(distAssetsDir);
        }

        const std::wstring msixPath = std::wstring(tempDir) + L"Smart7zSparse.msix";
        const std::wstring sDir = EscapePsSingleQuoted(stageDir);
        const std::wstring mPath = EscapePsSingleQuoted(msixPath);
        const std::wstring extLoc = EscapePsSingleQuoted(distDir);

        const std::wstring psScript =
            L"$SdkBinRoot = 'C:\\Program Files (x86)\\Windows Kits\\10\\bin'\n"
            L"if (-not (Test-Path $SdkBinRoot)) {\n"
            L"    throw '找不到 Windows SDK 工具目錄 (Windows Kits\\10\\bin)。'\n"
            L"}\n"
            L"$ValidSdk = Get-ChildItem -Path $SdkBinRoot -Directory |\n"
            L"    Where-Object { $_.Name -match '^\\d+\\.\\d+\\.\\d+\\.\\d+$' } |\n"
            L"    ForEach-Object {\n"
            L"        $m = Join-Path $_.FullName 'x64\\makeappx.exe'\n"
            L"        $s = Join-Path $_.FullName 'x64\\signtool.exe'\n"
            L"        if ((Test-Path $m) -and (Test-Path $s)) {\n"
            L"            [PSCustomObject]@{ Version = [Version]$_.Name; MakeAppx = $m; SignTool = $s }\n"
            L"        }\n"
            L"    } |\n"
            L"    Sort-Object Version -Descending |\n"
            L"    Select-Object -First 1\n"
            L"if (-not $ValidSdk) {\n"
            L"    throw '找不到同時包含 x64\\makeappx.exe 與 x64\\signtool.exe 的 Windows SDK 版本。'\n"
            L"}\n"
            L"$Cert = Get-ChildItem -Path 'Cert:\\CurrentUser\\My' |\n"
            L"    Where-Object { $_.Subject -eq 'CN=Smart7zLauncherDev' -and $_.NotAfter -gt (Get-Date).AddDays(1) } |\n"
            L"    Sort-Object NotAfter -Descending |\n"
            L"    Select-Object -First 1\n"
            L"if (-not $Cert) {\n"
            L"    $Cert = New-SelfSignedCertificate -Type Custom -Subject 'CN=Smart7zLauncherDev' -KeyUsage DigitalSignature -FriendlyName 'Smart7zLauncher Dev Signing Certificate' -CertStoreLocation 'Cert:\\CurrentUser\\My' -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3','2.5.29.19={text}')\n"
            L"}\n"
            L"$Trusted = Get-ChildItem -Path 'Cert:\\LocalMachine\\TrustedPeople' -ErrorAction SilentlyContinue |\n"
            L"    Where-Object { $_.Thumbprint -eq $Cert.Thumbprint }\n"
            L"if (-not $Trusted) {\n"
            L"    $TempCer = Join-Path $env:TEMP 'Smart7zLauncherDev.cer'\n"
            L"    Export-Certificate -Cert $Cert -FilePath $TempCer -Force | Out-Null\n"
            L"    try {\n"
            L"        Import-Certificate -FilePath $TempCer -CertStoreLocation 'Cert:\\LocalMachine\\TrustedPeople' | Out-Null\n"
            L"    } finally {\n"
            L"        Remove-Item -Path $TempCer -Force -ErrorAction SilentlyContinue\n"
            L"    }\n"
            L"}\n"
            L"$MakePri = Join-Path (Split-Path $ValidSdk.MakeAppx) 'makepri.exe'\n"
            L"if (Test-Path $MakePri) {\n"
            L"    $priCfg = Join-Path $env:TEMP 'Smart7zPriConfig.xml'\n"
            L"    & $MakePri createconfig /cf $priCfg /dq zh-TW /o | Out-Null\n"
            L"    (Get-Content $priCfg -Raw) -replace '(?s)<packaging>.*?</packaging>', '' | Set-Content $priCfg -Encoding UTF8\n"
            L"    $outPri = & $MakePri new /pr '" + sDir + L"' /cf $priCfg /mn '" + sDir + L"\\AppxManifest.xml' /of '" + sDir + L"\\resources.pri' /o 2>&1\n"
            L"    Remove-Item $priCfg -Force -ErrorAction SilentlyContinue\n"
            L"    if ($LASTEXITCODE -ne 0) {\n"
            L"        throw ('makepri.exe 建立資源索引失敗：' + ($outPri -join \"`n\"))\n"
            L"    }\n"
            L"}\n"
            L"$outPack = & $ValidSdk.MakeAppx pack /d '" + sDir + L"' /p '" + mPath + L"' /nv /o 2>&1\n"
            L"if ($LASTEXITCODE -ne 0) {\n"
            L"    throw ('makeappx.exe 打包失敗：' + ($outPack -join \"`n\"))\n"
            L"}\n"
            L"$outSign = & $ValidSdk.SignTool sign /fd SHA256 /sha1 $Cert.Thumbprint /s My '" + mPath + L"' 2>&1\n"
            L"if ($LASTEXITCODE -ne 0) {\n"
            L"    throw ('signtool.exe 簽章失敗：' + ($outSign -join \"`n\"))\n"
            L"}\n"
            L"Get-Process -Name 'dllhost' -ErrorAction SilentlyContinue | ForEach-Object {\n"
            L"    try {\n"
            L"        if ($_.Modules | Where-Object { $_.ModuleName -ieq 'Smart7zShellExt.dll' }) {\n"
            L"            Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue\n"
            L"        }\n"
            L"    } catch {}\n"
            L"}\n"
            L"$Existing = Get-AppxPackage -Name 'Smart7zLauncher.ShellExt' -ErrorAction SilentlyContinue\n"
            L"if ($Existing) {\n"
            L"    Remove-AppxPackage -Package $Existing.PackageFullName\n"
            L"}\n"
            L"Add-AppxPackage -Path '" + mPath + L"' -ExternalLocation '" + extLoc + L"'\n";

        std::wstring errMsg;
        bool cancelled = false;
        const bool ok = RunElevatedPowerShell(psScript, owner, errMsg, cancelled);
        fs::remove_all(stageDir, ec);
        if (!ok)
        {
            if (!cancelled)
            {
                const std::wstring text = L"安裝 Windows 11 第一層右鍵選單失敗：\n\n" + errMsg;
                MessageBoxW(owner, text.c_str(), L"Smart7zLauncher - 安裝失敗", MB_OK | MB_ICONERROR);
            }
            return false;
        }

        CreateStartMenuShortcut(exeBuf);

        const int reply = MessageBoxW(
            owner,
            L"Windows 11 第一層右鍵選單（Sparse Package）已註冊成功！\n\n是否立即重新啟動檔案總管 (explorer.exe) 以立即套用？",
            L"Smart7zLauncher - 安裝完成",
            MB_YESNO | MB_ICONINFORMATION);
        if (reply == IDYES)
        {
            RestartExplorer();
        }
        return true;
    }

    bool FileAssoc::UninstallWin11ContextMenuInteractive(HWND owner)
    {
        const std::wstring psScript =
            L"Get-Process -Name 'dllhost' -ErrorAction SilentlyContinue | ForEach-Object {\n"
            L"    try {\n"
            L"        if ($_.Modules | Where-Object { $_.ModuleName -ieq 'Smart7zShellExt.dll' }) {\n"
            L"            Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue\n"
            L"        }\n"
            L"    } catch {}\n"
            L"}\n"
            L"Get-AppxPackage -Name 'Smart7zLauncher.ShellExt' -ErrorAction SilentlyContinue | Remove-AppxPackage -ErrorAction SilentlyContinue\n"
            L"Get-ChildItem Cert:\\LocalMachine\\TrustedPeople -ErrorAction SilentlyContinue | Where-Object { $_.Subject -eq 'CN=Smart7zLauncherDev' } | Remove-Item -Confirm:$false -ErrorAction SilentlyContinue\n";

        std::wstring errMsg;
        bool cancelled = false;
        const bool ok = RunElevatedPowerShell(psScript, owner, errMsg, cancelled);
        if (!ok)
        {
            if (!cancelled)
            {
                const std::wstring text = L"移除 Windows 11 第一層右鍵選單失敗：\n\n" + errMsg;
                MessageBoxW(owner, text.c_str(), L"Smart7zLauncher - 移除失敗", MB_OK | MB_ICONERROR);
            }
            return false;
        }

        RemoveStartMenuShortcut();

        MessageBoxW(
            owner,
            L"已乾淨移除 Windows 11 第一層右鍵選單與測試憑證。\n\n若 DLL 仍被檔案總管載入，重新啟動檔案總管後即可完全釋放。",
            L"Smart7zLauncher - 移除完成",
            MB_OK | MB_ICONINFORMATION);
        return true;
    }
}
