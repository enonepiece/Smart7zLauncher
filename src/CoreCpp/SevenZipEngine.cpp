#include "SevenZipEngine.h"

#include "UiSettings.h"
#include "ZipFastReader.h"

#include <shobjidl.h>
#include <shellapi.h>
#include <algorithm>
#include <sstream>
#include <thread>
#include <unordered_set>

#pragma comment(lib, "version.lib")

namespace smart7z
{
    namespace
    {
        bool IsAllDigits(std::wstring_view sv)
        {
            if (sv.empty())
                return false;
            for (wchar_t ch : sv)
            {
                if (ch < L'0' || ch > L'9')
                    return false;
            }
            return true;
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

        bool ReadSevenZipVersion(const std::wstring& exePath, int& outMajor, int& outMinor)
        {
            outMajor = 0;
            outMinor = 0;
            DWORD handle = 0;
            const DWORD size = GetFileVersionInfoSizeW(exePath.c_str(), &handle);
            if (size == 0)
                return false;

            std::vector<uint8_t> buf(size);
            if (!GetFileVersionInfoW(exePath.c_str(), handle, size, buf.data()))
                return false;

            VS_FIXEDFILEINFO* ffi = nullptr;
            UINT ffiLen = 0;
            if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<LPVOID*>(&ffi), &ffiLen) || !ffi)
                return false;

            outMajor = static_cast<int>(HIWORD(ffi->dwFileVersionMS));
            outMinor = static_cast<int>(LOWORD(ffi->dwFileVersionMS));
            return outMajor > 0 || outMinor > 0;
        }

        void AddRegistryPath(std::vector<std::wstring>& dirs, HKEY root, REGSAM viewFlag)
        {
            HKEY hKey = nullptr;
            if (RegOpenKeyExW(root, L"SOFTWARE\\7-Zip", 0, KEY_READ | viewFlag, &hKey) != ERROR_SUCCESS)
                return;

            for (const wchar_t* valName : { L"Path", L"Path64" })
            {
                DWORD type = 0;
                DWORD size = 0;
                if (RegQueryValueExW(hKey, valName, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
                    type == REG_SZ && size >= sizeof(wchar_t))
                {
                    std::wstring buf(size / sizeof(wchar_t), L'\0');
                    if (RegQueryValueExW(hKey, valName, nullptr, &type, reinterpret_cast<LPBYTE>(buf.data()), &size) == ERROR_SUCCESS)
                    {
                        while (!buf.empty() && buf.back() == L'\0')
                            buf.pop_back();
                        if (!buf.empty())
                            dirs.push_back(std::move(buf));
                    }
                }
            }

            RegCloseKey(hKey);
        }

        bool LooksLikePasswordError(std::string_view stderrUtf8)
        {
            std::string lower(stderrUtf8);
            for (char& c : lower)
            {
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            }
            return lower.find("wrong password") != std::string::npos ||
                   lower.find("can not open encrypted archive") != std::string::npos ||
                   lower.find("data error in encrypted file") != std::string::npos ||
                   lower.find("enter password") != std::string::npos;
        }

        void DrainPipe(HANDLE hPipe, std::string& outBuf)
        {
            char chunk[8192];
            DWORD readNow = 0;
            while (ReadFile(hPipe, chunk, sizeof(chunk), &readNow, nullptr) && readNow > 0)
            {
                outBuf.append(chunk, readNow);
            }
        }

        int64_t ParseInt64(const std::wstring& s)
        {
            if (s.empty())
                return 0;
            return _wtoi64(s.c_str());
        }

        void FlushBlock(
            std::unordered_map<std::wstring, std::wstring>& block,
            std::unordered_map<std::wstring, ArchiveEntry>& entryMap)
        {
            if (block.empty())
                return;

            auto itPath = block.find(L"path");
            if (itPath == block.end() || itPath->second.empty())
            {
                block.clear();
                return;
            }

            std::wstring full = itPath->second;
            std::replace(full.begin(), full.end(), L'/', L'\\');
            while (!full.empty() && full.front() == L'\\') full.erase(full.begin());
            while (!full.empty() && full.back() == L'\\') full.pop_back();
            if (full.empty())
            {
                block.clear();
                return;
            }

            auto getField = [&block](const wchar_t* k) -> std::wstring {
                auto it = block.find(k);
                return it != block.end() ? it->second : std::wstring{};
            };

            const std::wstring folderField = getField(L"folder");
            const std::wstring attrField = getField(L"attributes");
            const bool isDir = (folderField == L"+") ||
                               (!attrField.empty() && (attrField[0] == L'D' || attrField[0] == L'd'));

            const size_t lastSlash = full.find_last_of(L'\\');
            const std::wstring parent = lastSlash != std::wstring::npos ? full.substr(0, lastSlash) : L"";
            const std::wstring name = lastSlash != std::wstring::npos ? full.substr(lastSlash + 1) : full;

            ArchiveEntry e;
            e.fullPath = full;
            e.name = name;
            e.parentPath = parent;
            e.isDirectory = isDir;
            e.size = isDir ? 0 : ParseInt64(getField(L"size"));
            e.packedSize = isDir ? 0 : ParseInt64(getField(L"packed size"));
            e.modified = getField(L"modified");
            e.attributes = isDir ? L"D" : attrField;
            e.crc = isDir ? L"" : getField(L"crc");
            e.isEncrypted = !isDir && (getField(L"encrypted") == L"+");

            entryMap[ToLowerAscii(full)] = std::move(e);
            block.clear();
        }
    }

