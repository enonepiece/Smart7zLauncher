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
#include <shobjidl.h>
#include <shlwapi.h>
#include <shellapi.h>

#include <atomic>
#include <cwctype>
#include <new>
#include <string>
#include <vector>

namespace
{
    // {7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A01} — matches packaging/AppxManifest.xml
    constexpr GUID CLSID_Smart7zRootCommand =
        { 0x7A4C9E21, 0x5B8D, 0x4F12, { 0x9C, 0x3A, 0x8D, 0x1E, 0x6F, 0x2B, 0x4A, 0x01 } };

    constexpr GUID GUID_CmdExtract =
        { 0x7A4C9E21, 0x5B8D, 0x4F12, { 0x9C, 0x3A, 0x8D, 0x1E, 0x6F, 0x2B, 0x4A, 0x02 } };
    constexpr GUID GUID_CmdExtractDelete =
        { 0x7A4C9E21, 0x5B8D, 0x4F12, { 0x9C, 0x3A, 0x8D, 0x1E, 0x6F, 0x2B, 0x4A, 0x03 } };
    constexpr GUID GUID_CmdViewArchive =
        { 0x7A4C9E21, 0x5B8D, 0x4F12, { 0x9C, 0x3A, 0x8D, 0x1E, 0x6F, 0x2B, 0x4A, 0x04 } };
    constexpr GUID GUID_CmdQuickZip =
        { 0x7A4C9E21, 0x5B8D, 0x4F12, { 0x9C, 0x3A, 0x8D, 0x1E, 0x6F, 0x2B, 0x4A, 0x05 } };
    constexpr GUID GUID_CmdCompressDialog =
        { 0x7A4C9E21, 0x5B8D, 0x4F12, { 0x9C, 0x3A, 0x8D, 0x1E, 0x6F, 0x2B, 0x4A, 0x06 } };

    std::atomic<long> g_dllRefCount{ 0 };
    HMODULE g_hModule = nullptr;

    enum class CommandActionMode
    {
        ExtractSmart,
        ExtractDeleteAfter,
        ViewArchive,
        QuickCompressZip,
        CompressDialog
    };

