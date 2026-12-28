#include "../CoreCpp/CoreTypes.h"
#include "../CoreCpp/SevenZipEngine.h"
#include "../CoreCpp/UiSettings.h"
#include "../CoreCpp/ZipFastReader.h"
#include "CommonDialogs.h"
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
    icc.dwICC = ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const UiSettings settings = UiSettings::Load();
    ui::InitTheme(settings.themeMode);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);

    bool deleteAfter = false;
    bool quickZip = false;
    std::vector<std::wstring> inputPaths;

    if (argv)
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring arg = argv[i];
            if (arg.empty())
                continue;

            if (EqualsIgnoreCase(arg, L"--delete-after"))
            {
                deleteAfter = true;
                continue;
            }
            if (EqualsIgnoreCase(arg, L"--quick-zip"))
            {
                quickZip = true;
                continue;
            }
            if (EqualsIgnoreCase(arg, L"--view") || EqualsIgnoreCase(arg, L"--compress"))
            {
                continue;
            }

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

    auto sevenZip = SevenZipEngine::LocateSevenZip();
    if (!sevenZip.has_value())
    {
        ui::ShowMissingSevenZipDialog();
        ui::ShutdownTheme();
        if (SUCCEEDED(hrCom)) CoUninitialize();
        return 1;
    }

    int exitCode = 0;
    if (quickZip)
    {
        exitCode = ui::QuickCompressToZip(*sevenZip, inputPaths);
    }
    else
    {
        std::vector<std::wstring> archives;
        for (const auto& p : inputPaths)
        {
            if (FileExistsW(p))
                archives.push_back(p);
        }

        if (archives.empty())
        {
            MessageBoxW(
                nullptr,
                L"Smart7zFast（Phase 2 快速路徑）\n\n請傳入壓縮檔路徑或使用 --quick-zip 參數。\n完整 GUI 檢視器將於 Phase 3 完成。",
                L"Smart7zFast",
                MB_OK | MB_ICONINFORMATION);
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

    ui::ShutdownTheme();
    if (SUCCEEDED(hrCom)) CoUninitialize();
    return exitCode;
}
