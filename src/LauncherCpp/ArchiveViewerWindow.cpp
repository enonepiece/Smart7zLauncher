#include "ArchiveViewerWindow.h"

#include "../CoreCpp/PasswordStore.h"
#include "../CoreCpp/SevenZipEngine.h"
#include "../CoreCpp/UiSettings.h"
#include "../CoreCpp/UpdateChecker.h"
#include "../CoreCpp/ZipFastReader.h"
#include "CommonDialogs.h"
#include "FeatureDialogs.h"
#include "PreviewPane.h"
#include "ProgressDialog.h"
#include "ResourceIds.h"
#include "SmartOperations.h"
#include "Win32Theme.h"

#include <commctrl.h>
#include <commdlg.h>
#include <ole2.h>
#include <ocidl.h>
#include <exdisp.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")

namespace fs = std::filesystem;

namespace smart7z::ui
{
    namespace
    {
        constexpr UINT kMsgArchiveLoaded = WM_APP + 10;
        constexpr UINT kMsgUpdateCheckDone = WM_APP + 11;
        constexpr UINT kMsgSavedPasswordResolved = WM_APP + 12;

        struct SavedPasswordPayload
        {
            uint64_t generation = 0;
            std::wstring password;
        };

        constexpr int kIdBtnOpen = 701;
        constexpr int kIdBtnCompress = 702;
        constexpr int kIdBtnSmartExtract = 703;
        constexpr int kIdBtnExtractMenu = 704;
        constexpr int kIdBtnEncodingMenu = 705;
        constexpr int kIdBtnOptionsMenu = 706;
        constexpr int kIdBtnUp = 707;
        constexpr int kIdTxtSearch = 708;
        constexpr int kIdBtnClearSearch = 711;
        constexpr int kIdTreeView = 709;
        constexpr int kIdListView = 710;

        // Menu IDs
        constexpr int kMenuExtractSmart = 801;
        constexpr int kMenuExtractHere = 802;
        constexpr int kMenuExtractNamed = 803;
        constexpr int kMenuExtractAllTo = 804;
        constexpr int kMenuExtractSelTo = 805;
        constexpr int kMenuTestArchive = 806;

        constexpr int kMenuEncBase = 820; // 820..825

        constexpr int kMenuOptCreate = 840;
        constexpr int kMenuOptPassword = 841;
        constexpr int kMenuOptPwdMgr = 842;
        constexpr int kMenuOptComment = 843;
        constexpr int kMenuOptThemeAuto = 844;
        constexpr int kMenuOptThemeLight = 845;
        constexpr int kMenuOptThemeDark = 846;
        constexpr int kMenuOptTogglePreview = 847;
        constexpr int kMenuOptOpenAfter = 848;
        constexpr int kMenuOptAssoc = 849;
        constexpr int kMenuOptCheckUpdate = 850;

        constexpr int kMenuCtxOpen = 860;
        constexpr int kMenuCtxExtractSel = 861;
        constexpr int kMenuCtxRename = 862;
        constexpr int kMenuCtxDelete = 863;
        constexpr int kMenuCtxSelectAll = 864;

        struct EncodingChoice
        {
            const wchar_t* label;
            const wchar_t* shortLabel;
            const wchar_t* mcpArg;
            bool isAuto;
        };

        constexpr EncodingChoice kEncodings[] = {
            { L"自動偵測", L"自動", L"", true },
            { L"UTF-8", L"UTF-8", L"", false },
            { L"CP950 (繁體 Big5)", L"950", L"-mcp=950", false },
            { L"CP936 (簡體 GBK)", L"936", L"-mcp=936", false },
            { L"CP932 (日文 Shift-JIS)", L"932", L"-mcp=932", false },
            { L"CP949 (韓文 EUC-KR)", L"949", L"-mcp=949", false }
        };

        struct ArchiveLoadedPayload
        {
            uint64_t generation = 0;
            std::wstring archivePath;
            std::wstring mcpArg;
            ArchiveListResult result;
        };

        struct UpdateCheckPayload
        {
            bool manual = false;
            bool networkOk = false;
            Version2 installed{};
            Version2 latest{};
        };

        int GetSystemSmallIconIndex(const std::wstring& fileName, bool isDir)
        {
            static int s_dirIcon = -1;
            static std::unordered_map<std::wstring, int> s_extIconCache;

            if (isDir)
            {
                if (s_dirIcon < 0)
                {
                    SHFILEINFOW sfi{};
                    if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                            SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES))
                        s_dirIcon = sfi.iIcon;
                    else
                        s_dirIcon = 0;
                }
                return s_dirIcon;
            }

            const std::wstring ext = GetExtensionLower(fileName);
            auto it = s_extIconCache.find(ext);
            if (it != s_extIconCache.end())
                return it->second;