    std::wstring ToLowerAscii(std::wstring s)
    {
        for (wchar_t& ch : s)
        {
            if (ch >= L'A' && ch <= L'Z')
                ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
        return s;
    }

    std::wstring TrimTrailingBackslash(std::wstring s)
    {
        while (!s.empty() && (s.back() == L'\\' || s.back() == L'/'))
            s.pop_back();
        return s;
    }

    std::wstring GetParentDir(const std::wstring& path)
    {
        const std::wstring trimmed = TrimTrailingBackslash(path);
        const size_t pos = trimmed.find_last_of(L"\\/");
        if (pos == std::wstring::npos)
            return L"";
        return trimmed.substr(0, pos);
    }

    std::wstring GetFileName(const std::wstring& path)
    {
        const std::wstring trimmed = TrimTrailingBackslash(path);
        const size_t pos = trimmed.find_last_of(L"\\/");
        if (pos == std::wstring::npos)
            return trimmed;
        return trimmed.substr(pos + 1);
    }

    std::wstring GetFileNameWithoutExtension(const std::wstring& path)
    {
        const std::wstring name = GetFileName(path);
        const size_t dot = name.find_last_of(L'.');
        if (dot == std::wstring::npos || dot == 0)
            return name;
        return name.substr(0, dot);
    }

    std::wstring GetExtensionLower(const std::wstring& path)
    {
        const std::wstring name = GetFileName(path);
        const size_t dot = name.find_last_of(L'.');
        if (dot == std::wstring::npos)
            return L"";
        return ToLowerAscii(name.substr(dot));
    }

    bool FileExistsW(const std::wstring& path)
    {
        const DWORD attrs = GetFileAttributesW(path.c_str());
        return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

    bool DirectoryExistsW(const std::wstring& path)
    {
        const DWORD attrs = GetFileAttributesW(path.c_str());
        return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }

    std::wstring GetModuleDirectory()
    {
        if (!g_hModule)
            return L"";

        std::wstring buf(1024, L'\0');
        DWORD len = GetModuleFileNameW(g_hModule, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0)
            return L"";

        if (len >= buf.size())
        {
            buf.resize(4096);
            len = GetModuleFileNameW(g_hModule, buf.data(), static_cast<DWORD>(buf.size()));
            if (len == 0 || len >= buf.size())
                return L"";
        }

        buf.resize(len);
        return GetParentDir(buf);
    }

    std::wstring GetLauncherPath()
    {
        const std::wstring dir = GetModuleDirectory();
        if (dir.empty())
            return L"";

        const std::wstring exePath = dir + L"\\Smart7zLauncher.exe";
        return FileExistsW(exePath) ? exePath : L"";
    }

    std::wstring GetIconSpec()
    {
        const std::wstring launcher = GetLauncherPath();
        if (!launcher.empty())
            return launcher + L",0";
        return L"imageres.dll,-165";
    }

    enum class VisibilityRule
    {
        PrimaryArchiveOnly,
        ArchiveOrSfx,
        SingleFileOrArchive,
        NonArchiveOnly
    };

    bool IsPrimaryArchiveExtension(const std::wstring& path)
    {
        static const wchar_t* const kPrimary[] = {
            L".zip", L".7z", L".rar", L".tar", L".gz", L".xz", L".bz2", L".iso", L".001",
            L".tgz", L".txz", L".tbz2", L".zst", L".lzma", L".cab", L".wim", L".dmg",
            L".vhd", L".vhdx", L".img", L".cpio", L".rpm", L".deb", L".arj", L".lzh"
        };

        const std::wstring ext = GetExtensionLower(path);
        for (const wchar_t* candidate : kPrimary)
        {
            if (ext == candidate)
                return true;
        }
        return false;
    }

    bool IsSfxOrContainerExtension(const std::wstring& path)
    {
        static const wchar_t* const kSfx[] = {
            L".exe", L".msi", L".apk", L".jar", L".whl", L".nupkg", L".xpi", L".crx"
        };

        const std::wstring ext = GetExtensionLower(path);
        for (const wchar_t* candidate : kSfx)
        {
            if (ext == candidate)
                return true;
        }
        return false;
    }

    bool IsSupportedArchiveExtension(const std::wstring& path)
    {
        return IsPrimaryArchiveExtension(path) || IsSfxOrContainerExtension(path);
    }

    std::vector<std::wstring> GetSelectedFilePaths(IShellItemArray* itemArray)
    {
        std::vector<std::wstring> paths;
        if (!itemArray)
            return paths;

        DWORD count = 0;
        if (FAILED(itemArray->GetCount(&count)) || count == 0)
            return paths;

        paths.reserve(count);
        for (DWORD i = 0; i < count; ++i)
        {
            IShellItem* item = nullptr;
            if (SUCCEEDED(itemArray->GetItemAt(i, &item)) && item)
            {
                PWSTR pPath = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pPath)) && pPath)
                {
                    if (*pPath != L'\0')
                        paths.emplace_back(pPath);
                    CoTaskMemFree(pPath);
                }
                item->Release();
            }
        }
        return paths;
    }

    bool IsPrimaryArchiveSelection(IShellItemArray* itemArray)
    {
        if (!itemArray)
            return true;
        const auto paths = GetSelectedFilePaths(itemArray);
        if (paths.empty())
            return true;
        for (const auto& path : paths)
        {
            if (DirectoryExistsW(path) || !IsPrimaryArchiveExtension(path))
                return false;
        }
        return true;
    }

    // Returns true when every selected item is an archive or SFX/container file (and not a directory).
    // Returns true when itemArray is nullptr during initial Windows 11 menu enumeration.
    bool IsArchiveSelection(IShellItemArray* itemArray)
    {
        if (!itemArray)
            return true;

        const auto paths = GetSelectedFilePaths(itemArray);
        if (paths.empty())
            return true;

        for (const auto& path : paths)
        {
            if (DirectoryExistsW(path))
                return false;
            if (!IsSupportedArchiveExtension(path))
                return false;
        }
        return true;
    }

    bool IsSingleRegularFileSelection(IShellItemArray* itemArray)
    {
        if (!itemArray)
            return true;
        const auto paths = GetSelectedFilePaths(itemArray);
        return paths.size() == 1 && !DirectoryExistsW(paths[0]);
    }

    std::wstring BuildQuickZipTitle(IShellItemArray* itemArray)
    {
        const auto paths = GetSelectedFilePaths(itemArray);
        if (paths.empty())
            return L"快速壓縮為 .zip";

        std::wstring targetName;
        if (paths.size() == 1)
        {
            const std::wstring single = TrimTrailingBackslash(paths[0]);
            targetName = DirectoryExistsW(single)
                ? GetFileName(single)
                : GetFileNameWithoutExtension(single);
        }
        else
        {
            const std::wstring parent = GetParentDir(paths[0]);
            targetName = parent.empty() ? L"Archive" : GetFileName(parent);
        }

        if (targetName.empty())
            targetName = L"Archive";

        return L"快速壓縮為 \"" + targetName + L".zip\"";
    }

    void AppendQuotedPaths(std::wstring& args, const std::vector<std::wstring>& paths)
    {
        for (size_t i = 0; i < paths.size(); ++i)
        {
            if (i > 0)
                args.push_back(L' ');
            args.push_back(L'"');
            args.append(TrimTrailingBackslash(paths[i]));
            args.push_back(L'"');
        }
    }

    void LaunchSmart7z(IShellItemArray* itemArray, CommandActionMode mode)
    {
        const std::wstring launcher = GetLauncherPath();
        if (launcher.empty())
            return;

        const auto paths = GetSelectedFilePaths(itemArray);
        if (paths.empty())
            return;

        std::wstring args;
        switch (mode)
        {
        case CommandActionMode::ViewArchive:
            args = L"--view \"";
            args.append(TrimTrailingBackslash(paths[0]));
            args.push_back(L'"');
            break;

        case CommandActionMode::ExtractDeleteAfter:
            args = L"--delete-after ";
            AppendQuotedPaths(args, paths);
            break;

        case CommandActionMode::QuickCompressZip:
            args = L"--quick-zip ";
            AppendQuotedPaths(args, paths);
            break;

        case CommandActionMode::CompressDialog:
            args = L"--compress ";
            AppendQuotedPaths(args, paths);
            break;

        case CommandActionMode::ExtractSmart:
        default:
            AppendQuotedPaths(args, paths);
            break;
        }

        const std::wstring workDir = GetParentDir(launcher);

        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC;
        sei.lpFile = launcher.c_str();
        sei.lpParameters = args.c_str();
        sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
        sei.nShow = SW_SHOWNORMAL;

        ShellExecuteExW(&sei);
    }

    HRESULT AllocCoTaskWide(const std::wstring& text, LPWSTR* ppOut)
    {
        if (!ppOut)
            return E_POINTER;
        *ppOut = nullptr;
        return SHStrDupW(text.c_str(), ppOut);
    }

    class Smart7zActionCommand final : public IExplorerCommand
    {
    public:
        Smart7zActionCommand(
            std::wstring title,
            std::wstring toolTip,
            const GUID& guid,
            CommandActionMode mode,
            VisibilityRule rule)
            : m_title(std::move(title))
            , m_toolTip(std::move(toolTip))
            , m_guid(guid)
            , m_mode(mode)
            , m_rule(rule)
        {
            g_dllRefCount.fetch_add(1, std::memory_order_relaxed);
        }

        ~Smart7zActionCommand()
        {
            g_dllRefCount.fetch_sub(1, std::memory_order_relaxed);
        }

        Smart7zActionCommand(const Smart7zActionCommand&) = delete;
        Smart7zActionCommand& operator=(const Smart7zActionCommand&) = delete;

        // IUnknown
        HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv)
                return E_POINTER;
            *ppv = nullptr;

            if (riid == IID_IUnknown || riid == __uuidof(IExplorerCommand))
            {
                *ppv = static_cast<IExplorerCommand*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        ULONG __stdcall AddRef() override
        {
            return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        ULONG __stdcall Release() override
        {
            const ULONG next = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (next == 0)
                delete this;
            return next;
        }

        // IExplorerCommand
        HRESULT __stdcall GetTitle(IShellItemArray* psiItemArray, LPWSTR* ppszName) override
        {
            try
            {
                const std::wstring title = (m_mode == CommandActionMode::QuickCompressZip)
                    ? BuildQuickZipTitle(psiItemArray)
                    : m_title;
                return AllocCoTaskWide(title, ppszName);
            }
            catch (...)
            {
                if (ppszName) *ppszName = nullptr;
                return E_FAIL;
            }
        }

        HRESULT __stdcall GetIcon(IShellItemArray* psiItemArray, LPWSTR* ppszIcon) override
        {
            UNREFERENCED_PARAMETER(psiItemArray);
            try
            {
                return AllocCoTaskWide(GetIconSpec(), ppszIcon);
            }
            catch (...)
            {
                if (ppszIcon) *ppszIcon = nullptr;
                return E_FAIL;
            }
        }

        HRESULT __stdcall GetToolTip(IShellItemArray* psiItemArray, LPWSTR* ppszInfotip) override
        {
            UNREFERENCED_PARAMETER(psiItemArray);
            try
            {
                return AllocCoTaskWide(m_toolTip, ppszInfotip);
            }
            catch (...)
            {
                if (ppszInfotip) *ppszInfotip = nullptr;
                return E_FAIL;
            }
        }

        HRESULT __stdcall GetCanonicalName(GUID* pguidCommandName) override
        {
            if (!pguidCommandName)
                return E_POINTER;
            *pguidCommandName = m_guid;
            return S_OK;
        }

        HRESULT __stdcall GetState(IShellItemArray* psiItemArray, BOOL fOkToBeSlow, EXPCMDSTATE* pCmdState) override
        {
            UNREFERENCED_PARAMETER(fOkToBeSlow);
            if (!pCmdState)
                return E_POINTER;
            try
            {
                bool visible = false;
                switch (m_rule)
                {
                case VisibilityRule::PrimaryArchiveOnly:
                    visible = IsPrimaryArchiveSelection(psiItemArray);
                    break;
                case VisibilityRule::ArchiveOrSfx:
                    visible = IsArchiveSelection(psiItemArray);
                    break;
                case VisibilityRule::SingleFileOrArchive:
                    visible = IsSingleRegularFileSelection(psiItemArray) || IsArchiveSelection(psiItemArray);
                    break;
                case VisibilityRule::NonArchiveOnly:
                default:
                    visible = !IsPrimaryArchiveSelection(psiItemArray);
                    break;
                }
                *pCmdState = visible ? ECS_ENABLED : ECS_HIDDEN;
                return S_OK;
            }
            catch (...)
            {
                *pCmdState = ECS_HIDDEN;
                return E_FAIL;
            }
        }

        HRESULT __stdcall Invoke(IShellItemArray* psiItemArray, IBindCtx* pbc) override
        {
            UNREFERENCED_PARAMETER(pbc);
            try
            {
                LaunchSmart7z(psiItemArray, m_mode);
                return S_OK;
            }
            catch (...)
            {
                return E_FAIL;
            }
        }

        HRESULT __stdcall GetFlags(EXPCMDFLAGS* pFlags) override
        {
            if (!pFlags)
                return E_POINTER;
            *pFlags = ECF_DEFAULT;
            return S_OK;
        }

        HRESULT __stdcall EnumSubCommands(IEnumExplorerCommand** ppEnum) override
        {
            if (ppEnum)
                *ppEnum = nullptr;
            return E_NOTIMPL;
        }

    private:
        std::atomic<ULONG> m_refCount{ 1 };
        std::wstring m_title;
        std::wstring m_toolTip;
        GUID m_guid;
        CommandActionMode m_mode;
        VisibilityRule m_rule;
    };

    class Smart7zEnumSubCommands final : public IEnumExplorerCommand
    {
    public:
        Smart7zEnumSubCommands()
        {
            g_dllRefCount.fetch_add(1, std::memory_order_relaxed);
            m_commands.reserve(5);
            m_commands.push_back(new (std::nothrow) Smart7zActionCommand(
                L"智慧解壓縮",
                L"自動判斷單一資料夾並修正舊版 ZIP 檔名編碼後解壓縮",
                GUID_CmdExtract,
                CommandActionMode::ExtractSmart,
                VisibilityRule::ArchiveOrSfx));
            m_commands.push_back(new (std::nothrow) Smart7zActionCommand(
                L"智慧解壓縮（完成後移至回收筒）",
                L"智慧解壓縮成功後，自動將原壓縮檔移至資源回收筒",
                GUID_CmdExtractDelete,
                CommandActionMode::ExtractDeleteAfter,
                VisibilityRule::PrimaryArchiveOnly));
            m_commands.push_back(new (std::nothrow) Smart7zActionCommand(
                L"以 Smart7z 開啟檢視",
                L"以 Smart7zLauncher GUI 視窗檢視壓縮檔、安裝包或自解壓執行檔內容",
                GUID_CmdViewArchive,
                CommandActionMode::ViewArchive,
                VisibilityRule::SingleFileOrArchive));
            m_commands.push_back(new (std::nothrow) Smart7zActionCommand(
                L"快速壓縮為 .zip",
                L"將選取項目快速壓縮為 .zip（同名時自動加流水號）",
                GUID_CmdQuickZip,
                CommandActionMode::QuickCompressZip,
                VisibilityRule::NonArchiveOnly));
            m_commands.push_back(new (std::nothrow) Smart7zActionCommand(
                L"壓縮為...",
                L"開啟壓縮設定視窗，自訂格式、壓縮等級、密碼與分卷",
                GUID_CmdCompressDialog,
                CommandActionMode::CompressDialog,
                VisibilityRule::NonArchiveOnly));
        }

        Smart7zEnumSubCommands(const std::vector<IExplorerCommand*>& commands, size_t index)
            : m_index(index)
        {
            g_dllRefCount.fetch_add(1, std::memory_order_relaxed);
            m_commands.reserve(commands.size());
            for (IExplorerCommand* cmd : commands)
            {
                if (cmd)
                {
                    cmd->AddRef();
                    m_commands.push_back(cmd);
                }
            }
        }

        ~Smart7zEnumSubCommands()
        {
            for (IExplorerCommand* cmd : m_commands)
            {
                if (cmd)
                    cmd->Release();
            }
            g_dllRefCount.fetch_sub(1, std::memory_order_relaxed);
        }

        Smart7zEnumSubCommands(const Smart7zEnumSubCommands&) = delete;
        Smart7zEnumSubCommands& operator=(const Smart7zEnumSubCommands&) = delete;

        // IUnknown
        HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv)
                return E_POINTER;
            *ppv = nullptr;

            if (riid == IID_IUnknown || riid == __uuidof(IEnumExplorerCommand))
            {
                *ppv = static_cast<IEnumExplorerCommand*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        ULONG __stdcall AddRef() override
        {
            return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        ULONG __stdcall Release() override
        {
            const ULONG next = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (next == 0)
                delete this;
            return next;
        }

        // IEnumExplorerCommand
        HRESULT __stdcall Next(ULONG celt, IExplorerCommand** pUICommand, ULONG* pceltFetched) override
        {
            if (!pUICommand)
                return E_POINTER;
            if (celt != 1 && !pceltFetched)
                return E_INVALIDARG;

            ULONG fetched = 0;
            while (fetched < celt && m_index < m_commands.size())
            {
                IExplorerCommand* cmd = m_commands[m_index++];
                if (cmd)
                {
                    cmd->AddRef();
                    pUICommand[fetched++] = cmd;
                }
            }

            if (pceltFetched)
                *pceltFetched = fetched;

            return fetched == celt ? S_OK : S_FALSE;
        }

        HRESULT __stdcall Skip(ULONG celt) override
        {
            const size_t remaining = m_index < m_commands.size() ? m_commands.size() - m_index : 0;
            if (celt >= remaining)
            {
                m_index = m_commands.size();
                return S_FALSE;
            }
            m_index += celt;
            return S_OK;
        }

        HRESULT __stdcall Reset() override
        {
            m_index = 0;
            return S_OK;
        }

        HRESULT __stdcall Clone(IEnumExplorerCommand** ppenum) override
        {
            if (!ppenum)
                return E_POINTER;
            *ppenum = nullptr;
            try
            {
                *ppenum = new (std::nothrow) Smart7zEnumSubCommands(m_commands, m_index);
                return *ppenum ? S_OK : E_OUTOFMEMORY;
            }
            catch (...)
            {
                *ppenum = nullptr;
                return E_FAIL;
            }
        }

    private:
        std::atomic<ULONG> m_refCount{ 1 };
        std::vector<IExplorerCommand*> m_commands;
        size_t m_index{ 0 };
    };

    class Smart7zRootCommand final : public IExplorerCommand
    {
    public:
        Smart7zRootCommand()
        {
            g_dllRefCount.fetch_add(1, std::memory_order_relaxed);
        }

        ~Smart7zRootCommand()
        {
            g_dllRefCount.fetch_sub(1, std::memory_order_relaxed);
        }

        Smart7zRootCommand(const Smart7zRootCommand&) = delete;
        Smart7zRootCommand& operator=(const Smart7zRootCommand&) = delete;

        // IUnknown
        HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv)
                return E_POINTER;
            *ppv = nullptr;

            if (riid == IID_IUnknown || riid == __uuidof(IExplorerCommand))
            {
                *ppv = static_cast<IExplorerCommand*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        ULONG __stdcall AddRef() override
        {
            return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        ULONG __stdcall Release() override
        {
            const ULONG next = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (next == 0)
                delete this;
            return next;
        }

        // IExplorerCommand
        HRESULT __stdcall GetTitle(IShellItemArray* psiItemArray, LPWSTR* ppszName) override
        {
            UNREFERENCED_PARAMETER(psiItemArray);
            try { return AllocCoTaskWide(L"Smart7z", ppszName); }
            catch (...) { if (ppszName) *ppszName = nullptr; return E_FAIL; }
        }

        HRESULT __stdcall GetIcon(IShellItemArray* psiItemArray, LPWSTR* ppszIcon) override
        {
            UNREFERENCED_PARAMETER(psiItemArray);
            try { return AllocCoTaskWide(GetIconSpec(), ppszIcon); }
            catch (...) { if (ppszIcon) *ppszIcon = nullptr; return E_FAIL; }
        }

        HRESULT __stdcall GetToolTip(IShellItemArray* psiItemArray, LPWSTR* ppszInfotip) override
        {
            try
            {
                const std::wstring tip = IsArchiveSelection(psiItemArray)
                    ? L"使用 Smart7zLauncher 自動修正編碼並智慧解壓縮"
                    : L"使用 Smart7zLauncher 建立壓縮檔";
                return AllocCoTaskWide(tip, ppszInfotip);
            }
            catch (...)
            {
                if (ppszInfotip) *ppszInfotip = nullptr;
                return E_FAIL;
            }
        }

        HRESULT __stdcall GetCanonicalName(GUID* pguidCommandName) override
        {
            if (!pguidCommandName)
                return E_POINTER;
            *pguidCommandName = CLSID_Smart7zRootCommand;
            return S_OK;
        }

        HRESULT __stdcall GetState(IShellItemArray* psiItemArray, BOOL fOkToBeSlow, EXPCMDSTATE* pCmdState) override
        {
            UNREFERENCED_PARAMETER(psiItemArray);
            UNREFERENCED_PARAMETER(fOkToBeSlow);
            if (!pCmdState)
                return E_POINTER;
            *pCmdState = ECS_ENABLED;
            return S_OK;
        }

        HRESULT __stdcall Invoke(IShellItemArray* psiItemArray, IBindCtx* pbc) override
        {
            UNREFERENCED_PARAMETER(pbc);
            try
            {
                const CommandActionMode mode = IsArchiveSelection(psiItemArray)
                    ? CommandActionMode::ExtractSmart
                    : CommandActionMode::CompressDialog;
                LaunchSmart7z(psiItemArray, mode);
                return S_OK;
            }
            catch (...)
            {
                return E_FAIL;
            }
        }

        HRESULT __stdcall GetFlags(EXPCMDFLAGS* pFlags) override
        {
            if (!pFlags)
                return E_POINTER;
            *pFlags = ECF_HASSUBCOMMANDS;
            return S_OK;
        }

        HRESULT __stdcall EnumSubCommands(IEnumExplorerCommand** ppEnum) override
        {
            if (!ppEnum)
                return E_POINTER;
            *ppEnum = nullptr;
            try
            {
                *ppEnum = new (std::nothrow) Smart7zEnumSubCommands();
                return *ppEnum ? S_OK : E_OUTOFMEMORY;
            }
            catch (...)
            {
                *ppEnum = nullptr;
                return E_FAIL;
            }
        }

    private:
        std::atomic<ULONG> m_refCount{ 1 };
    };

    class Smart7zClassFactory final : public IClassFactory
    {
    public:
        Smart7zClassFactory()
        {
            g_dllRefCount.fetch_add(1, std::memory_order_relaxed);
        }

        ~Smart7zClassFactory()
        {
            g_dllRefCount.fetch_sub(1, std::memory_order_relaxed);
        }

        Smart7zClassFactory(const Smart7zClassFactory&) = delete;
        Smart7zClassFactory& operator=(const Smart7zClassFactory&) = delete;

        // IUnknown
        HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override
        {
            if (!ppv)
                return E_POINTER;
            *ppv = nullptr;

            if (riid == IID_IUnknown || riid == __uuidof(IClassFactory))
            {
                *ppv = static_cast<IClassFactory*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        ULONG __stdcall AddRef() override
        {
            return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
        }

        ULONG __stdcall Release() override
        {
            const ULONG next = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
            if (next == 0)
                delete this;
            return next;
        }

        // IClassFactory
        HRESULT __stdcall CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppvObject) override
        {
            if (!ppvObject)
                return E_POINTER;
            *ppvObject = nullptr;

            if (pUnkOuter)
                return CLASS_E_NOAGGREGATION;

            Smart7zRootCommand* cmd = new (std::nothrow) Smart7zRootCommand();
            if (!cmd)
                return E_OUTOFMEMORY;

            const HRESULT hr = cmd->QueryInterface(riid, ppvObject);
            cmd->Release();
            return hr;
        }

        HRESULT __stdcall LockServer(BOOL fLock) override
        {
            if (fLock)
                g_dllRefCount.fetch_add(1, std::memory_order_relaxed);
            else
                g_dllRefCount.fetch_sub(1, std::memory_order_relaxed);
            return S_OK;
        }

    private:
        std::atomic<ULONG> m_refCount{ 1 };
    };
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved)
{
    UNREFERENCED_PARAMETER(lpReserved);
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = nullptr;

    try
    {
        if (rclsid != CLSID_Smart7zRootCommand)
            return CLASS_E_CLASSNOTAVAILABLE;

        Smart7zClassFactory* factory = new (std::nothrow) Smart7zClassFactory();
        if (!factory)
            return E_OUTOFMEMORY;

        const HRESULT hr = factory->QueryInterface(riid, ppv);
        factory->Release();
        return hr;
    }
    catch (...)
    {
        *ppv = nullptr;
        return E_FAIL;
    }
}

extern "C" HRESULT __stdcall DllCanUnloadNow()
{
    return g_dllRefCount.load(std::memory_order_acquire) == 0 ? S_OK : S_FALSE;
}
