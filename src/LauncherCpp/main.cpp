#include "../CoreCpp/CoreTypes.h"
#include "../CoreCpp/FileAssoc.h"
#include "../CoreCpp/SevenZipEngine.h"
#include "../CoreCpp/UiSettings.h"
#include "../CoreCpp/ZipFastReader.h"
#include "ArchiveViewerWindow.h"
#include "CommonDialogs.h"
#include "FeatureDialogs.h"
#include "SmartOperations.h"
#include "Win32Theme.h"

#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>

#pragma comment(lib, "comctl32.lib")

using namespace smart7z;

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow)
{
    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(pCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES |
                ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const UiSettings settings = UiSettings::Load();
    ui::InitTheme(settings.themeMode);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool deleteAfter = false;
    bool viewMode = false;
    bool quickZip = false;
    bool compressMode = false;
    bool registerAssoc = false;
    bool unregisterAssoc = false;
    bool installWin11Menu = false;
    bool uninstallWin11Menu = false;
    std::vector<std::wstring> inputPaths;

    if (argv)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring arg = argv[i];
            if (arg.empty()) continue;

            if (EqualsIgnoreCase(arg, L"--delete-after")) { deleteAfter = true; continue; }
            if (EqualsIgnoreCase(arg, L"--view")) { viewMode = true; continue; }
            if (EqualsIgnoreCase(arg, L"--quick-zip")) { quickZip = true; continue; }
            if (EqualsIgnoreCase(arg, L"--compress")) { compressMode = true; continue; }
            if (EqualsIgnoreCase(arg, L"--register-assoc")) { registerAssoc = true; continue; }
            if (EqualsIgnoreCase(arg, L"--unregister-assoc")) { unregisterAssoc = true; continue; }
            if (EqualsIgnoreCase(arg, L"--install-win11-menu")) { installWin11Menu = true; continue; }
            if (EqualsIgnoreCase(arg, L"--uninstall-win11-menu")) { uninstallWin11Menu = true; continue; }

            if (FileExistsW(arg) || DirectoryExistsW(arg))
            {
                wchar_t full[MAX_PATH * 2]{};
                if (GetFullPathNameW(arg.c_str(), MAX_PATH * 2, full, nullptr) > 0)
                    inputPaths.emplace_back(full);
                else
                    inputPaths.push_back(arg);
            }
        }
        LocalFree(argv);
    }

    int exitCode = 0;
    wchar_t exePath[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH * 2);

    if (installWin11Menu)
    {
        exitCode = FileAssoc::InstallWin11ContextMenuInteractive(nullptr) ? 0 : 1;
    }
    else if (uninstallWin11Menu)
    {
        exitCode = FileAssoc::UninstallWin11ContextMenuInteractive(nullptr) ? 0 : 1;
    }
    else if (registerAssoc)
    {
        FileAssoc::RegisterAssociations(FileAssoc::SupportedExtensions(), exePath);
    }
    else if (unregisterAssoc)
    {
        FileAssoc::UnregisterAll();
    }
    else
    {
        auto sevenZip = SevenZipEngine::LocateSevenZip();
        if (!sevenZip.has_value())
        {
            ui::ShowMissingSevenZipDialog();
            exitCode = 1;
        }
        else if (quickZip)
        {
            exitCode = ui::QuickCompressToZip(*sevenZip, inputPaths);
        }
        else if (compressMode)
        {
            const std::wstring created = ui::ShowCreateArchiveDialog(nullptr, *sevenZip, inputPaths);
            exitCode = created.empty() ? 1 : 0;
        }
        else
        {
            std::vector<std::wstring> archives;
            for (const auto& p : inputPaths)
            {
                if (FileExistsW(p))
                    archives.push_back(p);
            }

            if (viewMode || archives.empty())
            {
                const std::wstring initial = archives.empty() ? L"" : archives[0];
                exitCode = ui::RunArchiveViewerWindow(*sevenZip, initial);
            }
            else
            {
                for (size_t i = 0; i < archives.size(); ++i)
                {
                    const std::wstring& archive = archives[i];
                    const std::wstring mcp = sevenZip->SupportsMcp()
                        ? ZipFastReader::DetectMcpArgument(archive)
                        : L"";
                    std::wstring batchLabel;
                    if (archives.size() > 1)
                        batchLabel = L"(" + std::to_wstring(i + 1) + L"/" + std::to_wstring(archives.size()) + L")";

                    const int rc = ui::SmartExtract(*sevenZip, archive, mcp, deleteAfter, L"", nullptr, batchLabel);
                    if (rc != 0)
                        exitCode = rc;
                }
            }
        }
    }

    ui::ShutdownTheme();
    if (SUCCEEDED(hrCom)) CoUninitialize();
    return exitCode;
}
