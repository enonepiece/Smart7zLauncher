#include "SmartOperations.h"

#include "../CoreCpp/PasswordStore.h"
#include "../CoreCpp/SevenZipEngine.h"
#include "../CoreCpp/ZipFastReader.h"
#include "CommonDialogs.h"
#include "ProgressDialog.h"

#include <shellapi.h>
#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

namespace smart7z::ui
{
    namespace
    {
        std::wstring WriteUtf8ListFile(const std::vector<std::wstring>& paths)
        {
            wchar_t tempDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tempDir);
            wchar_t tempFile[MAX_PATH]{};
            GetTempFileNameW(tempDir, L"s7z", 0, tempFile);

            std::string utf8;
            for (const auto& p : paths)
            {
                utf8.append(WideToUtf8(TrimTrailingSlashes(p)));
                utf8.append("\r\n");
            }

            HANDLE h = CreateFileW(tempFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD written = 0;
                if (!utf8.empty())
                    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
                CloseHandle(h);
            }
            return tempFile;
        }

        bool IsDirectoryEmptyW(const std::wstring& dir)
        {
            WIN32_FIND_DATAW fd{};
            HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE)
                return true;

            bool empty = true;
            do
            {
                const std::wstring name = fd.cFileName;
                if (name != L"." && name != L"..")
                {
                    empty = false;
                    break;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            return empty;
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
                   lower.find("cannot open encrypted archive") != std::string::npos ||
                   lower.find("can not open encrypted archive") != std::string::npos ||
                   lower.find("data error in encrypted file") != std::string::npos ||
                   lower.find("crc failed in encrypted") != std::string::npos ||
                   lower.find("enter password") != std::string::npos ||
                   lower.find("encrypted") != std::string::npos;
        }
    }