            SHFILEINFOW sfi{};
            const std::wstring probe = ext.empty() ? L"file" : (L"x" + ext);
            const int iconIdx = SHGetFileInfoW(probe.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES) ? sfi.iIcon : 0;
            s_extIconCache.emplace(ext, iconIdx);
            return iconIdx;
        }

        const std::wstring& GetSystemFileTypeName(const std::wstring& fileName, bool isDir)
        {
            static std::wstring s_dirType;
            static std::unordered_map<std::wstring, std::wstring> s_extTypeCache;

            if (isDir)
            {
                if (s_dirType.empty())
                {
                    SHFILEINFOW sfi{};
                    if (SHGetFileInfoW(L"folder", FILE_ATTRIBUTE_DIRECTORY, &sfi, sizeof(sfi),
                            SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) && sfi.szTypeName[0] != L'\0')
                        s_dirType = sfi.szTypeName;
                    else
                        s_dirType = L"檔案資料夾";
                }
                return s_dirType;
            }

            const std::wstring ext = GetExtensionLower(fileName);
            auto it = s_extTypeCache.find(ext);
            if (it != s_extTypeCache.end())
                return it->second;

            SHFILEINFOW sfi{};
            const std::wstring probe = ext.empty() ? L"file" : (L"x" + ext);
            std::wstring typeName;
            if (SHGetFileInfoW(probe.c_str(), FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                    SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) && sfi.szTypeName[0] != L'\0')
                typeName = sfi.szTypeName;
            else
                typeName = L"檔案";

            return s_extTypeCache.emplace(ext, std::move(typeName)).first->second;
        }

        constexpr int kListColumnCount = 7;

        bool ContainsIgnoreCaseAscii(std::wstring_view hay, std::wstring_view needleLower)
        {
            if (needleLower.empty()) return true;
            if (hay.size() < needleLower.size()) return false;
            const size_t limit = hay.size() - needleLower.size();
            for (size_t i = 0; i <= limit; ++i)
            {
                bool match = true;
                for (size_t j = 0; j < needleLower.size(); ++j)
                {
                    wchar_t c = hay[i + j];
                    if (c >= L'A' && c <= L'Z')
                        c = static_cast<wchar_t>(c - L'A' + L'a');
                    if (c != needleLower[j])
                    {
                        match = false;
                        break;
                    }
                }
                if (match) return true;
            }
            return false;
        }

        std::wstring PickExtractFolder(HWND owner, const wchar_t* title)
        {
            std::wstring result;
            IFileOpenDialog* pDlg = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&pDlg))) && pDlg)
            {
                DWORD opts = 0;
                if (SUCCEEDED(pDlg->GetOptions(&opts)))
                    pDlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
                pDlg->SetTitle(title);
                if (SUCCEEDED(pDlg->Show(owner)))
                {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(pDlg->GetResult(&item)) && item)
                    {
                        PWSTR pPath = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &pPath)) && pPath)
                        {
                            result = pPath;
                            CoTaskMemFree(pPath);
                        }
                        item->Release();
                    }
                }
                pDlg->Release();
            }
            return result;
        }

        std::wstring WriteListFileUtf8(const std::vector<std::wstring>& paths)
        {
            wchar_t tempDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tempDir);
            wchar_t tempFile[MAX_PATH]{};
            GetTempFileNameW(tempDir, L"s7l", 0, tempFile);
            std::string utf8;
            for (const auto& p : paths)
            {
                utf8.append(WideToUtf8(p));
                utf8.append("\r\n");
            }
            HANDLE h = CreateFileW(tempFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD wr = 0;
                if (!utf8.empty()) WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &wr, nullptr);
                CloseHandle(h);
            }
            return tempFile;
        }

        // ==================== Zero-Lag Async Virtual File Drag-Out ====================
        std::atomic<uint64_t> g_dragTempSeq{ 0 };

        std::wstring MakeDragTempDir()
        {
            wchar_t tempDir[MAX_PATH]{};
            GetTempPathW(MAX_PATH, tempDir);
            const uint64_t seq = g_dragTempSeq.fetch_add(1, std::memory_order_relaxed);
            return std::wstring(tempDir) + L"Smart7zDragOut_" + std::to_wstring(GetTickCount64()) + L"_" + std::to_wstring(seq);
        }

        std::wstring ToBackslashes(std::wstring s)
        {
            for (wchar_t& ch : s)
                if (ch == L'/') ch = L'\\';
            while (!s.empty() && s.front() == L'\\') s.erase(s.begin());
            while (!s.empty() && s.back() == L'\\') s.pop_back();
            return s;
        }

        struct VirtualDragItem
        {
            std::wstring relativeDropPath;
            std::wstring archiveEntryPath;
            bool isDirectory = false;
            int64_t size = 0;
        };

        struct VirtualDragSpec
        {
            HWND ownerHwnd = nullptr;
            SevenZipInfo info;
            std::wstring archivePath;
            std::wstring mcpArg;
            std::wstring password;
            bool extractAll = false;
            std::wstring extractAllSubdir;
            std::vector<std::wstring> extractEntryPaths;
            std::vector<VirtualDragItem> items;
            std::wstring persistentTempRoot;
        };

        std::wstring GetWindowClassNameW(HWND hwnd)
        {
            if (!hwnd) return {};
            wchar_t cls[128]{};
            const int len = GetClassNameW(hwnd, cls, 128);
            return len > 0 ? std::wstring(cls, static_cast<size_t>(len)) : std::wstring();
        }

        std::wstring GetDesktopPath()
        {
            PWSTR pPath = nullptr;
            std::wstring out;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &pPath)) && pPath)
            {
                out = pPath;
                CoTaskMemFree(pPath);
            }
            return out;
        }

        // Resolves exact drop target filesystem folder for Windows Desktop or Explorer (incl. Win11 tabs)
        std::wstring ResolveDropTargetDirectory(POINT pt)
        {
            HWND hTarget = WindowFromPoint(pt);
            if (!hTarget)
                return {};
            HWND hRoot = GetAncestor(hTarget, GA_ROOT);
            if (!hRoot)
                return {};

            const std::wstring rootCls = GetWindowClassNameW(hRoot);
            const std::wstring targetCls = GetWindowClassNameW(hTarget);

            // 1. Desktop (Progman / WorkerW)
            if (rootCls == L"Progman" || rootCls == L"WorkerW")
            {
                if (targetCls == L"SysListView32" || targetCls == L"SHELLDLL_DefView" || targetCls == L"FolderView")
                {
                    if (rootCls == L"Progman" || FindWindowExW(hRoot, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr)
                        return GetDesktopPath();
                }
                return {};
            }

            // 2. Windows Explorer window (CabinetWClass) — skip Navigation Pane tree view
            if (rootCls != L"CabinetWClass")
                return {};
            if (targetCls == L"SysTreeView32")
                return {};

            HWND hActiveTab = FindWindowExW(hRoot, nullptr, L"ShellTabWindowClass", nullptr);
            IShellWindows* psw = nullptr;
            if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&psw))) || !psw)
                return {};

            std::wstring result;
            long count = 0;
            if (SUCCEEDED(psw->get_Count(&count)))
            {
                for (long i = 0; i < count && result.empty(); ++i)
                {
                    VARIANT vIdx;
                    VariantInit(&vIdx);
                    vIdx.vt = VT_I4;
                    vIdx.lVal = i;
                    IDispatch* pDisp = nullptr;
                    if (SUCCEEDED(psw->Item(vIdx, &pDisp)) && pDisp)
                    {
                        IWebBrowserApp* pWeb = nullptr;
                        if (SUCCEEDED(pDisp->QueryInterface(IID_PPV_ARGS(&pWeb))) && pWeb)
                        {
                            SHANDLE_PTR hwndPtr = 0;
                            if (SUCCEEDED(pWeb->get_HWND(&hwndPtr)) && reinterpret_cast<HWND>(hwndPtr) == hRoot)
                            {
                                IServiceProvider* pSp = nullptr;
                                if (SUCCEEDED(pWeb->QueryInterface(IID_PPV_ARGS(&pSp))) && pSp)
                                {
                                    IShellBrowser* pSb = nullptr;
                                    if (SUCCEEDED(pSp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&pSb))) && pSb)
                                    {
                                        HWND hTab = nullptr;
                                        pSb->GetWindow(&hTab);
                                        if (!hActiveTab || hTab == hActiveTab)
                                        {
                                            IShellView* pSv = nullptr;
                                            if (SUCCEEDED(pSb->QueryActiveShellView(&pSv)) && pSv)
                                            {
                                                IFolderView* pFv = nullptr;
                                                if (SUCCEEDED(pSv->QueryInterface(IID_PPV_ARGS(&pFv))) && pFv)
                                                {
                                                    IPersistFolder2* pPf = nullptr;
                                                    if (SUCCEEDED(pFv->GetFolder(IID_PPV_ARGS(&pPf))) && pPf)
                                                    {
                                                        PIDLIST_ABSOLUTE pidl = nullptr;
                                                        if (SUCCEEDED(pPf->GetCurFolder(&pidl)) && pidl)
                                                        {
                                                            wchar_t pathBuf[MAX_PATH * 2]{};
                                                            if (SHGetPathFromIDListW(pidl, pathBuf))
                                                                result = pathBuf;
                                                            CoTaskMemFree(pidl);
                                                        }
                                                        pPf->Release();
                                                    }
                                                    pFv->Release();
                                                }
                                                pSv->Release();
                                            }
                                        }
                                        pSb->Release();
                                    }
                                    pSp->Release();
                                }
                            }
                            pWeb->Release();
                        }
                        pDisp->Release();
                    }
                    VariantClear(&vIdx);
                }
            }
            psw->Release();
            return result;
        }

        void ExecuteDirectDragExtract(HWND owner, const VirtualDragSpec& spec, const std::wstring& targetDir)
        {
            if (targetDir.empty() || !DirectoryExistsW(targetDir) || !FileExistsW(spec.archivePath))
                return;

            const std::wstring workDir = GetParentDir(spec.archivePath);
            const std::wstring archiveName = GetFileName(spec.archivePath);
            ProgressResult pr{};

            if (spec.extractAll)
            {
                const std::wstring destDir = spec.extractAllSubdir.empty()
                    ? targetDir
                    : (targetDir + L"\\" + spec.extractAllSubdir);
                std::error_code ec;
                fs::create_directories(destDir, ec);
                const std::wstring args = SevenZipEngine::BuildExtractArgs(
                    spec.info, spec.archivePath, destDir, spec.mcpArg, spec.password, L"-aou");
                pr = RunSevenZipWithProgress(owner, L"拖拉解壓縮", archiveName, spec.info.cliPath, args, workDir, false);
            }
            else if (!spec.extractEntryPaths.empty())
            {
                bool anyNested = false;
                for (const auto& ep : spec.extractEntryPaths)
                    if (ep.find(L'\\') != std::wstring::npos || ep.find(L'/') != std::wstring::npos) { anyNested = true; break; }

                bool anyDir = false;
                for (const auto& it : spec.items)
                    if (it.isDirectory) { anyDir = true; break; }

                const std::wstring listFile = WriteListFileUtf8(spec.extractEntryPaths);

                if (!anyNested || !anyDir)
                {
                    // Root items preserve structure with 'x'; nested files flatten directly with 'e'
                    const wchar_t* verb = anyNested ? L"e" : L"x";
                    std::wstring args = std::wstring(verb) + L" -y -bsp1 -sccUTF-8 -mmt=on -aou ";
                    if (spec.info.SupportsMcp() && !spec.mcpArg.empty())
                        args.append(spec.mcpArg).push_back(L' ');
                    args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(spec.password)).append(L"\" ");
                    args.append(L"-scsUTF-8 -i@\"").append(listFile).append(L"\" ");
                    args.append(L"-o\"").append(TrimTrailingSlashes(targetDir)).append(L"\" ");
                    args.append(L"-- \"").append(spec.archivePath).push_back(L'"');

                    pr = RunSevenZipWithProgress(owner, L"拖拉解壓縮", archiveName, spec.info.cliPath, args, workDir, false);
                }
                else
                {
                    // Nested folder(s): extract to hidden sibling folder on SAME drive, O(1) MoveFileExW into targetDir
                    const std::wstring stageDir = targetDir + L"\\.s7z_drag_" + std::to_wstring(GetTickCount64());
                    std::error_code ec;
                    fs::create_directories(stageDir, ec);
                    SetFileAttributesW(stageDir.c_str(), FILE_ATTRIBUTE_HIDDEN);

                    std::wstring args = L"x -y -bsp1 -sccUTF-8 -mmt=on -aoa ";
                    if (spec.info.SupportsMcp() && !spec.mcpArg.empty())
                        args.append(spec.mcpArg).push_back(L' ');
                    args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(spec.password)).append(L"\" ");
                    args.append(L"-scsUTF-8 -i@\"").append(listFile).append(L"\" ");
                    args.append(L"-o\"").append(TrimTrailingSlashes(stageDir)).append(L"\" ");
                    args.append(L"-- \"").append(spec.archivePath).push_back(L'"');

                    pr = RunSevenZipWithProgress(owner, L"拖拉解壓縮", archiveName, spec.info.cliPath, args, workDir, false);

                    if (pr.exitCode == 0 && !pr.wasCancelled)
                    {
                        for (const auto& ep : spec.extractEntryPaths)
                        {
                            const std::wstring normEp = ToBackslashes(ep);
                            const std::wstring srcPath = stageDir + L"\\" + normEp;
                            const std::wstring baseName = GetFileName(normEp);
                            if (baseName.empty() || (!FileExistsW(srcPath) && !DirectoryExistsW(srcPath)))
                                continue;

                            std::wstring dstPath = targetDir + L"\\" + baseName;
                            if (FileExistsW(dstPath) || DirectoryExistsW(dstPath))
                            {
                                dstPath = DirectoryExistsW(srcPath)
                                    ? SevenZipEngine::GetUniqueDirectoryPath(targetDir, baseName)
                                    : SevenZipEngine::GetUniqueArchivePath(targetDir, SevenZipEngine::GetArchiveBaseName(baseName), GetExtensionLower(baseName));
                            }
                            MoveFileExW(srcPath.c_str(), dstPath.c_str(), MOVEFILE_WRITE_THROUGH);
                        }
                    }

                    fs::remove_all(stageDir, ec);
                }

                DeleteFileW(listFile.c_str());
            }

            if (pr.exitCode == 0 && !pr.wasCancelled)
            {
                SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, targetDir.c_str(), nullptr);
            }
            else if (!pr.wasCancelled && !pr.stderrUtf8.empty())
            {
                MessageBoxW(owner, Utf8ToWide(pr.stderrUtf8).c_str(), L"Smart7zLauncher - 拖拉解壓縮失敗", MB_OK | MB_ICONWARNING);
            }
        }

        CLIPFORMAT GetCfFileDescriptorW()
        {
            static const CLIPFORMAT cf = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
            return cf;
        }

        CLIPFORMAT GetCfFileContents()
        {
            static const CLIPFORMAT cf = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_FILECONTENTS));
            return cf;
        }

        class VirtualFileDataObject final : public IDataObject, public IDataObjectAsyncCapability
        {
        public:
            VirtualFileDataObject(VirtualDragSpec spec, std::shared_ptr<std::atomic<bool>> dropCommitted)
                : m_spec(std::move(spec)), m_dropCommitted(std::move(dropCommitted))
            {
            }

            // IUnknown
            HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override
            {
                if (!ppv) return E_POINTER;
                *ppv = nullptr;
                if (riid == IID_IUnknown || riid == IID_IDataObject)
                {
                    *ppv = static_cast<IDataObject*>(this);
                    AddRef();
                    return S_OK;
                }
                if (riid == IID_IDataObjectAsyncCapability)
                {
                    *ppv = static_cast<IDataObjectAsyncCapability*>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            ULONG __stdcall AddRef() override
            {
                return m_ref.fetch_add(1, std::memory_order_relaxed) + 1;
            }

            ULONG __stdcall Release() override
            {
                const ULONG next = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
                if (next == 0) delete this;
                return next;
            }

            // IDataObjectAsyncCapability
            HRESULT __stdcall SetAsyncMode(BOOL fDoOpAsync) override
            {
                m_asyncMode = (fDoOpAsync != FALSE);
                return S_OK;
            }

            HRESULT __stdcall GetAsyncMode(BOOL* pfIsOpAsync) override
            {
                if (!pfIsOpAsync) return E_INVALIDARG;
                *pfIsOpAsync = m_asyncMode ? TRUE : FALSE;
                return S_OK;
            }

            HRESULT __stdcall StartOperation(IBindCtx* pbcReserved) override
            {
                UNREFERENCED_PARAMETER(pbcReserved);
                m_inOperation.store(true, std::memory_order_release);
                return S_OK;
            }

            HRESULT __stdcall InOperation(BOOL* pfInAsyncOp) override
            {
                if (!pfInAsyncOp) return E_INVALIDARG;
                *pfInAsyncOp = m_inOperation.load(std::memory_order_acquire) ? TRUE : FALSE;
                return S_OK;
            }

            HRESULT __stdcall EndOperation(HRESULT hResult, IBindCtx* pbcReserved, DWORD dwEffects) override
            {
                UNREFERENCED_PARAMETER(hResult);
                UNREFERENCED_PARAMETER(pbcReserved);
                UNREFERENCED_PARAMETER(dwEffects);
                m_inOperation.store(false, std::memory_order_release);
                CleanupTempDir();
                return S_OK;
            }

            // IDataObject
            HRESULT __stdcall GetData(FORMATETC* pfmt, STGMEDIUM* pmed) override
            {
                if (!pfmt || !pmed) return E_INVALIDARG;
                pmed->tymed = TYMED_NULL;
                pmed->pUnkForRelease = nullptr;

                const HRESULT qhr = QueryGetData(pfmt);
                if (FAILED(qhr)) return qhr;

                if (pfmt->cfFormat == GetCfFileDescriptorW())
                {
                    const size_t count = m_spec.items.size();
                    const size_t bytes = offsetof(FILEGROUPDESCRIPTORW, fgd) + (count > 0 ? count : 1) * sizeof(FILEDESCRIPTORW);
                    HGLOBAL hMem = GlobalAlloc(GHND | GMEM_SHARE, bytes);
                    if (!hMem) return E_OUTOFMEMORY;

                    auto* fgd = static_cast<FILEGROUPDESCRIPTORW*>(GlobalLock(hMem));
                    if (!fgd)
                    {
                        GlobalFree(hMem);
                        return E_OUTOFMEMORY;
                    }

                    fgd->cItems = static_cast<UINT>(count);
                    for (size_t i = 0; i < count; ++i)
                    {
                        const auto& item = m_spec.items[i];
                        FILEDESCRIPTORW& fd = fgd->fgd[i];
                        fd.dwFlags = FD_ATTRIBUTES | (item.isDirectory ? 0u : static_cast<DWORD>(FD_FILESIZE));
                        fd.dwFileAttributes = item.isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                        if (!item.isDirectory)
                        {
                            const uint64_t sz = item.size > 0 ? static_cast<uint64_t>(item.size) : 0ull;
                            fd.nFileSizeLow = static_cast<DWORD>(sz & 0xFFFFFFFFull);
                            fd.nFileSizeHigh = static_cast<DWORD>((sz >> 32) & 0xFFFFFFFFull);
                        }
                        wcsncpy_s(fd.cFileName, MAX_PATH, item.relativeDropPath.c_str(), _TRUNCATE);
                    }

                    GlobalUnlock(hMem);
                    pmed->tymed = TYMED_HGLOBAL;
                    pmed->hGlobal = hMem;
                    pmed->pUnkForRelease = nullptr;
                    return S_OK;
                }

                if (pfmt->cfFormat == GetCfFileContents())
                {
                    if (pfmt->lindex < 0 || static_cast<size_t>(pfmt->lindex) >= m_spec.items.size())
                        return DV_E_LINDEX;

                    const auto& item = m_spec.items[static_cast<size_t>(pfmt->lindex)];
                    if (item.isDirectory)
                        return E_FAIL;

                    if (!EnsureExtracted())
                        return E_FAIL;

                    const std::wstring extractedPath = m_spec.extractAll
                        ? (m_tempDir + L"\\" + item.relativeDropPath)
                        : (m_tempDir + L"\\" + item.archiveEntryPath);

                    IStream* pStream = nullptr;
                    const HRESULT hr = SHCreateStreamOnFileEx(
                        extractedPath.c_str(),
                        STGM_READ | STGM_SHARE_DENY_WRITE,
                        FILE_ATTRIBUTE_NORMAL,
                        FALSE,
                        nullptr,
                        &pStream);
                    if (FAILED(hr) || !pStream)
                        return FAILED(hr) ? hr : E_FAIL;

                    pmed->tymed = TYMED_ISTREAM;
                    pmed->pstm = pStream;
                    pmed->pUnkForRelease = nullptr;
                    return S_OK;
                }

                if (pfmt->cfFormat == CF_HDROP)
                {
                    if (!m_dropCommitted || !m_dropCommitted->load(std::memory_order_acquire))
                        return DV_E_FORMATETC;

                    if (!EnsureExtracted(true, true))
                        return E_FAIL;

                    std::vector<std::wstring> paths;
                    if (m_spec.extractAll)
                    {
                        const std::wstring p = m_tempDir + L"\\" + m_spec.extractAllSubdir;
                        if (FileExistsW(p) || DirectoryExistsW(p))
                            paths.push_back(p);
                    }
                    else
                    {
                        for (const auto& ep : m_spec.extractEntryPaths)
                        {
                            const std::wstring p = m_tempDir + L"\\" + ToBackslashes(ep);
                            if (FileExistsW(p) || DirectoryExistsW(p))
                                paths.push_back(p);
                        }
                    }

                    if (paths.empty())
                        return E_FAIL;

                    size_t totalChars = 1; // trailing double-null
                    for (const auto& p : paths)
                        totalChars += p.size() + 1;

                    const size_t bytes = sizeof(DROPFILES) + totalChars * sizeof(wchar_t);
                    HGLOBAL hMem = GlobalAlloc(GHND | GMEM_SHARE, bytes);
                    if (!hMem) return E_OUTOFMEMORY;

                    auto* df = static_cast<DROPFILES*>(GlobalLock(hMem));
                    if (!df)
                    {
                        GlobalFree(hMem);
                        return E_OUTOFMEMORY;
                    }

                    df->pFiles = sizeof(DROPFILES);
                    df->fWide = TRUE;
                    wchar_t* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(df) + sizeof(DROPFILES));
                    for (const auto& p : paths)
                    {
                        std::memcpy(dst, p.c_str(), p.size() * sizeof(wchar_t));
                        dst += p.size();
                        *dst++ = L'\0';
                    }
                    *dst = L'\0';

                    GlobalUnlock(hMem);
                    m_hdropServed = true;
                    pmed->tymed = TYMED_HGLOBAL;
                    pmed->hGlobal = hMem;
                    pmed->pUnkForRelease = nullptr;
                    return S_OK;
                }

                return DV_E_FORMATETC;
            }

            HRESULT __stdcall GetDataHere(FORMATETC* pfmt, STGMEDIUM* pmed) override
            {
                UNREFERENCED_PARAMETER(pfmt);
                UNREFERENCED_PARAMETER(pmed);
                return E_NOTIMPL;
            }

            HRESULT __stdcall QueryGetData(FORMATETC* pfmt) override
            {
                if (!pfmt) return E_INVALIDARG;
                if (pfmt->dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;

                if (pfmt->cfFormat == GetCfFileDescriptorW())
                    return (pfmt->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_TYMED;

                if (pfmt->cfFormat == CF_HDROP)
                    return (pfmt->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_TYMED;

                if (pfmt->cfFormat == GetCfFileContents())
                {
                    if ((pfmt->tymed & TYMED_ISTREAM) == 0)
                        return DV_E_TYMED;
                    if (pfmt->lindex != -1 && (pfmt->lindex < 0 || static_cast<size_t>(pfmt->lindex) >= m_spec.items.size()))
                        return DV_E_LINDEX;
                    return S_OK;
                }

                return DV_E_FORMATETC;
            }

            HRESULT __stdcall GetCanonicalFormatEtc(FORMATETC* pformatectIn, FORMATETC* pformatetcOut) override
            {
                UNREFERENCED_PARAMETER(pformatectIn);
                if (!pformatetcOut) return E_INVALIDARG;
                pformatetcOut->ptd = nullptr;
                return DATA_S_SAMEFORMATETC;
            }

            HRESULT __stdcall SetData(FORMATETC* pformatetc, STGMEDIUM* pmedium, BOOL fRelease) override
            {
                UNREFERENCED_PARAMETER(pformatetc);
                UNREFERENCED_PARAMETER(pmedium);
                UNREFERENCED_PARAMETER(fRelease);
                return E_NOTIMPL;
            }

            HRESULT __stdcall EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC** ppenumFormatEtc) override
            {
                if (!ppenumFormatEtc) return E_POINTER;
                *ppenumFormatEtc = nullptr;
                if (dwDirection != DATADIR_GET) return E_NOTIMPL;

                FORMATETC fmts[3]{};
                fmts[0].cfFormat = GetCfFileDescriptorW();
                fmts[0].dwAspect = DVASPECT_CONTENT;
                fmts[0].lindex = -1;
                fmts[0].tymed = TYMED_HGLOBAL;

                fmts[1].cfFormat = GetCfFileContents();
                fmts[1].dwAspect = DVASPECT_CONTENT;
                fmts[1].lindex = -1;
                fmts[1].tymed = TYMED_ISTREAM;

                fmts[2].cfFormat = CF_HDROP;
                fmts[2].dwAspect = DVASPECT_CONTENT;
                fmts[2].lindex = -1;
                fmts[2].tymed = TYMED_HGLOBAL;

                return SHCreateStdEnumFmtEtc(3, fmts, ppenumFormatEtc);
            }

            HRESULT __stdcall DAdvise(FORMATETC* pformatetc, DWORD advf, IAdviseSink* pAdvSink, DWORD* pdwConnection) override
            {
                UNREFERENCED_PARAMETER(pformatetc);
                UNREFERENCED_PARAMETER(advf);
                UNREFERENCED_PARAMETER(pAdvSink);
                UNREFERENCED_PARAMETER(pdwConnection);
                return OLE_E_ADVISENOTSUPPORTED;
            }

            HRESULT __stdcall DUnadvise(DWORD dwConnection) override
            {
                UNREFERENCED_PARAMETER(dwConnection);
                return OLE_E_ADVISENOTSUPPORTED;
            }

            HRESULT __stdcall EnumDAdvise(IEnumSTATDATA** ppenumAdvise) override
            {
                UNREFERENCED_PARAMETER(ppenumAdvise);
                return OLE_E_ADVISENOTSUPPORTED;
            }

        private:
            ~VirtualFileDataObject()
            {
                CleanupTempDir();
            }

            void CleanupTempDir()
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_hdropServed)
                    return;
                if (!m_tempDir.empty())
                {
                    std::error_code ec;
                    fs::remove_all(m_tempDir, ec);
                    m_tempDir.clear();
                }
            }

            bool EnsureExtracted(bool usePersistentDir = false, bool showProgressIfLarge = false)
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                if (m_extractAttempted)
                    return m_extractOk;

                m_extractAttempted = true;
                if (!FileExistsW(m_spec.archivePath))
                    return false;

                std::error_code ec;
                if (usePersistentDir && !m_spec.persistentTempRoot.empty())
                {
                    const uint64_t seq = g_dragTempSeq.fetch_add(1, std::memory_order_relaxed) + 1;
                    m_tempDir = m_spec.persistentTempRoot + L"\\drag_" + std::to_wstring(seq);
                }
                else
                {
                    m_tempDir = MakeDragTempDir();
                }
                const std::wstring workDir = GetParentDir(m_spec.archivePath);

                int64_t totalBytes = 0;
                for (const auto& item : m_spec.items)
                    if (!item.isDirectory && item.size > 0) totalBytes += item.size;

                bool showProgress = showProgressIfLarge && (totalBytes >= 5LL * 1024 * 1024);
                if (showProgressIfLarge && !showProgress && !EqualsIgnoreCase(GetExtensionLower(m_spec.archivePath), L".zip"))
                {
                    std::error_code szEc;
                    const auto archBytes = fs::file_size(m_spec.archivePath, szEc);
                    if (!szEc && archBytes >= 10ULL * 1024 * 1024)
                        showProgress = true;
                }

                if (m_spec.extractAll)
                {
                    const std::wstring targetDir = m_tempDir + L"\\" + m_spec.extractAllSubdir;
                    fs::create_directories(targetDir, ec);

                    std::wstring args = showProgress ? L"x -y -bsp1 -mmt=on -sccUTF-8 -aoa " : L"x -y -mmt=on -sccUTF-8 -aoa ";
                    if (m_spec.info.SupportsMcp() && !m_spec.mcpArg.empty())
                        args.append(m_spec.mcpArg).push_back(L' ');
                    args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_spec.password)).append(L"\" ");
                    args.append(L"-o\"").append(TrimTrailingSlashes(targetDir)).append(L"\" ");
                    args.append(L"-- \"").append(m_spec.archivePath).push_back(L'"');

                    if (showProgress)
                    {
                        const auto pr = RunSevenZipWithProgress(m_spec.ownerHwnd, L"正在解壓檔案", GetFileName(m_spec.archivePath), m_spec.info.cliPath, args, workDir, false);
                        m_extractOk = (pr.exitCode == 0 && !pr.wasCancelled);
                    }
                    else
                    {
                        const auto res = SevenZipEngine::RunProcessCapture(m_spec.info.cliPath, args, workDir);
                        m_extractOk = (res.exitCode == 0);
                    }
                }
                else
                {
                    if (m_spec.extractEntryPaths.empty())
                        return false;
                    fs::create_directories(m_tempDir, ec);

                    const std::wstring listFile = WriteListFileUtf8(m_spec.extractEntryPaths);
                    std::wstring args = showProgress ? L"x -y -bsp1 -mmt=on -sccUTF-8 -scsUTF-8 " : L"x -y -mmt=on -sccUTF-8 -scsUTF-8 ";
                    if (m_spec.info.SupportsMcp() && !m_spec.mcpArg.empty())
                        args.append(m_spec.mcpArg).push_back(L' ');
                    args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_spec.password)).append(L"\" ");
                    args.append(L"-i@\"").append(listFile).append(L"\" ");
                    args.append(L"-o\"").append(TrimTrailingSlashes(m_tempDir)).append(L"\" ");
                    args.append(L"-- \"").append(m_spec.archivePath).push_back(L'"');

                    if (showProgress)
                    {
                        const auto pr = RunSevenZipWithProgress(m_spec.ownerHwnd, L"正在解壓檔案", GetFileName(m_spec.archivePath), m_spec.info.cliPath, args, workDir, false);
                        m_extractOk = (pr.exitCode == 0 && !pr.wasCancelled);
                    }
                    else
                    {
                        const auto res = SevenZipEngine::RunProcessCapture(m_spec.info.cliPath, args, workDir);
                        m_extractOk = (res.exitCode == 0);
                    }
                    DeleteFileW(listFile.c_str());
                }

                return m_extractOk;
            }

            std::atomic<ULONG> m_ref{ 1 };
            std::atomic<bool> m_inOperation{ false };
            bool m_asyncMode = false;
            VirtualDragSpec m_spec;
            std::shared_ptr<std::atomic<bool>> m_dropCommitted;

            std::mutex m_mutex;
            std::wstring m_tempDir;
            bool m_extractAttempted = false;
            bool m_extractOk = false;
            bool m_hdropServed = false;
        };

        class FileDropSource final : public IDropSource
        {
        public:
            explicit FileDropSource(std::shared_ptr<std::atomic<bool>> dropCommitted)
                : m_dropCommitted(std::move(dropCommitted))
            {
            }

            HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override
            {
                if (!ppv) return E_POINTER;
                *ppv = nullptr;
                if (riid == IID_IUnknown || riid == IID_IDropSource)
                {
                    *ppv = static_cast<IDropSource*>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            ULONG __stdcall AddRef() override
            {
                return m_ref.fetch_add(1, std::memory_order_relaxed) + 1;
            }

            ULONG __stdcall Release() override
            {
                const ULONG next = m_ref.fetch_sub(1, std::memory_order_acq_rel) - 1;
                if (next == 0) delete this;
                return next;
            }

            HRESULT __stdcall QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override
            {
                if (fEscapePressed)
                {
                    m_cancelledByEsc = true;
                    return DRAGDROP_S_CANCEL;
                }
                if ((grfKeyState & MK_LBUTTON) == 0)
                {
                    if (m_lastDropEffect != DROPEFFECT_NONE)
                    {
                        POINT pt{};
                        GetCursorPos(&pt);
                        const std::wstring dir = ResolveDropTargetDirectory(pt);
                        if (!dir.empty() && DirectoryExistsW(dir))
                        {
                            m_resolvedDropDir = dir;
                            m_interceptedDirectExtract = true;
                            return DRAGDROP_S_CANCEL;
                        }
                    }
                    if (m_dropCommitted)
                        m_dropCommitted->store(true, std::memory_order_release);
                    return DRAGDROP_S_DROP;
                }
                return S_OK;
            }

            HRESULT __stdcall GiveFeedback(DWORD dwEffect) override
            {
                m_lastDropEffect = dwEffect;
                return DRAGDROP_S_USEDEFAULTCURSORS;
            }

            bool WasIntercepted() const { return m_interceptedDirectExtract && !m_cancelledByEsc; }
            const std::wstring& GetResolvedDropDir() const { return m_resolvedDropDir; }

        private:
            ~FileDropSource() = default;
            std::atomic<ULONG> m_ref{ 1 };
            std::shared_ptr<std::atomic<bool>> m_dropCommitted;
            DWORD m_lastDropEffect = DROPEFFECT_NONE;
            bool m_cancelledByEsc = false;
            bool m_interceptedDirectExtract = false;
            std::wstring m_resolvedDropDir;
        };

        void PerformOleFileDragOut(VirtualDragSpec spec)
        {
            if (spec.items.empty()) return;
            HWND owner = spec.ownerHwnd;
            VirtualDragSpec directSpec = spec;
            auto dropCommitted = std::make_shared<std::atomic<bool>>(false);
            auto* dataObj = new VirtualFileDataObject(std::move(spec), dropCommitted);
            auto* dropSource = new FileDropSource(dropCommitted);
            DWORD effect = DROPEFFECT_NONE;
            DoDragDrop(dataObj, dropSource, DROPEFFECT_COPY, &effect);

            const bool intercepted = dropSource->WasIntercepted();
            const std::wstring dropDir = dropSource->GetResolvedDropDir();
            dropSource->Release();
            dataObj->Release();

            if (intercepted && !dropDir.empty())
            {
                ExecuteDirectDragExtract(owner, directSpec, dropDir);
            }
        }

        bool IsSupportedArchiveExt(const std::wstring& path)
        {
            const std::wstring ext = GetExtensionLower(path);
            return ext == L".zip" || ext == L".7z" || ext == L".rar" || ext == L".tar" ||
                   ext == L".gz" || ext == L".xz" || ext == L".bz2" || ext == L".iso" || ext == L".001";
        }

        bool IsSafeArchiveFileName(const std::wstring& name)
        {
            if (name.empty() || name == L"." || name == L"..")
                return false;
            for (wchar_t ch : name)
            {
                if (ch < 0x20 || ch == L'/' || ch == L'\\' || ch == L':')
                    return false;
            }
            return true;
        }

        bool IsDangerousExecutableExt(const std::wstring& name)
        {
            static const wchar_t* const kDangerousExts[] = {
                L".exe", L".bat", L".cmd", L".com", L".msi", L".msp",
                L".vbs", L".vbe", L".js", L".jse", L".wsf", L".wsh",
                L".ps1", L".scr", L".pif", L".lnk", L".hta", L".reg",
                L".cpl", L".jar"
            };
            const std::wstring ext = GetExtensionLower(name);
            for (const wchar_t* d : kDangerousExts)
            {
                if (ext == d)
                    return true;
            }
            return false;
        }

        std::wstring NormalizeArchiveSubFolder(std::wstring s)
        {
            for (wchar_t& ch : s)
                if (ch == L'/') ch = L'\\';
            while (!s.empty() && (s.front() == L'\\' || s.front() == L' ')) s.erase(s.begin());
            while (!s.empty() && (s.back() == L'\\' || s.back() == L' ')) s.pop_back();
            return s;
        }

        class ArchiveViewerApp
        {
        public:
            ArchiveViewerApp(const SevenZipInfo& info, const std::wstring& initialArchive)
                : m_info(info), m_initialArchive(initialArchive), m_settings(UiSettings::Load())
            {
                m_previewVisible = m_settings.previewVisible;
                wchar_t tempDir[MAX_PATH]{};
                GetTempPathW(MAX_PATH, tempDir);
                m_previewTempRoot = std::wstring(tempDir) + L"Smart7zPreview_" + std::to_wstring(GetCurrentProcessId());
            }

            ~ArchiveViewerApp()
            {
                std::error_code ec;
                if (!m_previewTempRoot.empty())
                    fs::remove_all(m_previewTempRoot, ec);
                DeleteFonts();
            }

            int Run()
            {
                const wchar_t* kCls = L"Smart7zArchiveViewer";
                RegisterWindowClassOnce(kCls, StaticWndProc, GetTheme().hBrSurfaceAlt);

                m_dpi = GetDpiScaleForWindow(nullptr);
                const int winW = ScalePx(m_settings.windowWidth, m_dpi);
                const int winH = ScalePx(m_settings.windowHeight, m_dpi);

                m_hwnd = CreateWindowExW(
                    0, kCls, L"Smart7zLauncher",
                    WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                    CW_USEDEFAULT, CW_USEDEFAULT, winW, winH,
                    nullptr, nullptr, GetModuleHandleW(nullptr), this);
                if (!m_hwnd)
                    return 1;

                // Re-query exact monitor DPI once handle exists
                const float realDpi = GetDpiScaleForWindow(m_hwnd);
                if (std::abs(realDpi - m_dpi) >= 0.01f)
                    m_dpi = realDpi;

                CreateFonts();
                CreateControls();
                LayoutAll();
                if (!m_initialArchive.empty() && FileExistsW(m_initialArchive))
                    StartLoadArchive(m_initialArchive, true);
                CenterWindowOnMonitor(m_hwnd, nullptr);
                ShowWindow(m_hwnd, m_settings.windowMaximized ? SW_SHOWMAXIMIZED : SW_SHOW);
                UpdateWindow(m_hwnd);

                StartUpdateCheck(false);

                MSG msg{};
                while (GetMessageW(&msg, nullptr, 0, 0) > 0)
                {
                    if (msg.message == WM_KEYDOWN)
                    {
                        if (HandleGlobalKeyDown(msg.wParam))
                            continue;
                    }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                return static_cast<int>(msg.wParam);
            }

        private:
            static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
            {
                ArchiveViewerApp* self = nullptr;
                if (msg == WM_CREATE)
                {
                    self = reinterpret_cast<ArchiveViewerApp*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
                    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
                    self->m_hwnd = hwnd;
                    ApplyModernTitleBar(hwnd);
                    DragAcceptFiles(hwnd, TRUE);
                    return 0;
                }
                self = reinterpret_cast<ArchiveViewerApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                if (self)
                    return self->HandleMessage(msg, wParam, lParam);
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            }

            void CreateFonts()
            {
                DeleteFonts();
                m_hFontBody = CreateUiFont(92, m_dpi, false);
                m_hFontBold = CreateUiFont(92, m_dpi, true);
                m_hFontSmall = CreateUiFont(85, m_dpi, false);
            }

            void DeleteFonts()
            {
                if (m_hFontBody) { DeleteObject(m_hFontBody); m_hFontBody = nullptr; }
                if (m_hFontBold) { DeleteObject(m_hFontBold); m_hFontBold = nullptr; }
                if (m_hFontSmall) { DeleteObject(m_hFontSmall); m_hFontSmall = nullptr; }
            }

            void CreateControls()
            {
                const auto& t = GetTheme();
                auto mkBtn = [&](const wchar_t* txt, int id, HFONT f, const wchar_t* tip) -> HWND {
                    HWND h = CreateWindowExW(0, L"BUTTON", txt, WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                        0, 0, 60, 30, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
                    SubclassHoverButton(h);
                    if (tip) CreateTooltipForControl(m_hwnd, h, tip);
                    return h;
                };

                m_hBtnOpen = mkBtn(L"", kIdBtnOpen, m_hFontBody, L"開啟壓縮檔 (Ctrl+O)");
                m_hBtnCompress = mkBtn(L"", kIdBtnCompress, m_hFontBody, L"建立新壓縮檔 (Ctrl+N)");
                m_hBtnSmartExtract = mkBtn(L"智慧解壓", kIdBtnSmartExtract, m_hFontBold, L"自動判斷單一資料夾並修正編碼後解壓");
                m_hBtnExtractMenu = mkBtn(L"", kIdBtnExtractMenu, m_hFontBody, L"解壓縮與測試選項");
                m_hBtnEncoding = mkBtn(L"自動", kIdBtnEncodingMenu, m_hFontBody, L"切換檔名編碼");
                m_hBtnOptions = mkBtn(L"", kIdBtnOptionsMenu, m_hFontBody, L"選項與設定");

                m_hBtnUp = mkBtn(L"", kIdBtnUp, m_hFontBody, L"回上一層 (Backspace)");

                // Flat borderless EDIT controls — clean 1px border frames are painted in WM_PAINT
                m_hTxtPath = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_READONLY | ES_AUTOHSCROLL,
                    0, 0, 200, 20, m_hwnd, nullptr, nullptr, nullptr);
                SendMessageW(m_hTxtPath, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);

                m_hTxtSearch = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                    0, 0, 180, 20, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTxtSearch)), nullptr, nullptr);
                SendMessageW(m_hTxtSearch, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                SendMessageW(m_hTxtSearch, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"搜尋檔案..."));

                m_hBtnClearSearch = CreateWindowExW(0, L"BUTTON", L"×", WS_CHILD | BS_OWNERDRAW,
                    0, 0, 20, 20, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnClearSearch)), nullptr, nullptr);
                SendMessageW(m_hBtnClearSearch, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                SubclassHoverButton(m_hBtnClearSearch);

                // Attach shared system small image list for real Windows per-extension icons
                SHFILEINFOW sfi{};
                m_sysImageList = reinterpret_cast<HIMAGELIST>(
                    SHGetFileInfoW(L"x.zip", FILE_ATTRIBUTE_NORMAL, &sfi, sizeof(sfi),
                        SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES));

                m_hTree = CreateWindowExW(0, WC_TREEVIEWW, nullptr,
                    WS_CHILD | WS_VISIBLE | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT,
                    0, 0, 200, 200, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTreeView)), nullptr, nullptr);
                SendMessageW(m_hTree, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                TreeView_SetBkColor(m_hTree, t.sidebarBg);
                TreeView_SetTextColor(m_hTree, t.textPrimary);
                TreeView_SetItemHeight(m_hTree, ScalePx(26, m_dpi));
                TreeView_SetExtendedStyle(m_hTree, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
                SetWindowTheme(m_hTree, t.isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
                if (m_sysImageList)
                    TreeView_SetImageList(m_hTree, m_sysImageList, TVSIL_NORMAL);

                m_preview.Create(m_hwnd, m_dpi);
                m_preview.onRequestExternalOpen = [this]() { ActivateSelectedItem(); };
                m_preview.onRequestPasswordPrompt = [this]() { PromptAndSetPassword(true); };
                if (!m_previewVisible)
                    ShowWindow(m_preview.GetHwnd(), SW_HIDE);

                m_hList = CreateWindowExW(0, WC_LISTVIEWW, nullptr,
                    WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SHAREIMAGELISTS | LVS_OWNERDATA,
                    0, 0, 400, 300, m_hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdListView)), nullptr, nullptr);
                SendMessageW(m_hList, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                ListView_SetExtendedListViewStyle(m_hList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
                ListView_SetBkColor(m_hList, t.surface);
                ListView_SetTextBkColor(m_hList, t.surface);
                ListView_SetTextColor(m_hList, t.textPrimary);
                SetWindowTheme(m_hList, t.isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
                if (m_sysImageList)
                    ListView_SetImageList(m_hList, m_sysImageList, LVSIL_SMALL);

                const struct { const wchar_t* name; int w; int fmt; } cols[] = {
                    { L"名稱", 300, LVCFMT_LEFT },
                    { L"類型", 116, LVCFMT_LEFT },
                    { L"大小", 92, LVCFMT_RIGHT },
                    { L"壓縮大小", 92, LVCFMT_RIGHT },
                    { L"修改日期", 144, LVCFMT_LEFT },
                    { L"屬性", 72, LVCFMT_CENTER },
                    { L"CRC", 88, LVCFMT_CENTER }
                };
                for (int i = 0; i < kListColumnCount; ++i)
                {
                    LVCOLUMNW col{};
                    col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
                    col.pszText = const_cast<LPWSTR>(cols[i].name);
                    col.cx = ScalePx(cols[i].w, m_dpi);
                    col.fmt = cols[i].fmt;
                    ListView_InsertColumn(m_hList, i, &col);
                }

                UpdateStatusBar(L"請點擊「開啟」或直接拖曳壓縮檔至此視窗");
            }

            void LayoutAll()
            {
                if (!m_hwnd) return;
                RECT cr{};
                GetClientRect(m_hwnd, &cr);
                const int w = cr.right - cr.left;
                const int h = cr.bottom - cr.top;
                auto S = [this](int v) { return ScalePx(v, m_dpi); };

                const int pad = S(10);
                const int tbH = S(44);
                const int navH = S(38);
                const int sbH = S(26);

                // Toolbar buttons (matching C# icon-first Fluent layout)
                HDWP hdwp = BeginDeferWindowPos(14);
                auto deferMove = [&](HWND hCtrl, int mx, int my, int mw, int mh) {
                    if (!hCtrl) return;
                    if (hdwp)
                        hdwp = DeferWindowPos(hdwp, hCtrl, nullptr, mx, my, mw, mh, SWP_NOZORDER | SWP_NOACTIVATE);
                    else
                        MoveWindow(hCtrl, mx, my, mw, mh, FALSE);
                };

                int x = pad;
                const int btnY = S(7);
                const int btnH = S(30);
                const int iconBtnW = S(34);
                deferMove(m_hBtnOpen, x, btnY, iconBtnW, btnH); x += iconBtnW + S(4);
                deferMove(m_hBtnCompress, x, btnY, iconBtnW, btnH); x += iconBtnW + S(14);
                deferMove(m_hBtnSmartExtract, x, btnY, S(104), btnH); x += S(108);
                deferMove(m_hBtnExtractMenu, x, btnY, S(46), btnH); x += S(58);
                deferMove(m_hBtnEncoding, x, btnY, S(82), btnH);
                deferMove(m_hBtnOptions, std::max(x + S(88), w - pad - S(46)), btnY, S(46), btnH);

                // Navigation & search bar with flat painted border frames
                const int navY = tbH + S(5);
                const int boxH = S(28);
                const int searchW = S(220);
                const int pathX = pad + S(32) + S(8);
                const int searchX = std::max(pathX + S(100), w - pad - searchW);
                const int pathW = std::max(60, searchX - S(8) - pathX);

                m_pathFrameRc = { pathX, navY, pathX + pathW, navY + boxH };
                m_searchFrameRc = { searchX, navY, searchX + searchW, navY + boxH };

                deferMove(m_hBtnUp, pad, navY, S(32), boxH);
                const int editInsetY = std::max(S(3), (boxH - S(18)) / 2);
                deferMove(m_hTxtPath, pathX + S(8), navY + editInsetY, std::max(20, pathW - S(16)), boxH - editInsetY * 2);
                const int clearW = S(22);
                deferMove(m_hTxtSearch, searchX + S(8), navY + editInsetY, std::max(20, searchW - S(12) - clearW), boxH - editInsetY * 2);
                deferMove(m_hBtnClearSearch, searchX + searchW - clearW - S(2), navY + S(2), clearW, boxH - S(4));

                const int bodyY = tbH + navH;
                const int bodyH = std::max(80, h - bodyY - sbH);
                const int splitW = S(4);

                int outerX = ScalePx(m_settings.outerSplitterDistance, m_dpi);
                outerX = std::clamp(outerX, S(140), std::max(S(140), w - S(220)));

                m_vSplitterRc = { outerX, bodyY, outerX + splitW, bodyY + bodyH };

                if (m_previewVisible)
                {
                    int leftH = ScalePx(m_settings.leftSplitterDistance, m_dpi);
                    leftH = std::clamp(leftH, S(80), std::max(S(80), bodyH - S(100)));
                    m_hSplitterRc = { 0, bodyY + leftH, outerX, bodyY + leftH + splitW };
                    deferMove(m_hTree, 0, bodyY, outerX, leftH);
                    deferMove(m_preview.GetHwnd(), 0, bodyY + leftH + splitW, outerX, std::max(40, bodyH - leftH - splitW));
                    if (hdwp) EndDeferWindowPos(hdwp);
                    ShowWindow(m_preview.GetHwnd(), SW_SHOW);
                }
                else
                {
                    m_hSplitterRc = {};
                    deferMove(m_hTree, 0, bodyY, outerX, bodyH);
                    deferMove(m_hList, outerX + splitW, bodyY, std::max(60, w - outerX - splitW), bodyH);
                    if (hdwp) EndDeferWindowPos(hdwp);
                    ShowWindow(m_preview.GetHwnd(), SW_HIDE);
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                    return;
                }

                MoveWindow(m_hList, outerX + splitW, bodyY, std::max(60, w - outerX - splitW), bodyH, FALSE);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }

            void ApplyDpiScale(float newDpi, const RECT* suggested)
            {
                const float oldDpi = m_dpi;
                if (std::abs(newDpi - oldDpi) < 0.01f && !suggested)
                    return;

                const float ratio = oldDpi > 0.01f ? (newDpi / oldDpi) : 1.0f;
                m_dpi = newDpi;
                CreateFonts();

                for (HWND h : { m_hBtnOpen, m_hBtnCompress, m_hBtnExtractMenu, m_hBtnEncoding, m_hBtnOptions, m_hBtnUp, m_hBtnClearSearch, m_hTxtPath, m_hTxtSearch, m_hTree, m_hList })
                {
                    if (h) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBody), TRUE);
                }
                SendMessageW(m_hBtnSmartExtract, WM_SETFONT, reinterpret_cast<WPARAM>(m_hFontBold), TRUE);
                TreeView_SetItemHeight(m_hTree, ScalePx(26, m_dpi));

                for (int i = 0; i < kListColumnCount; ++i)
                {
                    const int curW = ListView_GetColumnWidth(m_hList, i);
                    ListView_SetColumnWidth(m_hList, i, std::max(ScalePx(48, m_dpi), static_cast<int>(curW * ratio)));
                }

                m_preview.ApplyDpiScale(m_dpi);

                if (suggested)
                {
                    SetWindowPos(m_hwnd, nullptr, suggested->left, suggested->top,
                        suggested->right - suggested->left, suggested->bottom - suggested->top,
                        SWP_NOZORDER | SWP_NOACTIVATE);
                }
                LayoutAll();
            }

            void UpdateStatusBar(const std::wstring& message = L"")
            {
                if (!message.empty())
                {
                    m_statusLeft = message;
                }
                else
                {
                    int files = 0, dirs = 0;
                    int64_t raw = 0, packed = 0;
                    for (const auto& e : m_entries)
                    {
                        if (e.isDirectory) ++dirs;
                        else { ++files; raw += e.size; packed += e.packedSize; }
                    }
                    m_statusLeft = L"共 " + std::to_wstring(files) + L" 個檔案、" + std::to_wstring(dirs) + L" 個資料夾" +
                        (raw > 0 ? (L"  •  " + FormatBytes(raw) + L" / " + FormatBytes(packed)) : L"") +
                        (!m_currentPassword.empty() ? L"  •  已解鎖" : L"");
                }

                const int sel = m_hList ? ListView_GetSelectedCount(m_hList) : 0;
                m_statusSelection = sel > 0 ? (L"選取 " + std::to_wstring(sel) + L" 項") : L"未選取";
                m_statusEncoding = m_activeMcpArg.empty()
                    ? L"編碼: 自動"
                    : (L"編碼: " + m_activeMcpArg.substr(5));

                if (m_hwnd)
                {
                    RECT cr{};
                    GetClientRect(m_hwnd, &cr);
                    RECT sbRc{ 0, std::max(0L, cr.bottom - ScalePx(26, m_dpi)), cr.right, cr.bottom };
                    InvalidateRect(m_hwnd, &sbRc, FALSE);
                }
            }

            void StartLoadArchive(const std::wstring& path, bool resetEncoding)
            {
                if (!FileExistsW(path))
                    return;

                if (!EqualsIgnoreCase(m_currentArchive, path))
                {
                    m_currentPassword.clear();
                    m_savedPwdChecked = false;
                    m_currentFolder.clear();
                    SetWindowTextW(m_hTxtSearch, L"");
                }
                m_currentArchive = path;
                if (resetEncoding)
                {
                    m_selectedEncodingIdx = 0;
                    SetWindowTextW(m_hBtnEncoding, L"自動");
                }

                const auto enc = kEncodings[m_selectedEncodingIdx];
                const std::wstring pwd = m_currentPassword;
                const uint64_t gen = m_loadGen.fetch_add(1) + 1;
                m_isLoading = true;
                UpdateStatusBar(L"正在讀取壓縮檔內容...");

                HWND hwnd = m_hwnd;
                SevenZipInfo info = m_info;
                std::thread([=]() {
                    auto* payload = new ArchiveLoadedPayload();
                    payload->generation = gen;
                    payload->archivePath = path;

                    if (ZipFastReader::TryFastListZipEntries(path, enc.isAuto, enc.mcpArg, payload->mcpArg, payload->result))
                    {
                        PostMessageW(hwnd, kMsgArchiveLoaded, 0, reinterpret_cast<LPARAM>(payload));
                        return;
                    }

                    payload->mcpArg = enc.isAuto
                        ? (info.SupportsMcp() ? ZipFastReader::DetectMcpArgument(path) : L"")
                        : enc.mcpArg;
                    payload->result = SevenZipEngine::ListArchiveEntries(info, path, payload->mcpArg, pwd);
                    PostMessageW(hwnd, kMsgArchiveLoaded, 0, reinterpret_cast<LPARAM>(payload));
                }).detach();
            }

            void OnArchiveLoaded(ArchiveLoadedPayload* payload)
            {
                if (!payload) return;
                if (payload->generation != m_loadGen.load())
                {
                    delete payload;
                    return;
                }
                m_isLoading = false;

                m_activeMcpArg = payload->mcpArg;
                if (payload->result.requiresPassword)
                {
                    if (m_currentPassword.empty())
                    {
                        const std::wstring saved = PasswordStore::TryFindWorkingPassword(m_info, m_currentArchive, m_activeMcpArg);
                        if (!saved.empty())
                        {
                            m_currentPassword = saved;
                            delete payload;
                            StartLoadArchive(m_currentArchive, false);
                            return;
                        }
                    }

                    auto pwd = ShowPasswordDialog(m_hwnd, L"輸入壓縮檔密碼", payload->result.errorMessage);
                    delete payload;
                    if (pwd.has_value())
                    {
                        m_currentPassword = *pwd;
                        StartLoadArchive(m_currentArchive, false);
                    }
                    else
                    {
                        m_entries.clear();
                        m_entriesByParent.clear();
                        PopulateTree();
                        PopulateList();
                        m_preview.ShowEmpty(L"已取消密碼輸入");
                        UpdateStatusBar(L"需要密碼才能開啟此壓縮檔");
                    }
                    return;
                }

                if (!payload->result.success)
                {
                    MessageBoxW(m_hwnd, payload->result.errorMessage.c_str(), L"無法讀取壓縮檔", MB_OK | MB_ICONERROR);
                    delete payload;
                    UpdateStatusBar(L"讀取失敗");
                    return;
                }

                m_entries = std::move(payload->result.entries);
                m_entriesByParent = std::move(payload->result.entriesByParent);
                delete payload;

                const std::wstring title = GetFileName(m_currentArchive) + L" - Smart7zLauncher";
                SetWindowTextW(m_hwnd, title.c_str());

                PopulateTree();
                PopulateList();
                m_preview.ShowEmpty(L"選取檔案以即時預覽內容");
                UpdateStatusBar();
                StartAutoResolveSavedPasswordAsync();
            }

            void StartAutoResolveSavedPasswordAsync()
            {
                if (m_currentArchive.empty() || !m_currentPassword.empty() || m_savedPwdChecked)
                    return;

                std::wstring sample;
                int64_t bestSize = -1;
                for (const auto& entry : m_entries)
                {
                    if (!entry.isDirectory && entry.isEncrypted)
                    {
                        if (bestSize < 0 || entry.size < bestSize)
                        {
                            bestSize = entry.size;
                            sample = entry.fullPath;
                        }
                    }
                }
                if (sample.empty())
                {
                    m_savedPwdChecked = true;
                    return;
                }

                HWND hwnd = m_hwnd;
                const uint64_t gen = m_loadGen.load();
                SevenZipInfo info = m_info;
                const std::wstring path = m_currentArchive;
                const std::wstring mcp = m_activeMcpArg;
                std::thread([hwnd, gen, info, path, mcp, sample]() {
                    auto* payload = new SavedPasswordPayload();
                    payload->generation = gen;
                    payload->password = PasswordStore::TryFindWorkingPassword(info, path, mcp, sample);
                    PostMessageW(hwnd, kMsgSavedPasswordResolved, 0, reinterpret_cast<LPARAM>(payload));
                }).detach();
            }

            void OnSavedPasswordResolved(SavedPasswordPayload* payload)
            {
                if (!payload) return;
                const uint64_t gen = payload->generation;
                std::wstring resolved = std::move(payload->password);
                delete payload;

                if (gen != m_loadGen.load())
                    return;

                m_savedPwdChecked = true;
                if (!resolved.empty() && m_currentPassword.empty())
                {
                    m_currentPassword = std::move(resolved);
                    UpdateStatusBar();
                    if (m_previewVisible && ListView_GetSelectedCount(m_hList) == 1)
                        UpdatePreviewForSelection();
                }
            }

            void PopulateTree()
            {
                m_suppressTree = true;
                SendMessageW(m_hTree, WM_SETREDRAW, FALSE, 0);
                TreeView_DeleteAllItems(m_hTree);
                m_treePaths.clear();

                if (!m_currentArchive.empty())
                {
                    const int archIcon = GetSystemSmallIconIndex(m_currentArchive, false);
                    const int dirIcon = GetSystemSmallIconIndex(L"folder", true);
                    std::wstring rootName = GetFileName(m_currentArchive);

                    TVINSERTSTRUCTW tvis{};
                    tvis.hParent = TVI_ROOT;
                    tvis.hInsertAfter = TVI_LAST;
                    tvis.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
                    tvis.item.pszText = const_cast<LPWSTR>(rootName.c_str());
                    tvis.item.iImage = archIcon;
                    tvis.item.iSelectedImage = archIcon;
                    HTREEITEM hRoot = TreeView_InsertItem(m_hTree, &tvis);
                    m_treePaths[hRoot] = L"";

                    std::unordered_map<std::wstring, HTREEITEM> map;
                    map[L""] = hRoot;

                    std::vector<size_t> dirIndices;
                    for (size_t i = 0; i < m_entries.size(); ++i)
                        if (m_entries[i].isDirectory) dirIndices.push_back(i);
                    std::sort(dirIndices.begin(), dirIndices.end(), [this](size_t a, size_t b) {
                        return StrCmpLogicalW(m_entries[a].fullPath.c_str(), m_entries[b].fullPath.c_str()) < 0;
                    });

                    for (size_t idx : dirIndices)
                    {
                        const auto& d = m_entries[idx];
                        const std::wstring pKey = ToLowerAscii(d.parentPath);
                        HTREEITEM hParent = map.count(pKey) ? map[pKey] : hRoot;
                        TVINSERTSTRUCTW child{};
                        child.hParent = hParent;
                        child.hInsertAfter = TVI_LAST;
                        child.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
                        child.item.pszText = const_cast<LPWSTR>(d.name.c_str());
                        child.item.iImage = dirIcon;
                        child.item.iSelectedImage = dirIcon;
                        HTREEITEM hNode = TreeView_InsertItem(m_hTree, &child);
                        map[ToLowerAscii(d.fullPath)] = hNode;
                        m_treePaths[hNode] = d.fullPath;
                    }

                    TreeView_Expand(m_hTree, hRoot, TVE_EXPAND);
                    TreeView_SelectItem(m_hTree, hRoot);
                }

                SendMessageW(m_hTree, WM_SETREDRAW, TRUE, 0);
                InvalidateRect(m_hTree, nullptr, FALSE);
                m_suppressTree = false;
            }

            void PopulateList()
            {
                SendMessageW(m_hList, WM_SETREDRAW, FALSE, 0);
                ListView_SetItemState(m_hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
                m_visibleIndices.clear();

                if (m_currentArchive.empty())
                {
                    m_activeSearchQuery.clear();
                    ListView_SetItemCountEx(m_hList, 0, LVSICF_NOINVALIDATEALL);
                    SetWindowTextW(m_hTxtPath, L"");
                    SendMessageW(m_hList, WM_SETREDRAW, TRUE, 0);
                    InvalidateRect(m_hList, nullptr, FALSE);
                    return;
                }

                wchar_t qBuf[256]{};
                GetWindowTextW(m_hTxtSearch, qBuf, 256);
                m_activeSearchQuery = ToLowerAscii(qBuf);

                if (!m_activeSearchQuery.empty())
                {
                    SetWindowTextW(m_hTxtPath, (GetFileName(m_currentArchive) + L"  [搜尋: " + qBuf + L"]").c_str());
                    for (size_t i = 0; i < m_entries.size(); ++i)
                    {
                        if (ContainsIgnoreCaseAscii(m_entries[i].fullPath, m_activeSearchQuery))
                            m_visibleIndices.push_back(i);
                    }
                }
                else
                {
                    const std::wstring pathDisp = m_currentFolder.empty()
                        ? GetFileName(m_currentArchive)
                        : (GetFileName(m_currentArchive) + L" \\ " + m_currentFolder);
                    SetWindowTextW(m_hTxtPath, pathDisp.c_str());

                    auto it = m_entriesByParent.find(ToLowerAscii(m_currentFolder));
                    if (it != m_entriesByParent.end())
                        m_visibleIndices = it->second;
                }

                std::sort(m_visibleIndices.begin(), m_visibleIndices.end(), [this](size_t a, size_t b) {
                    const auto& ea = m_entries[a];
                    const auto& eb = m_entries[b];
                    if (ea.isDirectory != eb.isDirectory)
                        return ea.isDirectory;
                    int cmp = 0;
                    switch (m_sortCol)
                    {
                    case 1: cmp = StrCmpLogicalW(GetSystemFileTypeName(ea.name, ea.isDirectory).c_str(), GetSystemFileTypeName(eb.name, eb.isDirectory).c_str()); break;
                    case 2: cmp = (ea.size < eb.size) ? -1 : (ea.size > eb.size ? 1 : 0); break;
                    case 3: cmp = (ea.packedSize < eb.packedSize) ? -1 : (ea.packedSize > eb.packedSize ? 1 : 0); break;
                    case 4: cmp = _wcsicmp(ea.modified.c_str(), eb.modified.c_str()); break;
                    case 5: cmp = _wcsicmp(ea.attributes.c_str(), eb.attributes.c_str()); break;
                    case 6: cmp = _wcsicmp(ea.crc.c_str(), eb.crc.c_str()); break;
                    default: cmp = StrCmpLogicalW(ea.name.c_str(), eb.name.c_str()); break;
                    }
                    if (cmp == 0 && m_sortCol != 0)
                        cmp = StrCmpLogicalW(ea.name.c_str(), eb.name.c_str());
                    return m_sortAsc ? (cmp < 0) : (cmp > 0);
                });

                ListView_SetItemCountEx(m_hList, static_cast<int>(m_visibleIndices.size()), LVSICF_NOINVALIDATEALL);
                SendMessageW(m_hList, WM_SETREDRAW, TRUE, 0);
                InvalidateRect(m_hList, nullptr, FALSE);
                UpdateStatusBar();
            }

            std::vector<size_t> GetSelectedEntryIndices() const
            {
                std::vector<size_t> out;
                int item = -1;
                while ((item = ListView_GetNextItem(m_hList, item, LVNI_SELECTED)) != -1)
                {
                    if (item >= 0 && static_cast<size_t>(item) < m_visibleIndices.size())
                        out.push_back(m_visibleIndices[static_cast<size_t>(item)]);
                }
                return out;
            }

            bool TryAutoResolveSavedPassword(const std::wstring& preferredEntry = L"")
            {
                if (!m_currentPassword.empty())
                    return true;
                if (m_savedPwdChecked || m_currentArchive.empty())
                    return false;

                m_savedPwdChecked = true;
                std::wstring sample = preferredEntry;
                if (sample.empty())
                {
                    int64_t bestSize = -1;
                    for (const auto& entry : m_entries)
                    {
                        if (!entry.isDirectory && entry.isEncrypted)
                        {
                            if (bestSize < 0 || entry.size < bestSize)
                            {
                                bestSize = entry.size;
                                sample = entry.fullPath;
                            }
                        }
                    }
                }

                const std::wstring saved = PasswordStore::TryFindWorkingPassword(m_info, m_currentArchive, m_activeMcpArg, sample);
                if (!saved.empty())
                {
                    m_currentPassword = saved;
                    return true;
                }
                return false;
            }

            void UpdatePreviewForSelection()
            {
                if (!m_previewVisible) return;
                const auto sel = GetSelectedEntryIndices();
                if (m_currentArchive.empty() || sel.empty())
                {
                    m_preview.ShowEmpty(L"選取檔案以即時預覽內容");
                    return;
                }
                if (sel.size() > 1)
                {
                    int64_t total = 0;
                    for (size_t idx : sel) if (!m_entries[idx].isDirectory) total += m_entries[idx].size;
                    m_preview.ShowEmpty(L"已選取 " + std::to_wstring(sel.size()) + L" 個項目\n總大小：" + FormatBytes(total));
                    return;
                }
                const auto& e = m_entries[sel[0]];
                if (e.isDirectory)
                {
                    m_preview.ShowFolderSummary(e, m_entries);
                }
                else
                {
                    if (e.isEncrypted && m_currentPassword.empty())
                        TryAutoResolveSavedPassword(e.fullPath);
                    m_preview.ShowEntryAsync(m_info, m_currentArchive, e, m_previewTempRoot, m_activeMcpArg, m_currentPassword);
                }
            }

            void ActivateSelectedItem()
            {
                const auto sel = GetSelectedEntryIndices();
                if (sel.empty()) return;
                if (sel.size() == 1 && m_entries[sel[0]].isDirectory)
                {
                    m_currentFolder = m_entries[sel[0]].fullPath;
                    PopulateList();
                    return;
                }

                std::vector<const ArchiveEntry*> files;
                std::vector<std::wstring> dangerousNames;
                bool hasEncrypted = false;
                int64_t totalBytes = 0;
                for (size_t idx : sel)
                {
                    const auto& e = m_entries[idx];
                    if (e.isDirectory) continue;
                    if (!IsSafeArchiveFileName(e.name)) continue;
                    files.push_back(&e);
                    if (IsDangerousExecutableExt(e.name)) dangerousNames.push_back(e.name);
                    if (e.isEncrypted) hasEncrypted = true;
                    if (e.size > 0) totalBytes += e.size;
                }
                if (files.empty()) return;

                if (!dangerousNames.empty())
                {
                    std::wstring warnMsg = (dangerousNames.size() == 1)
                        ? (L"「" + dangerousNames[0] + L"」為可執行檔或腳本檔。\n\n直接從壓縮檔執行可能具有資安風險，請確認檔案來源可信。\n確定要解壓並執行嗎？")
                        : (L"選取項目包含 " + std::to_wstring(dangerousNames.size()) + L" 個可執行檔或腳本檔。\n\n直接從壓縮檔執行可能具有資安風險，請確認檔案來源可信。\n確定要解壓並執行嗎？");
                    if (MessageBoxW(m_hwnd, warnMsg.c_str(), L"安全性警告", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                        return;
                }

                if (files.size() > 16)
                {
                    const std::wstring msg = L"即將一次解壓並開啟 " + std::to_wstring(files.size()) + L" 個檔案，確定要繼續嗎？";
                    if (MessageBoxW(m_hwnd, msg.c_str(), L"確認開啟", MB_YESNO | MB_ICONQUESTION) != IDYES)
                        return;
                }

                if (hasEncrypted && m_currentPassword.empty())
                {
                    if (!TryAutoResolveSavedPassword(files[0]->fullPath))
                    {
                        const std::wstring prompt = (files.size() == 1)
                            ? (L"請輸入密碼以開啟「" + files[0]->name + L"」：")
                            : (L"請輸入密碼以開啟選取的 " + std::to_wstring(files.size()) + L" 個檔案：");
                        auto pwd = ShowPasswordDialog(m_hwnd, L"輸入壓縮檔密碼", prompt);
                        if (!pwd.has_value() || pwd->empty())
                            return;
                        m_currentPassword = *pwd;
                    }
                    UpdatePreviewForSelection();
                }

                // Decide whether to show progress dialog for large files (or solid non-zip archives)
                bool showProgress = (totalBytes >= 5LL * 1024 * 1024);
                if (!showProgress && !EqualsIgnoreCase(GetExtensionLower(m_currentArchive), L".zip"))
                {
                    std::error_code szEc;
                    const auto archBytes = fs::file_size(m_currentArchive, szEc);
                    if (!szEc && archBytes >= 10ULL * 1024 * 1024)
                        showProgress = true;
                }

                const std::wstring outDir = m_previewTempRoot + L"\\open_" + std::to_wstring(GetTickCount64());
                std::error_code ec;
                fs::create_directories(outDir, ec);
                std::wstring args = showProgress ? L"e -y -bsp1 -sccUTF-8 -mmt=on " : L"e -y -sccUTF-8 -mmt=on ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" ");
                std::wstring listFile;
                if (files.size() == 1)
                {
                    args.append(L"-o\"").append(TrimTrailingSlashes(outDir)).append(L"\" -- \"").append(m_currentArchive).append(L"\" \"").append(files[0]->fullPath).push_back(L'"');
                }
                else
                {
                    std::vector<std::wstring> paths;
                    paths.reserve(files.size());
                    for (const auto* f : files) paths.push_back(f->fullPath);
                    listFile = WriteListFileUtf8(paths);
                    args.append(L"-scsUTF-8 -i@\"").append(listFile).append(L"\" ");
                    args.append(L"-o\"").append(TrimTrailingSlashes(outDir)).append(L"\" -- \"").append(m_currentArchive).push_back(L'"');
                }

                int exitCode = -1;
                bool wasCancelled = false;
                if (showProgress)
                {
                    const std::wstring progLabel = (files.size() == 1)
                        ? files[0]->name
                        : (std::to_wstring(files.size()) + L" 個檔案");
                    const auto pr = RunSevenZipWithProgress(m_hwnd, L"正在解壓以開啟", progLabel, m_info.cliPath, args, GetParentDir(m_currentArchive), false);
                    exitCode = pr.exitCode;
                    wasCancelled = pr.wasCancelled;
                }
                else
                {
                    const auto r = SevenZipEngine::RunProcessCapture(m_info.cliPath, args);
                    exitCode = r.exitCode;
                }

                if (!listFile.empty())
                    DeleteFileW(listFile.c_str());

                if (wasCancelled)
                {
                    fs::remove_all(outDir, ec);
                    return;
                }

                if (exitCode == 0)
                {
                    int opened = 0;
                    for (const auto* f : files)
                    {
                        const std::wstring extracted = outDir + L"\\" + f->name;
                        if (FileExistsW(extracted))
                        {
                            ShellExecuteW(m_hwnd, L"open", extracted.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                            ++opened;
                        }
                    }
                    if (opened > 0)
                        return;
                }

                fs::remove_all(outDir, ec);
                if (hasEncrypted)
                {
                    m_currentPassword.clear();
                    m_savedPwdChecked = false;
                }
                MessageBoxW(m_hwnd, L"無法開啟此檔案（密碼錯誤或檔案損毀）。", L"提示", MB_OK | MB_ICONWARNING);
            }

            void PromptAndSetPassword(bool refreshPreview)
            {
                auto pwd = ShowPasswordDialog(m_hwnd, L"設定密碼", L"請輸入壓縮檔密碼（留空可清除）：", m_currentPassword);
                if (!pwd.has_value())
                    return;
                m_currentPassword = *pwd;
                if (!m_currentArchive.empty())
                {
                    if (refreshPreview && ListView_GetSelectedCount(m_hList) == 1)
                        UpdatePreviewForSelection();
                    else
                        StartLoadArchive(m_currentArchive, false);
                }
            }

            void PromptOpenArchive()
            {
                wchar_t fileBuf[MAX_PATH * 2]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = m_hwnd;
                ofn.lpstrFilter = L"壓縮檔 (*.zip;*.7z;*.rar;*.tar;*.gz;*.xz;*.bz2;*.iso;*.001)\0*.zip;*.7z;*.rar;*.tar;*.gz;*.xz;*.bz2;*.iso;*.001\0所有檔案 (*.*)\0*.*\0";
                ofn.lpstrFile = fileBuf;
                ofn.nMaxFile = MAX_PATH * 2;
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
                if (GetOpenFileNameW(&ofn))
                    StartLoadArchive(fileBuf, true);
            }

            void ShowExtractPopupMenu()
            {
                RECT rc{};
                GetWindowRect(m_hBtnExtractMenu, &rc);
                HMENU hMenu = CreatePopupMenu();
                AppendMenuW(hMenu, MF_STRING, kMenuExtractSmart, L"智慧解壓縮（自動判斷資料夾）");
                AppendMenuW(hMenu, MF_STRING, kMenuExtractHere, L"解壓縮至此處");
                AppendMenuW(hMenu, MF_STRING, kMenuExtractNamed, L"解壓縮至同名資料夾");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuExtractAllTo, L"解壓縮全部至...");
                AppendMenuW(hMenu, MF_STRING, kMenuExtractSelTo, L"解壓縮選取項目至...");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuTestArchive, L"測試壓縮檔完整性");
                TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN, rc.left, rc.bottom, 0, m_hwnd, nullptr);
                DestroyMenu(hMenu);
            }

            void ShowEncodingPopupMenu()
            {
                RECT rc{};
                GetWindowRect(m_hBtnEncoding, &rc);
                HMENU hMenu = CreatePopupMenu();
                for (int i = 0; i < 6; ++i)
                {
                    UINT flags = MF_STRING | (i == m_selectedEncodingIdx ? MF_CHECKED : 0);
                    AppendMenuW(hMenu, flags, kMenuEncBase + i, kEncodings[i].label);
                }
                TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN, rc.left, rc.bottom, 0, m_hwnd, nullptr);
                DestroyMenu(hMenu);
            }

            void ShowOptionsPopupMenu()
            {
                RECT rc{};
                GetWindowRect(m_hBtnOptions, &rc);
                HMENU hMenu = CreatePopupMenu();
                AppendMenuW(hMenu, MF_STRING, kMenuOptCreate, L"建立新壓縮檔... (Ctrl+N)");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuOptPassword, L"設定壓縮檔密碼...");
                AppendMenuW(hMenu, MF_STRING, kMenuOptPwdMgr, L"常用密碼管理...");
                AppendMenuW(hMenu, MF_STRING, kMenuOptComment, L"檢視壓縮檔註解...");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

                HMENU hTheme = CreatePopupMenu();
                AppendMenuW(hTheme, MF_STRING | (EqualsIgnoreCase(m_settings.themeMode, L"Auto") ? MF_CHECKED : 0), kMenuOptThemeAuto, L"自動跟隨系統");
                AppendMenuW(hTheme, MF_STRING | (EqualsIgnoreCase(m_settings.themeMode, L"Light") ? MF_CHECKED : 0), kMenuOptThemeLight, L"淺色模式");
                AppendMenuW(hTheme, MF_STRING | (EqualsIgnoreCase(m_settings.themeMode, L"Dark") ? MF_CHECKED : 0), kMenuOptThemeDark, L"深色模式");
                AppendMenuW(hMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(hTheme), L"介面主題");

                AppendMenuW(hMenu, MF_STRING | (m_previewVisible ? MF_CHECKED : 0), kMenuOptTogglePreview, L"顯示左下預覽窗格 (Ctrl+P)");
                AppendMenuW(hMenu, MF_STRING | (m_settings.openFolderAfterExtract ? MF_CHECKED : 0), kMenuOptOpenAfter, L"解壓後自動開啟資料夾");
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(hMenu, MF_STRING, kMenuOptAssoc, L"檔案關聯與 Win11 右鍵選單...");
                AppendMenuW(hMenu, MF_STRING, kMenuOptCheckUpdate, L"檢查 7-Zip 更新...");

                TrackPopupMenu(hMenu, TPM_RIGHTALIGN | TPM_TOPALIGN, rc.right, rc.bottom, 0, m_hwnd, nullptr);
                DestroyMenu(hMenu);
            }

            void ExtractToPath(const std::wstring& targetDir, bool selectedOnly)
            {
                if (m_currentArchive.empty()) return;

                std::vector<size_t> sel;
                bool hasEncrypted = false;
                if (selectedOnly)
                {
                    sel = GetSelectedEntryIndices();
                    if (sel.empty()) return;
                    for (size_t idx : sel)
                        if (m_entries[idx].isEncrypted) { hasEncrypted = true; break; }
                }
                else
                {
                    for (const auto& entry : m_entries)
                        if (entry.isEncrypted) { hasEncrypted = true; break; }
                }

                if (hasEncrypted && m_currentPassword.empty())
                {
                    if (!TryAutoResolveSavedPassword())
                    {
                        auto pwd = ShowPasswordDialog(m_hwnd, L"輸入壓縮檔密碼", L"解壓縮包含加密檔案，請輸入密碼：");
                        if (!pwd.has_value() || pwd->empty())
                            return;
                        m_currentPassword = *pwd;
                    }
                }

                std::wstring args = SevenZipEngine::BuildExtractArgs(m_info, m_currentArchive, targetDir, m_activeMcpArg, m_currentPassword, L"-aou");
                std::wstring listFile;
                if (selectedOnly)
                {
                    std::vector<std::wstring> paths;
                    for (size_t idx : sel) paths.push_back(m_entries[idx].fullPath);
                    listFile = WriteListFileUtf8(paths);
                    // Insert -scsUTF-8 -i@"listFile" right before --
                    const size_t dd = args.rfind(L"-- ");
                    if (dd != std::wstring::npos)
                        args.insert(dd, L"-scsUTF-8 -i@\"" + listFile + L"\" ");
                }

                const auto r = RunSevenZipWithProgress(m_hwnd, L"解壓縮", GetFileName(m_currentArchive), m_info.cliPath, args, GetParentDir(m_currentArchive), true);
                if (!listFile.empty()) DeleteFileW(listFile.c_str());
                if (r.exitCode == 0 && !r.wasCancelled && r.openFolderAfter)
                    ShellExecuteW(nullptr, L"open", targetDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }

            void TestCurrentArchive()
            {
                if (m_currentArchive.empty()) return;
                bool hasEncrypted = false;
                for (const auto& entry : m_entries)
                    if (entry.isEncrypted) { hasEncrypted = true; break; }
                if (hasEncrypted && m_currentPassword.empty())
                    TryAutoResolveSavedPassword();

                std::wstring args = L"t -y -bsp1 -sccUTF-8 -mmt=on ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" -- \"").append(m_currentArchive).push_back(L'"');

                const auto r = RunSevenZipWithProgress(m_hwnd, L"測試完整性", GetFileName(m_currentArchive), m_info.cliPath, args, GetParentDir(m_currentArchive), false);
                if (!r.wasCancelled)
                {
                    MessageBoxW(m_hwnd,
                        r.exitCode == 0 ? L"測試通過：壓縮檔完整且無錯誤。" : (L"測試失敗：\n" + Utf8ToWide(r.stderrUtf8)).c_str(),
                        L"測試完整性",
                        MB_OK | (r.exitCode == 0 ? MB_ICONINFORMATION : MB_ICONERROR));
                }
            }

            void DeleteSelectedEntries()
            {
                if (m_currentArchive.empty()) return;
                const auto sel = GetSelectedEntryIndices();
                if (sel.empty()) return;
                if (MessageBoxW(m_hwnd, (L"確定要從壓縮檔刪除所選的 " + std::to_wstring(sel.size()) + L" 個項目嗎？").c_str(),
                    L"確認刪除", MB_YESNO | MB_ICONWARNING) != IDYES)
                    return;

                std::vector<std::wstring> paths;
                for (size_t idx : sel) paths.push_back(m_entries[idx].fullPath);
                const std::wstring listFile = WriteListFileUtf8(paths);
                std::wstring args = L"d -y -bsp1 -sccUTF-8 ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" -scsUTF-8 -i@\"").append(listFile).append(L"\" -- \"").append(m_currentArchive).push_back(L'"');
                RunSevenZipWithProgress(m_hwnd, L"刪除項目", GetFileName(m_currentArchive), m_info.cliPath, args, GetParentDir(m_currentArchive), false);
                DeleteFileW(listFile.c_str());
                StartLoadArchive(m_currentArchive, false);
            }

            void OnTreeViewBeginDrag(HTREEITEM hItem)
            {
                if (m_currentArchive.empty() || m_isLoading || !hItem)
                    return;

                auto it = m_treePaths.find(hItem);
                const std::wstring folderTag = ToBackslashes((it != m_treePaths.end()) ? it->second : std::wstring());
                const bool isRootArchive = folderTag.empty();
                const std::wstring folderPrefixLower = ToLowerAscii(folderTag) + L"\\";

                bool hasEncrypted = false;
                std::vector<const ArchiveEntry*> matchedDirs;
                std::vector<const ArchiveEntry*> matchedFiles;
                for (const auto& e : m_entries)
                {
                    const std::wstring entryBack = ToBackslashes(e.fullPath);
                    bool match = isRootArchive;
                    if (!match)
                    {
                        const std::wstring fullLower = ToLowerAscii(entryBack);
                        match = EqualsIgnoreCase(entryBack, folderTag) || (fullLower.rfind(folderPrefixLower, 0) == 0);
                    }
                    if (!match) continue;
                    if (e.isEncrypted) hasEncrypted = true;
                    if (e.isDirectory)
                        matchedDirs.push_back(&e);
                    else
                        matchedFiles.push_back(&e);
                }

                if (hasEncrypted && m_currentPassword.empty())
                {
                    if (!TryAutoResolveSavedPassword())
                    {
                        const auto pwd = ShowPasswordDialog(m_hwnd, L"輸入壓縮檔密碼", L"拖拉解壓縮包含加密檔案，請先輸入密碼：");
                        if (!pwd.has_value() || pwd->empty())
                            return;
                        m_currentPassword = *pwd;
                    }
                }

                VirtualDragSpec spec;
                spec.ownerHwnd = m_hwnd;
                spec.info = m_info;
                spec.archivePath = m_currentArchive;
                spec.mcpArg = m_activeMcpArg;
                spec.password = m_currentPassword;
                spec.persistentTempRoot = m_previewTempRoot;

                std::sort(matchedDirs.begin(), matchedDirs.end(), [](const ArchiveEntry* a, const ArchiveEntry* b) {
                    return StrCmpLogicalW(a->fullPath.c_str(), b->fullPath.c_str()) < 0;
                });

                if (isRootArchive)
                {
                    // Wrap archive contents inside a folder named after the archive (e.g. test.zip -> test\)
                    const std::wstring baseName = SevenZipEngine::GetArchiveBaseName(m_currentArchive);
                    spec.extractAll = true;
                    spec.extractAllSubdir = baseName;

                    spec.items.push_back({ baseName, L"", true, 0 });
                    for (const auto* d : matchedDirs)
                    {
                        const std::wstring rel = ToBackslashes(d->fullPath);
                        if (!rel.empty())
                            spec.items.push_back({ baseName + L"\\" + rel, rel, true, 0 });
                    }
                    for (const auto* f : matchedFiles)
                    {
                        const std::wstring rel = ToBackslashes(f->fullPath);
                        if (!rel.empty())
                            spec.items.push_back({ baseName + L"\\" + rel, rel, false, f->size });
                    }
                }
                else
                {
                    const std::wstring baseFolder = GetFileName(folderTag);
                    spec.extractAll = false;
                    spec.extractEntryPaths = { folderTag };

                    spec.items.push_back({ baseFolder, folderTag, true, 0 });
                    for (const auto* d : matchedDirs)
                    {
                        const std::wstring entryBack = ToBackslashes(d->fullPath);
                        if (entryBack.size() > folderTag.size() + 1)
                            spec.items.push_back({ baseFolder + L"\\" + entryBack.substr(folderTag.size() + 1), entryBack, true, 0 });
                    }
                    for (const auto* f : matchedFiles)
                    {
                        const std::wstring entryBack = ToBackslashes(f->fullPath);
                        if (entryBack.size() > folderTag.size() + 1)
                            spec.items.push_back({ baseFolder + L"\\" + entryBack.substr(folderTag.size() + 1), entryBack, false, f->size });
                    }
                }

                if (!spec.items.empty())
                {
                    m_isDraggingOut = true;
                    PerformOleFileDragOut(std::move(spec));
                    m_isDraggingOut = false;
                }
            }

            void OnListViewBeginDrag()
            {
                if (m_currentArchive.empty() || m_isLoading)
                    return;

                const auto sel = GetSelectedEntryIndices();
                if (sel.empty())
                    return;

                bool hasEncrypted = false;
                VirtualDragSpec spec;
                spec.ownerHwnd = m_hwnd;
                spec.info = m_info;
                spec.archivePath = m_currentArchive;
                spec.mcpArg = m_activeMcpArg;
                spec.extractAll = false;

                std::vector<VirtualDragItem> dirs;
                std::vector<VirtualDragItem> files;
                std::unordered_set<std::wstring> seenRel;

                auto pushUnique = [&](std::vector<VirtualDragItem>& vec, VirtualDragItem item) {
                    const std::wstring key = ToLowerAscii(item.relativeDropPath);
                    if (seenRel.insert(key).second)
                        vec.push_back(std::move(item));
                };

                for (size_t idx : sel)
                {
                    const auto& e = m_entries[idx];
                    const std::wstring entryBack = ToBackslashes(e.fullPath);
                    spec.extractEntryPaths.push_back(entryBack);
                    if (e.isEncrypted) hasEncrypted = true;

                    if (!e.isDirectory)
                    {
                        pushUnique(files, { e.name, entryBack, false, e.size });
                    }
                    else
                    {
                        pushUnique(dirs, { e.name, entryBack, true, 0 });
                        const std::wstring prefix = ToLowerAscii(entryBack) + L"\\";
                        for (const auto& child : m_entries)
                        {
                            const std::wstring childBack = ToBackslashes(child.fullPath);
                            if (childBack.size() > entryBack.size() + 1 &&
                                ToLowerAscii(childBack).rfind(prefix, 0) == 0)
                            {
                                if (child.isEncrypted) hasEncrypted = true;
                                const std::wstring rel = e.name + L"\\" + childBack.substr(entryBack.size() + 1);
                                if (child.isDirectory)
                                    pushUnique(dirs, { rel, childBack, true, 0 });
                                else
                                    pushUnique(files, { rel, childBack, false, child.size });
                            }
                        }
                    }
                }

                if (hasEncrypted && m_currentPassword.empty())
                {
                    if (!TryAutoResolveSavedPassword())
                    {
                        const auto pwd = ShowPasswordDialog(m_hwnd, L"輸入壓縮檔密碼", L"拖拉解壓縮包含加密檔案，請先輸入密碼：");
                        if (!pwd.has_value() || pwd->empty())
                            return;
                        m_currentPassword = *pwd;
                    }
                }

                spec.password = m_currentPassword;
                spec.persistentTempRoot = m_previewTempRoot;
                std::sort(dirs.begin(), dirs.end(), [](const VirtualDragItem& a, const VirtualDragItem& b) {
                    return StrCmpLogicalW(a.relativeDropPath.c_str(), b.relativeDropPath.c_str()) < 0;
                });

                spec.items.reserve(dirs.size() + files.size());
                for (auto& d : dirs) spec.items.push_back(std::move(d));
                for (auto& f : files) spec.items.push_back(std::move(f));

                if (!spec.items.empty())
                {
                    m_isDraggingOut = true;
                    PerformOleFileDragOut(std::move(spec));
                    m_isDraggingOut = false;
                }
            }

            void AddDroppedFilesToArchive(const std::vector<std::wstring>& files)
            {
                if (files.empty()) return;

                // If no archive is open yet: open if archive, otherwise offer create dialog
                if (m_currentArchive.empty())
                {
                    if (FileExistsW(files[0]) && IsSupportedArchiveExt(files[0]))
                    {
                        StartLoadArchive(files[0], true);
                        return;
                    }
                    const std::wstring created = ShowCreateArchiveDialog(m_hwnd, m_info, files);
                    if (!created.empty() && FileExistsW(created))
                        StartLoadArchive(created, true);
                    return;
                }

                // If a single archive file is dropped onto an open archive, ask whether to open or add it
                if (files.size() == 1 && FileExistsW(files[0]) && IsSupportedArchiveExt(files[0]))
                {
                    const std::wstring prompt =
                        L"要如何處理「" + GetFileName(files[0]) + L"」？\n\n"
                        L"• 是 (Y)：開啟並檢視此壓縮檔\n"
                        L"• 否 (N)：將此檔案加入目前的壓縮檔\n"
                        L"• 取消：不執行任何操作";
                    const int choice = MessageBoxW(m_hwnd, prompt.c_str(), L"Smart7zLauncher - 拖放檔案", MB_YESNOCANCEL | MB_ICONQUESTION);
                    if (choice == IDCANCEL) return;
                    if (choice == IDYES)
                    {
                        StartLoadArchive(files[0], true);
                        return;
                    }
                }

                const std::wstring archiveExt = GetExtensionLower(m_currentArchive);
                if (archiveExt == L".rar" || archiveExt == L".iso")
                {
                    std::wstring extUpper = archiveExt;
                    for (wchar_t& ch : extUpper)
                        if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - L'a' + L'A');
                    const std::wstring msg = L"7-Zip 不支援將檔案加入 " + extUpper + L" 壓縮檔。";
                    MessageBoxW(m_hwnd, msg.c_str(), L"無法加入檔案", MB_OK | MB_ICONWARNING);
                    return;
                }

                std::wstring args = L"a -bsp1 -bb1 -mmt=on -sccUTF-8 ";
                if (m_info.SupportsMcp() && !m_activeMcpArg.empty())
                    args.append(m_activeMcpArg).push_back(L' ');
                if (!m_currentPassword.empty())
                    args.append(L"-p\"").append(SevenZipEngine::EscapePasswordForCmd(m_currentPassword)).append(L"\" ");

                const std::wstring cleanSub = NormalizeArchiveSubFolder(m_currentFolder);
                std::wstring listFile;
                std::wstring stagingRoot;
                std::wstring workDir = GetParentDir(m_currentArchive);

                if (cleanSub.empty())
                {
                    listFile = WriteListFileUtf8(files);
                    args.append(L"-scsUTF-8 -i@\"").append(listFile).append(L"\" ");
                    args.append(L"-- \"").append(m_currentArchive).push_back(L'"');
                }
                else
                {
                    wchar_t tempDir[MAX_PATH]{};
                    GetTempPathW(MAX_PATH, tempDir);
                    stagingRoot = std::wstring(tempDir) + L"Smart7zAdd_" + std::to_wstring(GetTickCount64());
                    const std::wstring destSub = stagingRoot + L"\\" + cleanSub;
                    std::error_code ec;
                    fs::create_directories(destSub, ec);

                    for (const auto& src : files)
                    {
                        const std::wstring name = GetFileName(src);
                        if (name.empty()) continue;
                        const std::wstring dest = destSub + L"\\" + name;
                        if (DirectoryExistsW(src))
                            fs::copy(src, dest, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                        else if (FileExistsW(src))
                            fs::copy_file(src, dest, fs::copy_options::overwrite_existing, ec);
                    }

                    const size_t slashPos = cleanSub.find(L'\\');
                    const std::wstring topSeg = (slashPos == std::wstring::npos) ? cleanSub : cleanSub.substr(0, slashPos);
                    workDir = stagingRoot;
                    args.append(L"-- \"").append(m_currentArchive).append(L"\" \"").append(topSeg).push_back(L'"');
                }

                UpdateStatusBar(L"正在加入檔案至壓縮檔...");
                const auto res = RunSevenZipWithProgress(m_hwnd, L"正在加入檔案", GetFileName(m_currentArchive), m_info.cliPath, args, workDir, false);

                if (!listFile.empty())
                    DeleteFileW(listFile.c_str());
                if (!stagingRoot.empty())
                {
                    std::error_code ec;
                    fs::remove_all(stagingRoot, ec);
                }

                if (res.exitCode != 0 && !res.wasCancelled)
                {
                    std::wstring err = Utf8ToWide(res.stderrUtf8);
                    if (err.empty())
                        err = L"加入檔案失敗（ExitCode=" + std::to_wstring(res.exitCode) + L"）。";
                    MessageBoxW(m_hwnd, err.c_str(), L"無法加入檔案", MB_OK | MB_ICONWARNING);
                    UpdateStatusBar();
                    return;
                }

                StartLoadArchive(m_currentArchive, false);
            }

            void StartUpdateCheck(bool manual)
            {
                const std::wstring cli = m_info.cliPath;
                HWND hwnd = m_hwnd;
                SYSTEMTIME st{};
                GetLocalTime(&st);
                wchar_t todayBuf[16]{};
                swprintf_s(todayBuf, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
                const std::wstring today = todayBuf;

                if (!manual && m_settings.lastSevenZipUpdateCheckDate == today)
                    return;

                std::thread([=]() {
                    auto* p = new UpdateCheckPayload();
                    p->manual = manual;
                    auto inst = UpdateChecker::GetInstalledSevenZipVersion(cli);
                    auto latest = UpdateChecker::FetchLatestOfficialVersion(5000);
                    if (inst.has_value() && latest.has_value())
                    {
                        p->networkOk = true;
                        p->installed = *inst;
                        p->latest = *latest;
                    }
                    PostMessageW(hwnd, kMsgUpdateCheckDone, 0, reinterpret_cast<LPARAM>(p));
                }).detach();
            }

            void SwitchTheme(const std::wstring& mode)
            {
                m_settings.themeMode = mode;
                m_settings.Save();
                if (MessageBoxW(m_hwnd, L"介面主題設定已儲存，是否立即重新啟動 Smart7zLauncher 以套用？",
                    L"切換介面主題", MB_YESNO | MB_ICONINFORMATION) == IDYES)
                {
                    wchar_t exeBuf[MAX_PATH * 2]{};
                    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH * 2);
                    const std::wstring args = m_currentArchive.empty() ? L"" : (L"--view \"" + m_currentArchive + L"\"");
                    ShellExecuteW(nullptr, L"open", exeBuf, args.c_str(), nullptr, SW_SHOWNORMAL);
                    DestroyWindow(m_hwnd);
                }
            }

            bool HandleGlobalKeyDown(WPARAM vk)
            {
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                if (ctrl && vk == 'O') { PromptOpenArchive(); return true; }
                if (ctrl && vk == 'N')
                {
                    const std::wstring c = ShowCreateArchiveDialog(m_hwnd, m_info, {});
                    if (!c.empty() && FileExistsW(c)) StartLoadArchive(c, true);
                    return true;
                }
                if (ctrl && vk == 'P')
                {
                    m_previewVisible = !m_previewVisible;
                    LayoutAll();
                    if (m_previewVisible) UpdatePreviewForSelection();
                    return true;
                }
                if (vk == VK_DELETE && GetFocus() == m_hList)
                {
                    DeleteSelectedEntries();
                    return true;
                }
                if (vk == VK_BACK && GetFocus() != m_hTxtSearch)
                {
                    if (!m_currentFolder.empty())
                    {
                        m_currentFolder = GetParentDir(m_currentFolder);
                        PopulateList();
                    }
                    return true;
                }
                return false;
            }

            LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam)
            {
                const auto& t = GetTheme();

                switch (msg)
                {
                case WM_SIZE:
                    LayoutAll();
                    return 0;

                case WM_SETCURSOR:
                    if (reinterpret_cast<HWND>(wParam) == m_hwnd && LOWORD(lParam) == HTCLIENT)
                    {
                        POINT pt{};
                        GetCursorPos(&pt);
                        ScreenToClient(m_hwnd, &pt);
                        if (PtInRect(&m_vSplitterRc, pt))
                        {
                            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                            return TRUE;
                        }
                        if (m_previewVisible && PtInRect(&m_hSplitterRc, pt))
                        {
                            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
                            return TRUE;
                        }
                    }
                    break;

                case WM_LBUTTONDOWN:
                {
                    POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                    if (PtInRect(&m_vSplitterRc, pt))
                    {
                        m_dragMode = 1;
                        SetCapture(m_hwnd);
                        return 0;
                    }
                    if (m_previewVisible && PtInRect(&m_hSplitterRc, pt))
                    {
                        m_dragMode = 2;
                        SetCapture(m_hwnd);
                        return 0;
                    }
                    break;
                }

                case WM_MOUSEMOVE:
                    if (m_dragMode != 0)
                    {
                        POINT pt{ static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                        const float inv = m_dpi > 0.1f ? (1.0f / m_dpi) : 1.0f;
                        if (m_dragMode == 1)
                            m_settings.outerSplitterDistance = std::max(140, static_cast<int>(pt.x * inv));
                        else if (m_dragMode == 2)
                            m_settings.leftSplitterDistance = std::max(80, static_cast<int>((pt.y - ScalePx(82, m_dpi)) * inv));
                        LayoutAll();
                        return 0;
                    }
                    break;

                case WM_LBUTTONUP:
                    if (m_dragMode != 0)
                    {
                        m_dragMode = 0;
                        ReleaseCapture();
                        return 0;
                    }
                    break;

                case WM_ERASEBKGND:
                    return 1;

                case WM_PAINT:
                {
                    PAINTSTRUCT ps{};
                    HDC targetHdc = BeginPaint(m_hwnd, &ps);
                    RECT cr{};
                    GetClientRect(m_hwnd, &cr);
                    {
                        DoubleBufferDC db(targetHdc, cr);
                        HDC hdc = db.Get();
                        const int tbH = ScalePx(44, m_dpi);
                        const int navH = ScalePx(38, m_dpi);
                        const int sbH = ScalePx(26, m_dpi);

                        // 1. Top Toolbar (Surface) + separator groups
                        RECT tbRc{ 0, 0, cr.right, tbH };
                        FillRect(hdc, &tbRc, t.hBrSurface);

                        // 2. Nav bar (SurfaceAlt)
                        RECT navRc{ 0, tbH, cr.right, tbH + navH };
                        FillRect(hdc, &navRc, t.hBrSurfaceAlt);

                        // 3. Body background (Border color acts as crisp splitter lines!)
                        HBRUSH hBrBorder = CreateSolidBrush(t.border);
                        RECT bodyRc{ 0, tbH + navH, cr.right, std::max<LONG>(static_cast<LONG>(tbH + navH), cr.bottom - sbH) };
                        FillRect(hdc, &bodyRc, hBrBorder);
                        DeleteObject(hBrBorder);

                        // 4. Flat 1px-bordered path & search boxes
                        DrawFlatBorderFrame(hdc, m_pathFrameRc, t.surface, t.border);
                        DrawFlatBorderFrame(hdc, m_searchFrameRc, t.surface, t.border);

                        // 5. Fluent Dark/Light Status Bar
                        RECT sbRc{ 0, std::max(0L, cr.bottom - sbH), cr.right, cr.bottom };
                        FillRect(hdc, &sbRc, t.hBrSurfaceAlt);

                        HPEN pen = CreatePen(PS_SOLID, 1, t.border);
                        HGDIOBJ oldPen = SelectObject(hdc, pen);
                        MoveToEx(hdc, 0, tbH - 1, nullptr); LineTo(hdc, cr.right, tbH - 1);
                        MoveToEx(hdc, 0, tbH + navH - 1, nullptr); LineTo(hdc, cr.right, tbH + navH - 1);
                        MoveToEx(hdc, 0, sbRc.top, nullptr); LineTo(hdc, cr.right, sbRc.top);

                        // Vertical toolbar group dividers
                        const int sep1X = ScalePx(86, m_dpi);
                        const int sep2X = ScalePx(254, m_dpi);
                        const int sepTop = ScalePx(11, m_dpi);
                        const int sepBot = ScalePx(33, m_dpi);
                        MoveToEx(hdc, sep1X, sepTop, nullptr); LineTo(hdc, sep1X, sepBot);
                        MoveToEx(hdc, sep2X, sepTop, nullptr); LineTo(hdc, sep2X, sepBot);

                        // Status bar text & dividers
                        HGDIOBJ oldFont = SelectObject(hdc, m_hFontSmall);
                        SetBkMode(hdc, TRANSPARENT);
                        const int padX = ScalePx(10, m_dpi);
                        const int encW = ScalePx(96, m_dpi);
                        const int selW = ScalePx(90, m_dpi);

                        RECT rEnc{ std::max(0L, cr.right - padX - encW), sbRc.top + 1, cr.right - padX, sbRc.bottom };
                        RECT rSel{ std::max(0L, rEnc.left - ScalePx(12, m_dpi) - selW), sbRc.top + 1, rEnc.left - ScalePx(12, m_dpi), sbRc.bottom };
                        RECT rLeft{ padX, sbRc.top + 1, std::max(padX + 40L, rSel.left - ScalePx(12, m_dpi)), sbRc.bottom };

                        SetTextColor(hdc, t.textSecondary);
                        DrawTextW(hdc, m_statusLeft.c_str(), -1, &rLeft, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                        DrawTextW(hdc, m_statusSelection.c_str(), -1, &rSel, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                        SetTextColor(hdc, t.accent);
                        DrawTextW(hdc, m_statusEncoding.c_str(), -1, &rEnc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

                        MoveToEx(hdc, rSel.left - ScalePx(6, m_dpi), sbRc.top + ScalePx(6, m_dpi), nullptr);
                        LineTo(hdc, rSel.left - ScalePx(6, m_dpi), sbRc.bottom - ScalePx(6, m_dpi));
                        MoveToEx(hdc, rEnc.left - ScalePx(6, m_dpi), sbRc.top + ScalePx(6, m_dpi), nullptr);
                        LineTo(hdc, rEnc.left - ScalePx(6, m_dpi), sbRc.bottom - ScalePx(6, m_dpi));

                        SelectObject(hdc, oldFont);
                        SelectObject(hdc, oldPen);
                        DeleteObject(pen);
                    }
                    EndPaint(m_hwnd, &ps);
                    return 0;
                }

                case WM_DPICHANGED:
                {
                    const UINT newDpi = LOWORD(wParam);
                    if (newDpi >= 72 && newDpi <= 480)
                    {
                        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
                        ApplyDpiScale(std::clamp(newDpi / 96.0f, 1.0f, 3.0f), suggested);
                    }
                    return 0;
                }

                case WM_DROPFILES:
                {
                    HDROP hDrop = reinterpret_cast<HDROP>(wParam);
                    if (m_isDraggingOut)
                    {
                        DragFinish(hDrop);
                        return 0;
                    }
                    const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
                    std::vector<std::wstring> files;
                    for (UINT i = 0; i < count; ++i)
                    {
                        wchar_t buf[MAX_PATH * 2]{};
                        if (DragQueryFileW(hDrop, i, buf, MAX_PATH * 2) > 0)
                            files.emplace_back(buf);
                    }
                    DragFinish(hDrop);
                    AddDroppedFilesToArchive(files);
                    return 0;
                }

                case WM_CTLCOLOREDIT:
                case WM_CTLCOLORSTATIC:
                    SetBkColor(reinterpret_cast<HDC>(wParam), t.surface);
                    SetTextColor(reinterpret_cast<HDC>(wParam), t.textPrimary);
                    return reinterpret_cast<LRESULT>(t.hBrSurface);

                case WM_DRAWITEM:
                {
                    auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
                    switch (dis->CtlID)
                    {
                    case kIdBtnOpen:         DrawFluentButton(dis, L"open", false, true, false, m_dpi); break;
                    case kIdBtnCompress:     DrawFluentButton(dis, L"compress", false, true, false, m_dpi); break;
                    case kIdBtnSmartExtract: DrawFluentButton(dis, L"smart", true, false, false, m_dpi); break;
                    case kIdBtnExtractMenu:  DrawFluentButton(dis, L"extract", false, true, true, m_dpi); break;
                    case kIdBtnEncodingMenu: DrawFluentButton(dis, L"encoding", false, false, true, m_dpi); break;
                    case kIdBtnOptionsMenu:  DrawFluentButton(dis, L"options", false, true, true, m_dpi); break;
                    case kIdBtnUp:           DrawFluentButton(dis, L"up", false, true, false, m_dpi); break;
                    case kIdBtnClearSearch:  DrawFluentButton(dis, nullptr, false, false, false, m_dpi, t.textSecondary); break;
                    default:                 DrawFluentButton(dis, nullptr, false, false, false, m_dpi); break;
                    }
                    return TRUE;
                }

                case WM_NOTIFY:
                {
                    auto* hdr = reinterpret_cast<NMHDR*>(lParam);
                    if (hdr->idFrom == kIdTreeView && !m_suppressTree)
                    {
                        if (hdr->code == TVN_SELCHANGEDW)
                        {
                            auto* tv = reinterpret_cast<NMTREEVIEWW*>(lParam);
                            auto it = m_treePaths.find(tv->itemNew.hItem);
                            if (it != m_treePaths.end())
                            {
                                m_currentFolder = it->second;
                                PopulateList();
                            }
                        }
                        else if (hdr->code == TVN_BEGINDRAGW)
                        {
                            auto* tv = reinterpret_cast<NMTREEVIEWW*>(lParam);
                            OnTreeViewBeginDrag(tv->itemNew.hItem);
                        }
                    }
                    else if (hdr->idFrom == kIdListView)
                    {
                        if (hdr->code == LVN_GETDISPINFOW)
                        {
                            auto* di = reinterpret_cast<NMLVDISPINFOW*>(lParam);
                            if (di->item.iItem >= 0 && static_cast<size_t>(di->item.iItem) < m_visibleIndices.size())
                            {
                                const auto& e = m_entries[m_visibleIndices[static_cast<size_t>(di->item.iItem)]];
                                if (di->item.mask & LVIF_IMAGE)
                                    di->item.iImage = GetSystemSmallIconIndex(e.name, e.isDirectory);
                                if ((di->item.mask & LVIF_TEXT) && di->item.pszText && di->item.cchTextMax > 0)
                                {
                                    std::wstring text;
                                    switch (di->item.iSubItem)
                                    {
                                    case 0:
                                        text = m_activeSearchQuery.empty() ? e.name : e.fullPath;
                                        if (!e.isDirectory && e.isEncrypted)
                                            text += L" *";
                                        break;
                                    case 1:
                                        text = GetSystemFileTypeName(e.name, e.isDirectory);
                                        break;
                                    case 2:
                                        if (!e.isDirectory) text = FormatBytes(e.size);
                                        break;
                                    case 3:
                                        if (!e.isDirectory) text = FormatBytes(e.packedSize);
                                        break;
                                    case 4:
                                        text = e.modified;
                                        break;
                                    case 5:
                                        text = e.isDirectory ? L"資料夾" : (e.isEncrypted ? (e.attributes + L" *") : e.attributes);
                                        break;
                                    case 6:
                                        if (!e.isDirectory) text = e.crc;
                                        break;
                                    default:
                                        break;
                                    }
                                    wcsncpy_s(di->item.pszText, static_cast<size_t>(di->item.cchTextMax), text.c_str(), _TRUNCATE);
                                }
                            }
                        }
                        else if (hdr->code == LVN_BEGINDRAG)
                        {
                            OnListViewBeginDrag();
                        }
                        else if (hdr->code == LVN_ITEMCHANGED)
                        {
                            auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                            if ((nmlv->uChanged & LVIF_STATE) && ((nmlv->uNewState ^ nmlv->uOldState) & LVIS_SELECTED))
                            {
                                UpdateStatusBar();
                                UpdatePreviewForSelection();
                            }
                        }
                        else if (hdr->code == NM_DBLCLK)
                        {
                            ActivateSelectedItem();
                        }
                        else if (hdr->code == LVN_COLUMNCLICK)
                        {
                            auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lParam);
                            if (m_sortCol == nmlv->iSubItem) m_sortAsc = !m_sortAsc;
                            else { m_sortCol = nmlv->iSubItem; m_sortAsc = true; }
                            PopulateList();
                        }
                        else if (hdr->code == NM_RCLICK)
                        {
                            POINT pt{};
                            GetCursorPos(&pt);
                            HMENU hMenu = CreatePopupMenu();
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxOpen, L"開啟預覽 / 外部開啟");
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxExtractSel, L"解壓選取項目至...");
                            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxDelete, L"從壓縮檔刪除 (Delete)");
                            AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
                            AppendMenuW(hMenu, MF_STRING, kMenuCtxSelectAll, L"全選");
                            TrackPopupMenu(hMenu, TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, 0, m_hwnd, nullptr);
                            DestroyMenu(hMenu);
                        }
                    }
                    return 0;
                }

                case WM_COMMAND:
                {
                    const int id = LOWORD(wParam);
                    const int code = HIWORD(wParam);
                    if (id == kIdTxtSearch && code == EN_CHANGE)
                    {
                        ShowWindow(m_hBtnClearSearch, GetWindowTextLengthW(m_hTxtSearch) > 0 ? SW_SHOW : SW_HIDE);
                        PopulateList();
                        return 0;
                    }
                    if (id == kIdBtnClearSearch)
                    {
                        SetWindowTextW(m_hTxtSearch, L"");
                        ShowWindow(m_hBtnClearSearch, SW_HIDE);
                        PopulateList();
                        return 0;
                    }
                    switch (id)
                    {
                    case kIdBtnOpen: PromptOpenArchive(); break;
                    case kIdBtnCompress:
                    case kMenuOptCreate:
                    {
                        const std::wstring c = ShowCreateArchiveDialog(m_hwnd, m_info, {});
                        if (!c.empty() && FileExistsW(c)) StartLoadArchive(c, true);
                        break;
                    }
                    case kIdBtnSmartExtract:
                    case kMenuExtractSmart:
                        if (!m_currentArchive.empty())
                            SmartExtract(m_info, m_currentArchive, m_activeMcpArg, false, m_currentPassword, m_hwnd);
                        break;
                    case kMenuExtractHere:
                        if (!m_currentArchive.empty())
                            ExtractToPath(GetParentDir(m_currentArchive), false);
                        break;
                    case kMenuExtractNamed:
                        if (!m_currentArchive.empty())
                        {
                            const std::wstring dir = SevenZipEngine::GetUniqueDirectoryPath(GetParentDir(m_currentArchive), SevenZipEngine::GetArchiveBaseName(m_currentArchive));
                            ExtractToPath(dir, false);
                        }
                        break;
                    case kMenuExtractAllTo:
                    {
                        const std::wstring dir = PickExtractFolder(m_hwnd, L"選擇解壓目標資料夾");
                        if (!dir.empty()) ExtractToPath(dir, false);
                        break;
                    }
                    case kMenuExtractSelTo:
                    case kMenuCtxExtractSel:
                    {
                        const std::wstring dir = PickExtractFolder(m_hwnd, L"選擇選取項目的解壓目標資料夾");
                        if (!dir.empty()) ExtractToPath(dir, true);
                        break;
                    }
                    case kMenuTestArchive: TestCurrentArchive(); break;
                    case kIdBtnExtractMenu: ShowExtractPopupMenu(); break;
                    case kIdBtnEncodingMenu: ShowEncodingPopupMenu(); break;
                    case kIdBtnOptionsMenu: ShowOptionsPopupMenu(); break;
                    case kIdBtnUp:
                        if (!m_currentFolder.empty()) { m_currentFolder = GetParentDir(m_currentFolder); PopulateList(); }
                        break;
                    case kMenuOptPassword: PromptAndSetPassword(false); break;
                    case kMenuOptPwdMgr:
                        ShowPasswordManagerDialog(m_hwnd);
                        m_savedPwdChecked = false;
                        StartAutoResolveSavedPasswordAsync();
                        break;
                    case kMenuOptComment:
                        if (!m_currentArchive.empty())
                            ShowTextViewerDialog(m_hwnd, L"壓縮檔註解 - " + GetFileName(m_currentArchive), L"（請透過 7-Zip 查看詳細註解）");
                        break;
                    case kMenuOptThemeAuto: SwitchTheme(L"Auto"); break;
                    case kMenuOptThemeLight: SwitchTheme(L"Light"); break;
                    case kMenuOptThemeDark: SwitchTheme(L"Dark"); break;
                    case kMenuOptTogglePreview:
                        m_previewVisible = !m_previewVisible;
                        LayoutAll();
                        if (m_previewVisible) UpdatePreviewForSelection();
                        break;
                    case kMenuOptOpenAfter:
                        m_settings.openFolderAfterExtract = !m_settings.openFolderAfterExtract;
                        m_settings.Save();
                        break;
                    case kMenuOptAssoc: ShowFileAssociationDialog(m_hwnd); break;
                    case kMenuOptCheckUpdate: StartUpdateCheck(true); break;
                    case kMenuCtxOpen: ActivateSelectedItem(); break;
                    case kMenuCtxDelete: DeleteSelectedEntries(); break;
                    case kMenuCtxSelectAll:
                        ListView_SetItemState(m_hList, -1, LVIS_SELECTED, LVIS_SELECTED);
                        break;
                    default:
                        if (id >= kMenuEncBase && id < kMenuEncBase + 6)
                        {
                            m_selectedEncodingIdx = id - kMenuEncBase;
                            SetWindowTextW(m_hBtnEncoding, kEncodings[m_selectedEncodingIdx].shortLabel);
                            if (!m_currentArchive.empty())
                                StartLoadArchive(m_currentArchive, false);
                        }
                        break;
                    }
                    return 0;
                }

                case kMsgArchiveLoaded:
                    OnArchiveLoaded(reinterpret_cast<ArchiveLoadedPayload*>(lParam));
                    return 0;

                case kMsgSavedPasswordResolved:
                    OnSavedPasswordResolved(reinterpret_cast<SavedPasswordPayload*>(lParam));
                    return 0;

                case kMsgUpdateCheckDone:
                {
                    auto* p = reinterpret_cast<UpdateCheckPayload*>(lParam);
                    if (!p) return 0;
                    if (!p->networkOk)
                    {
                        if (p->manual)
                            MessageBoxW(m_hwnd, L"無法連線至 7-Zip 官方網站確認版本，請檢查網路連線或稍後再試。", L"檢查 7-Zip 更新", MB_OK | MB_ICONINFORMATION);
                    }
                    else
                    {
                        SYSTEMTIME st{};
                        GetLocalTime(&st);
                        wchar_t todayBuf[16]{};
                        swprintf_s(todayBuf, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
                        m_settings.lastSevenZipUpdateCheckDate = todayBuf;
                        m_settings.Save();

                        if (p->latest > p->installed)
                        {
                            const std::wstring latestStr = p->latest.Format();
                            if (p->manual || !EqualsIgnoreCase(m_settings.ignoredSevenZipVersion, latestStr))
                            {
                                ShowUpdateAvailableDialog(m_hwnd, p->installed.Format(), latestStr, p->installed.major < 21);
                            }
                        }
                        else if (p->manual)
                        {
                            MessageBoxW(m_hwnd, (L"目前已安裝最新版本的 7-Zip（" + p->installed.Format() + L"），無需更新。").c_str(),
                                L"檢查 7-Zip 更新", MB_OK | MB_ICONINFORMATION);
                        }
                    }
                    delete p;
                    return 0;
                }

                case WM_CLOSE:
                {
                    WINDOWPLACEMENT wp{};
                    wp.length = sizeof(wp);
                    if (GetWindowPlacement(m_hwnd, &wp))
                    {
                        m_settings.windowMaximized = (wp.showCmd == SW_SHOWMAXIMIZED);
                        const float inv = m_dpi > 0.1f ? (1.0f / m_dpi) : 1.0f;
                        const int lw = static_cast<int>((wp.rcNormalPosition.right - wp.rcNormalPosition.left) * inv);
                        const int lh = static_cast<int>((wp.rcNormalPosition.bottom - wp.rcNormalPosition.top) * inv);
                        if (lw >= 680 && lh >= 420)
                        {
                            m_settings.windowWidth = lw;
                            m_settings.windowHeight = lh;
                        }
                    }
                    m_settings.previewVisible = m_previewVisible;
                    m_settings.Save();
                    m_preview.Destroy();
                    DestroyWindow(m_hwnd);
                    return 0;
                }

                case WM_DESTROY:
                    PostQuitMessage(0);
                    return 0;
                }

                return DefWindowProcW(m_hwnd, msg, wParam, lParam);
            }

            SevenZipInfo m_info;
            std::wstring m_initialArchive;
            UiSettings m_settings;
            std::wstring m_previewTempRoot;

            HWND m_hwnd = nullptr;
            HWND m_hBtnOpen = nullptr;
            HWND m_hBtnCompress = nullptr;
            HWND m_hBtnSmartExtract = nullptr;
            HWND m_hBtnExtractMenu = nullptr;
            HWND m_hBtnEncoding = nullptr;
            HWND m_hBtnOptions = nullptr;
            HWND m_hBtnUp = nullptr;
            HWND m_hTxtPath = nullptr;
            HWND m_hTxtSearch = nullptr;
            HWND m_hBtnClearSearch = nullptr;
            HWND m_hTree = nullptr;
            HWND m_hList = nullptr;
            HIMAGELIST m_sysImageList = nullptr;
            PreviewPane m_preview;

            RECT m_pathFrameRc{};
            RECT m_searchFrameRc{};
            RECT m_vSplitterRc{};
            RECT m_hSplitterRc{};
            int m_dragMode = 0; // 0=none, 1=vertical, 2=horizontal
            std::wstring m_statusLeft;
            std::wstring m_statusSelection;
            std::wstring m_statusEncoding;

            HFONT m_hFontBody = nullptr;
            HFONT m_hFontBold = nullptr;
            HFONT m_hFontSmall = nullptr;

            float m_dpi = 1.0f;
            bool m_previewVisible = true;
            bool m_suppressTree = false;
            bool m_isLoading = false;
            bool m_isDraggingOut = false;
            int m_selectedEncodingIdx = 0;
            int m_sortCol = 0;
            bool m_sortAsc = true;

            std::atomic<uint64_t> m_loadGen{ 0 };
            std::wstring m_currentArchive;
            std::wstring m_currentFolder;
            std::wstring m_currentPassword;
            bool m_savedPwdChecked = false;
            std::wstring m_activeMcpArg;

            std::vector<ArchiveEntry> m_entries;
            std::unordered_map<std::wstring, std::vector<size_t>> m_entriesByParent;
            std::vector<size_t> m_visibleIndices;
            std::wstring m_activeSearchQuery;
            std::unordered_map<HTREEITEM, std::wstring> m_treePaths;
        };
    }

    int RunArchiveViewerWindow(const SevenZipInfo& info, const std::wstring& initialArchivePath)
    {
        ArchiveViewerApp app(info, initialArchivePath);
        return app.Run();
    }
}