    std::optional<SevenZipInfo> SevenZipEngine::LocateSevenZip(bool allowCache)
    {
        if (allowCache)
        {
            const auto settings = UiSettings::Load();
            if (!settings.cachedSevenZipPath.empty() && FileExistsW(settings.cachedSevenZipPath))
            {
                const std::wstring dir = GetParentDir(settings.cachedSevenZipPath);
                const std::wstring gui = dir + L"\\7zG.exe";
                int maj = settings.cachedSevenZipMajor;
                int min = 0;
                if (maj <= 0)
                    ReadSevenZipVersion(settings.cachedSevenZipPath, maj, min);

                SevenZipInfo info;
                info.cliPath = settings.cachedSevenZipPath;
                info.guiPath = FileExistsW(gui) ? gui : settings.cachedSevenZipPath;
                info.majorVersion = maj;
                info.minorVersion = min;
                return info;
            }
        }

        std::vector<std::wstring> dirs;
        AddRegistryPath(dirs, HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY);
        AddRegistryPath(dirs, HKEY_CURRENT_USER, KEY_WOW64_64KEY);
        AddRegistryPath(dirs, HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY);
        AddRegistryPath(dirs, HKEY_CURRENT_USER, KEY_WOW64_32KEY);
        dirs.emplace_back(L"C:\\Program Files\\7-Zip");
        dirs.emplace_back(L"C:\\Program Files (x86)\\7-Zip");

        std::unordered_set<std::wstring> seen;
        for (const auto& dir : dirs)
        {
            const std::wstring trimmed = TrimTrailingSlashes(dir);
            if (trimmed.empty() || !seen.insert(ToLowerAscii(trimmed)).second)
                continue;

            const std::wstring cli = trimmed + L"\\7z.exe";
            if (FileExistsW(cli))
            {
                const std::wstring gui = trimmed + L"\\7zG.exe";
                int maj = 0;
                int min = 0;
                ReadSevenZipVersion(cli, maj, min);

                SevenZipInfo info;
                info.cliPath = cli;
                info.guiPath = FileExistsW(gui) ? gui : cli;
                info.majorVersion = maj;
                info.minorVersion = min;
                return info;
            }
        }

        return std::nullopt;
    }