    int SmartExtract(
        const SevenZipInfo& info,
        const std::wstring& archivePath,
        const std::wstring& mcpArg,
        bool deleteAfter,
        const std::wstring& initialPassword,
        HWND owner,
        const std::wstring& batchLabel)
    {
        if (!FileExistsW(archivePath))
            return 1;

        const std::wstring parentDir = GetParentDir(archivePath);
        const std::wstring fileName = GetFileName(archivePath);
        const std::wstring baseName = SevenZipEngine::GetArchiveBaseName(archivePath);

        std::wstring password = initialPassword;
        bool needSubFolder = SevenZipEngine::ShouldCreateSubFolderFast(info, archivePath, mcpArg, password);

        // Compound .tar.gz / .tar.xz / .tar.bz2 -> extract inner .tar to temp then extract to target
        const bool isCompoundTar = SevenZipEngine::IsCompoundTarArchive(archivePath);

        std::wstring targetDir = needSubFolder
            ? SevenZipEngine::GetUniqueDirectoryPath(parentDir, baseName)
            : parentDir;

        bool createdNewDir = false;
        if (needSubFolder && !DirectoryExistsW(targetDir))
        {
            CreateDirectoryW(targetDir.c_str(), nullptr);
            createdNewDir = true;
        }

        std::wstring title = L"智慧解壓縮";
        if (!batchLabel.empty())
            title += L" " + batchLabel;

        std::wstring overwriteFlag = L"-aou";
        // Check conflicts only when extracting directly into an existing directory
        if (!needSubFolder && EqualsIgnoreCase(GetExtensionLower(archivePath), L".zip"))
        {
            const auto qa = ZipFastReader::AnalyzeZip(archivePath);
            for (const auto& top : qa.topLevelItems)
            {
                const std::wstring candidate = targetDir + L"\\" + top;
                if (FileExistsW(candidate) || DirectoryExistsW(candidate))
                {
                    const std::wstring choice = ShowOverwriteDialog(
                        owner,
                        L"目標資料夾已存在同名檔案或資料夾：\n" + top + L"\n\n請選擇處理方式：");
                    if (choice.empty())
                        return 1;
                    overwriteFlag = choice;
                    break;
                }
            }
        }

        auto runExtract = [&](const std::wstring& pwd) -> ProgressResult {
            if (isCompoundTar)
            {
                wchar_t tempBase[MAX_PATH]{};
                GetTempPathW(MAX_PATH, tempBase);
                std::wstring tempDir = std::wstring(tempBase) + L"Smart7zTar_" + std::to_wstring(GetTickCount64());
                CreateDirectoryW(tempDir.c_str(), nullptr);

                const std::wstring layer1Args = SevenZipEngine::BuildExtractArgs(info, archivePath, tempDir, mcpArg, pwd, L"-aoa");
                auto r1 = RunSevenZipWithProgress(owner, title + L" (1/2)", fileName, info.guiPath.empty() ? info.cliPath : info.cliPath, layer1Args, parentDir, false);
                if (r1.exitCode != 0 || r1.wasCancelled)
                {
                    std::error_code ec;
                    fs::remove_all(tempDir, ec);
                    return r1;
                }

                std::wstring innerTar;
                WIN32_FIND_DATAW fd{};
                HANDLE h = FindFirstFileW((tempDir + L"\\*").c_str(), &fd);
                if (h != INVALID_HANDLE_VALUE)
                {
                    do
                    {
                        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
                        {
                            innerTar = tempDir + L"\\" + fd.cFileName;
                            break;
                        }
                    } while (FindNextFileW(h, &fd));
                    FindClose(h);
                }

                if (innerTar.empty())
                {
                    std::error_code ec;
                    fs::remove_all(tempDir, ec);
                    r1.exitCode = 1;
                    return r1;
                }

                const std::wstring layer2Args = SevenZipEngine::BuildExtractArgs(info, innerTar, targetDir, mcpArg, L"", overwriteFlag);
                auto r2 = RunSevenZipWithProgress(owner, title + L" (2/2)", fileName, info.cliPath, layer2Args, parentDir, true);
                std::error_code ec;
                fs::remove_all(tempDir, ec);
                return r2;
            }

            const std::wstring args = SevenZipEngine::BuildExtractArgs(info, archivePath, targetDir, mcpArg, pwd, overwriteFlag);
            return RunSevenZipWithProgress(owner, title, fileName, info.cliPath, args, parentDir, true);
        };

        ProgressResult res = runExtract(password);

        // Retry with DPAPI saved passwords or prompt user on password error
        if (res.exitCode != 0 && !res.wasCancelled && LooksLikePasswordError(res.stderrUtf8))
        {
            if (password.empty())
            {
                const std::wstring saved = PasswordStore::TryFindWorkingPassword(info, archivePath, mcpArg);
                if (!saved.empty())
                {
                    password = saved;
                    res = runExtract(password);
                }
            }

            for (int attempt = 0; attempt < 3 && res.exitCode != 0 && !res.wasCancelled && LooksLikePasswordError(res.stderrUtf8); ++attempt)
            {
                const std::wstring prompt = attempt == 0
                    ? (L"「" + fileName + L"」已加密，請輸入解壓密碼：")
                    : (L"密碼錯誤，請重新輸入「" + fileName + L"」的密碼：");
                auto entered = ShowPasswordDialog(owner, L"輸入壓縮檔密碼", prompt);
                if (!entered.has_value())
                    break;
                password = *entered;
                res = runExtract(password);
            }
        }

        if (res.exitCode != 0 || res.wasCancelled)
        {
            if (createdNewDir && IsDirectoryEmptyW(targetDir))
                RemoveDirectoryW(targetDir.c_str());

            if (!res.wasCancelled && !res.stderrUtf8.empty())
            {
                MessageBoxW(owner, Utf8ToWide(res.stderrUtf8).c_str(), L"Smart7zLauncher - 解壓縮失敗", MB_OK | MB_ICONERROR);
            }
            return res.exitCode == 0 ? 1 : res.exitCode;
        }

        if (deleteAfter)
        {
            const auto volumes = SevenZipEngine::FindSplitArchiveVolumes(archivePath);
            SevenZipEngine::MoveFilesToRecycleBin(volumes);
        }

        if (res.openFolderAfter && DirectoryExistsW(targetDir))
        {
            ShellExecuteW(nullptr, L"open", targetDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }

        return 0;
    }

    int QuickCompressToZip(
        const SevenZipInfo& info,
        const std::vector<std::wstring>& sourcePaths,
        HWND owner)
    {
        if (sourcePaths.empty())
            return 1;

        std::wstring first = TrimTrailingSlashes(sourcePaths[0]);
        std::wstring parentDir = GetParentDir(first);
        if (parentDir.empty())
            return 1;

        std::wstring baseName;
        if (sourcePaths.size() == 1)
        {
            baseName = DirectoryExistsW(first)
                ? GetFileName(first)
                : SevenZipEngine::GetArchiveBaseName(first);
        }
        else
        {
            baseName = GetFileName(parentDir);
        }
        if (baseName.empty())
            baseName = L"Archive";

        const std::wstring outZip = SevenZipEngine::GetUniqueArchivePath(parentDir, baseName, L".zip");
        const std::wstring listFile = WriteUtf8ListFile(sourcePaths);

        CompressOptions opts;
        opts.sourcePaths = sourcePaths;
        opts.outputPath = outZip;
        opts.format = L".zip";
        opts.compressionLevel = 5;

        const std::wstring args = SevenZipEngine::BuildCompressArgs(opts, listFile);
        const ProgressResult res = RunSevenZipWithProgress(
            owner,
            L"快速壓縮",
            GetFileName(outZip),
            info.cliPath,
            args,
            parentDir,
            false);

        DeleteFileW(listFile.c_str());

        if (res.exitCode != 0 && !res.wasCancelled)
        {
            if (FileExistsW(outZip))
                DeleteFileW(outZip.c_str());
            if (!res.stderrUtf8.empty())
                MessageBoxW(owner, Utf8ToWide(res.stderrUtf8).c_str(), L"Smart7zLauncher - 快速壓縮失敗", MB_OK | MB_ICONERROR);
        }

        return res.exitCode;
    }
}