    bool SevenZipEngine::IsCompoundTarArchive(const std::wstring& path)
    {
        static const wchar_t* const kCompound[] = {
            L".tar.gz", L".tar.xz", L".tar.bz2", L".tar.zst", L".tgz", L".txz", L".tbz2"
        };
        const std::wstring lower = ToLowerAscii(GetFileName(path));
        for (const wchar_t* ext : kCompound)
        {
            const std::wstring_view extSv(ext);
            if (lower.size() > extSv.size() &&
                lower.compare(lower.size() - extSv.size(), extSv.size(), extSv) == 0)
            {
                return true;
            }
        }
        return false;
    }

    std::wstring SevenZipEngine::GetArchiveBaseName(const std::wstring& archivePath)
    {
        std::wstring fileName = GetFileName(archivePath);
        std::wstring lower = ToLowerAscii(fileName);

        // 1. Compound tar extensions
        static const wchar_t* const kCompound[] = {
            L".tar.gz", L".tar.xz", L".tar.bz2", L".tar.zst", L".tgz", L".txz", L".tbz2"
        };
        for (const wchar_t* ext : kCompound)
        {
            const std::wstring_view extSv(ext);
            if (lower.size() > extSv.size() &&
                lower.compare(lower.size() - extSv.size(), extSv.size(), extSv) == 0)
            {
                return fileName.substr(0, fileName.size() - extSv.size());
            }
        }

        // 2. Split RAR: name.part1.rar
        if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, L".rar") == 0)
        {
            const std::wstring stem = fileName.substr(0, fileName.size() - 4);
            const std::wstring stemLower = ToLowerAscii(stem);
            const size_t partPos = stemLower.rfind(L".part");
            if (partPos != std::wstring::npos && IsAllDigits(std::wstring_view(stemLower).substr(partPos + 5)))
            {
                return stem.substr(0, partPos);
            }
        }

        // 3. Split numeric: name.7z.001 / name.zip.001 / name.001
        const size_t lastDot = fileName.find_last_of(L'.');
        if (lastDot != std::wstring::npos)
        {
            const std::wstring_view ext = std::wstring_view(lower).substr(lastDot + 1);
            if (ext.size() == 3 && IsAllDigits(ext))
            {
                std::wstring stem = fileName.substr(0, lastDot);
                const std::wstring stemLower = ToLowerAscii(stem);
                static const wchar_t* const kInnerExts[] = { L".7z", L".zip", L".rar", L".tar", L".gz", L".xz", L".bz2" };
                for (const wchar_t* ie : kInnerExts)
                {
                    const std::wstring_view ieSv(ie);
                    if (stemLower.size() > ieSv.size() &&
                        stemLower.compare(stemLower.size() - ieSv.size(), ieSv.size(), ieSv) == 0)
                    {
                        return stem.substr(0, stem.size() - ieSv.size());
                    }
                }
                return stem;
            }
            return fileName.substr(0, lastDot);
        }

        return fileName;
    }

    std::vector<std::wstring> SevenZipEngine::FindSplitArchiveVolumes(const std::wstring& archivePath)
    {
        std::vector<std::wstring> volumes;
        const std::wstring dir = GetParentDir(archivePath);
        const std::wstring baseName = GetArchiveBaseName(archivePath);
        if (dir.empty() || baseName.empty())
        {
            volumes.push_back(archivePath);
            return volumes;
        }

        const std::wstring baseLower = ToLowerAscii(baseName);
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                    continue;
                const std::wstring name = fd.cFileName;
                const std::wstring nameLower = ToLowerAscii(name);
                if (nameLower.rfind(baseLower + L".", 0) != 0)
                    continue;
                if (EqualsIgnoreCase(GetArchiveBaseName(name), baseName))
                {
                    volumes.push_back(dir + L"\\" + name);
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }

        if (volumes.empty())
            volumes.push_back(archivePath);
        return volumes;
    }

    std::wstring SevenZipEngine::GetUniqueDirectoryPath(const std::wstring& parentDir, const std::wstring& baseName)
    {
        std::wstring candidate = parentDir + L"\\" + baseName;
        if (!DirectoryExistsW(candidate) && !FileExistsW(candidate))
            return candidate;

        for (int i = 1; i < 10000; ++i)
        {
            candidate = parentDir + L"\\" + baseName + L" (" + std::to_wstring(i) + L")";
            if (!DirectoryExistsW(candidate) && !FileExistsW(candidate))
                return candidate;
        }
        return candidate;
    }

    std::wstring SevenZipEngine::GetUniqueArchivePath(const std::wstring& parentDir, const std::wstring& baseName, const std::wstring& ext)
    {
        std::wstring candidate = parentDir + L"\\" + baseName + ext;
        if (!FileExistsW(candidate))
            return candidate;

        for (int i = 1; i < 10000; ++i)
        {
            candidate = parentDir + L"\\" + baseName + L" (" + std::to_wstring(i) + L")" + ext;
            if (!FileExistsW(candidate))
                return candidate;
        }
        return candidate;
    }

    bool SevenZipEngine::CheckDiskFreeSpace(const std::wstring& targetDir, uint64_t requiredBytes, uint64_t& outAvailableBytes)
    {
        outAvailableBytes = 0;
        ULARGE_INTEGER freeBytesAvail{};
        if (!GetDiskFreeSpaceExW(targetDir.c_str(), &freeBytesAvail, nullptr, nullptr))
            return true; // best effort if query fails

        outAvailableBytes = freeBytesAvail.QuadPart;
        return outAvailableBytes >= requiredBytes;
    }

    bool SevenZipEngine::MoveFilesToRecycleBin(const std::vector<std::wstring>& paths)
    {
        if (paths.empty())
            return true;

        const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool needUninit = SUCCEEDED(hrInit);

        IFileOperation* pfo = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pfo));
        if (SUCCEEDED(hr) && pfo)
        {
            pfo->SetOperationFlags(FOF_ALLOWUNDO | FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOFX_RECYCLEONDELETE);
            for (const auto& p : paths)
            {
                IShellItem* item = nullptr;
                if (SUCCEEDED(SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(&item))) && item)
                {
                    pfo->DeleteItem(item, nullptr);
                    item->Release();
                }
            }
            hr = pfo->PerformOperations();
            pfo->Release();
        }

        if (needUninit)
            CoUninitialize();
        return SUCCEEDED(hr);
    }

    ProcessRunResult SevenZipEngine::RunProcessCapture(
        const std::wstring& exePath,
        const std::wstring& arguments,
        const std::wstring& workingDir)
    {
        ProcessRunResult result;

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE hOutRead = nullptr, hOutWrite = nullptr;
        HANDLE hErrRead = nullptr, hErrWrite = nullptr;

        if (!CreatePipe(&hOutRead, &hOutWrite, &sa, 0))
            return result;
        if (!CreatePipe(&hErrRead, &hErrWrite, &sa, 0))
        {
            CloseHandle(hOutRead);
            CloseHandle(hOutWrite);
            return result;
        }

        SetHandleInformation(hOutRead, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(hErrRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = hOutWrite;
        si.hStdError = hErrWrite;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        std::wstring cmdLine = L"\"" + exePath + L"\" " + arguments;

        const BOOL ok = CreateProcessW(
            exePath.c_str(),
            cmdLine.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW,
            nullptr,
            workingDir.empty() ? nullptr : workingDir.c_str(),
            &si,
            &pi);

        // Close child-side write ends immediately so ReadFile sees EOF when child exits
        CloseHandle(hOutWrite);
        CloseHandle(hErrWrite);

        if (!ok)
        {
            CloseHandle(hOutRead);
            CloseHandle(hErrRead);
            return result;
        }

        // Drain stderr concurrently on worker thread to prevent pipe deadlock
        std::thread errThread([&]() { DrainPipe(hErrRead, result.stderrUtf8); });
        DrainPipe(hOutRead, result.stdoutUtf8);
        errThread.join();

        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD exitCode = 1;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        result.exitCode = static_cast<int>(exitCode);

        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(hOutRead);
        CloseHandle(hErrRead);
        return result;
    }

    std::wstring SevenZipEngine::EscapePasswordForCmd(const std::wstring& password)
    {
        std::wstring out;
        out.reserve(password.size());
        size_t i = 0;
        while (i < password.size())
        {
            size_t bs = 0;
            while (i < password.size() && password[i] == L'\\')
            {
                ++bs;
                ++i;
            }
            if (i == password.size())
            {
                // Double trailing backslashes so they don't escape the closing quote
                out.append(bs * 2, L'\\');
                break;
            }
            if (password[i] == L'"')
            {
                out.append(bs * 2 + 1, L'\\');
                out.push_back(L'"');
            }
            else
            {
                out.append(bs, L'\\');
                out.push_back(password[i]);
            }
            ++i;
        }
        return out;
    }

    ArchiveListResult SevenZipEngine::ListArchiveEntries(
        const SevenZipInfo& info,
        const std::wstring& archivePath,
        const std::wstring& mcpArg,
        const std::wstring& password)
    {
        ArchiveListResult result;
        if (!FileExistsW(info.cliPath) || !FileExistsW(archivePath))
        {
            result.errorMessage = L"找不到壓縮檔或 7-Zip。";
            return result;
        }

        std::wstring args = L"l -slt -ba -sccUTF-8 -mmt=on ";
        if (info.SupportsMcp() && !mcpArg.empty())
        {
            args.append(mcpArg).push_back(L' ');
        }
        args.append(L"-p\"").append(EscapePasswordForCmd(password)).append(L"\" ");
        args.append(L"-- \"").append(archivePath).push_back(L'"');

        const ProcessRunResult proc = RunProcessCapture(info.cliPath, args);
        if (proc.exitCode != 0)
        {
            if (LooksLikePasswordError(proc.stderrUtf8))
            {
                result.requiresPassword = true;
                result.errorMessage = password.empty()
                    ? L"此壓縮檔標頭已加密，請輸入密碼。"
                    : L"密碼錯誤，無法開啟此壓縮檔。";
            }
            else
            {
                result.errorMessage = proc.stderrUtf8.empty()
                    ? (L"7-Zip 讀取失敗（ExitCode=" + std::to_wstring(proc.exitCode) + L"）。")
                    : Utf8ToWide(proc.stderrUtf8);
            }
            return result;
        }

        std::unordered_map<std::wstring, ArchiveEntry> entryMap;
        std::unordered_map<std::wstring, std::wstring> block;

        const std::wstring outWide = Utf8ToWide(proc.stdoutUtf8);
        std::wistringstream iss(outWide);
        std::wstring line;
        while (std::getline(iss, line))
        {
            while (!line.empty() && (line.back() == L'\r' || line.back() == L'\n'))
                line.pop_back();

            if (line.empty())
            {
                FlushBlock(block, entryMap);
                continue;
            }

            const size_t eq = line.find(L" = ");
            if (eq != std::wstring::npos && eq > 0)
            {
                std::wstring key = ToLowerAscii(line.substr(0, eq));
                std::wstring val = line.substr(eq + 3);
                block[std::move(key)] = std::move(val);
            }
        }
        FlushBlock(block, entryMap);

        // Synthesize missing intermediate directories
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

        result.success = true;
        result.entries.reserve(entryMap.size());
        for (auto& kv : entryMap)
        {
            const size_t idx = result.entries.size();
            const std::wstring pKey = ToLowerAscii(kv.second.parentPath);
            result.entries.push_back(std::move(kv.second));
            result.entriesByParent[pKey].push_back(idx);
        }

        return result;
    }

    bool SevenZipEngine::ShouldCreateSubFolderFast(
        const SevenZipInfo& info,
        const std::wstring& archivePath,
        const std::wstring& mcpArg,
        const std::wstring& password)
    {
        if (EqualsIgnoreCase(GetExtensionLower(archivePath), L".zip"))
        {
            const auto quick = ZipFastReader::AnalyzeZip(archivePath);
            if (quick.hasValidStructure)
                return quick.shouldCreateSubFolder;
        }

        const auto listRes = ListArchiveEntries(info, archivePath, mcpArg, password);
        if (!listRes.success)
            return true; // safe fallback

        std::unordered_set<std::wstring> topItems;
        for (const auto& entry : listRes.entries)
        {
            if (entry.parentPath.empty() && !IsJunkTopLevel(entry.name))
            {
                topItems.insert(ToLowerAscii(entry.name));
                if (topItems.size() > 1)
                    return true;
            }
        }
        return false;
    }

    std::wstring SevenZipEngine::BuildExtractArgs(
        const SevenZipInfo& info,
        const std::wstring& archivePath,
        const std::wstring& targetDir,
        const std::wstring& mcpArg,
        const std::wstring& password,
        const std::wstring& overwriteFlag)
    {
        std::wstring args = L"x -y -bsp1 -sccUTF-8 -mmt=on ";
        if (!overwriteFlag.empty())
            args.append(overwriteFlag).push_back(L' ');
        if (info.SupportsMcp() && !mcpArg.empty())
            args.append(mcpArg).push_back(L' ');
        args.append(L"-p\"").append(EscapePasswordForCmd(password)).append(L"\" ");
        args.append(L"-o\"").append(TrimTrailingSlashes(targetDir)).append(L"\" ");
        args.append(L"-- \"").append(archivePath).push_back(L'"');
        return args;
    }

    std::wstring SevenZipEngine::BuildCompressArgs(
        const CompressOptions& opts,
        const std::wstring& listFilePath)
    {
        std::wstring args = L"a -bsp1 -sccUTF-8 -mmt=on ";
        if (EqualsIgnoreCase(opts.format, L".7z"))
        {
            args.append(L"-t7z ");
            if (!opts.password.empty() && opts.encrypt7zFileNames)
                args.append(L"-mhe=on ");
        }
        else if (EqualsIgnoreCase(opts.format, L".zip"))
        {
            args.append(L"-tzip ");
            if (!opts.password.empty())
            {
                args.append(EqualsIgnoreCase(opts.zipEncryptionMethod, L"ZipCrypto")
                    ? L"-mem=ZipCrypto "
                    : L"-mem=AES256 ");
            }
        }
        else if (EqualsIgnoreCase(opts.format, L".tar"))
        {
            args.append(L"-ttar ");
        }
        else if (EqualsIgnoreCase(opts.format, L".gz"))
        {
            args.append(L"-tgzip ");
        }
        else if (EqualsIgnoreCase(opts.format, L".xz"))
        {
            args.append(L"-txz ");
        }

        args.append(L"-mx=").append(std::to_wstring(opts.compressionLevel)).push_back(L' ');

        if (!opts.password.empty() &&
            (EqualsIgnoreCase(opts.format, L".zip") || EqualsIgnoreCase(opts.format, L".7z")))
        {
            args.append(L"-p\"").append(EscapePasswordForCmd(opts.password)).append(L"\" ");
        }

        if (!opts.splitVolumeArg.empty())
        {
            args.append(opts.splitVolumeArg).push_back(L' ');
        }

        // Critical: -scsUTF-8 -i@"listFile" MUST precede --
        args.append(L"-scsUTF-8 -i@\"").append(listFilePath).append(L"\" ");
        args.append(L"-- \"").append(opts.outputPath).push_back(L'"');
        return args;
    }
}
