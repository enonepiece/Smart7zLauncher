using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.Marshalling;
using System.Text;

namespace Smart7zShellExt;

internal static class HResults
{
    public const int S_OK = 0;
    public const int S_FALSE = 1;
    public const int E_NOTIMPL = unchecked((int)0x80004001);
    public const int E_NOINTERFACE = unchecked((int)0x80004002);
    public const int E_POINTER = unchecked((int)0x80004003);
    public const int E_FAIL = unchecked((int)0x80004005);
    public const int E_INVALIDARG = unchecked((int)0x80070057);
    public const int CLASS_E_NOAGGREGATION = unchecked((int)0x80040110);
    public const int CLASS_E_CLASSNOTAVAILABLE = unchecked((int)0x80040111);
}

internal static class ExplorerCommandFlags
{
    public const uint ECF_DEFAULT = 0x00000000;
    public const uint ECF_HASSUBCOMMANDS = 0x00000001;
}

internal static class ExplorerCommandState
{
    public const uint ECS_ENABLED = 0x00000000;
    public const uint ECS_DISABLED = 0x00000001;
    public const uint ECS_HIDDEN = 0x00000002;
}

internal enum CommandActionMode
{
    ExtractSmart,
    ExtractDeleteAfter,
    ViewArchive,
    QuickCompressZip,
    CompressDialog
}

[GeneratedComInterface]
[Guid("00000001-0000-0000-C000-000000000046")]
internal partial interface IClassFactory
{
    [PreserveSig]
    int CreateInstance(IntPtr pUnkOuter, in Guid riid, out IntPtr ppvObject);

    [PreserveSig]
    int LockServer(int fLock);
}

[GeneratedComInterface]
[Guid("43826D1E-E718-42EE-BC55-A1E261C37BFE")]
internal partial interface IShellItem
{
    [PreserveSig]
    int BindToHandler(IntPtr pbc, in Guid bhid, in Guid riid, out IntPtr ppv);

    [PreserveSig]
    int GetParent(out IntPtr ppsi);

    [PreserveSig]
    int GetDisplayName(uint sigdnName, out IntPtr ppszName);

    [PreserveSig]
    int GetAttributes(uint sfgaoMask, out uint psfgaoAttribs);

    [PreserveSig]
    int Compare(IntPtr psi, uint hint, out int piOrder);
}

[GeneratedComInterface]
[Guid("B63EA76D-1F85-456F-A19C-48159EFA858B")]
internal partial interface IShellItemArray
{
    [PreserveSig]
    int BindToHandler(IntPtr pbc, in Guid bhid, in Guid riid, out IntPtr ppvOut);

    [PreserveSig]
    int GetPropertyStore(uint flags, in Guid riid, out IntPtr ppv);

    [PreserveSig]
    int GetPropertyDescriptionList(IntPtr keyType, in Guid riid, out IntPtr ppv);

    [PreserveSig]
    int GetAttributes(uint attribFlags, uint sfgaoMask, out uint psfgaoAttribs);

    [PreserveSig]
    int GetCount(out uint pdwNumItems);

    [PreserveSig]
    int GetItemAt(uint dwIndex, out IShellItem? ppsi);

    [PreserveSig]
    int EnumItems(out IntPtr ppenumShellItems);
}

[GeneratedComInterface]
[Guid("A88826F8-186F-4987-AADE-EA0CEF8FBFE8")]
internal partial interface IEnumExplorerCommand
{
    [PreserveSig]
    int Next(uint celt, IntPtr pUICommand, IntPtr pceltFetched);

    [PreserveSig]
    int Skip(uint celt);

    [PreserveSig]
    int Reset();

    [PreserveSig]
    int Clone(out IEnumExplorerCommand? ppenum);
}

[GeneratedComInterface]
[Guid("A08CE4D0-FA25-44AB-B57C-C7B1C323E0B9")]
internal partial interface IExplorerCommand
{
    [PreserveSig]
    int GetTitle(IShellItemArray? psiItemArray, out IntPtr ppszName);

    [PreserveSig]
    int GetIcon(IShellItemArray? psiItemArray, out IntPtr ppszIcon);

    [PreserveSig]
    int GetToolTip(IShellItemArray? psiItemArray, out IntPtr ppszInfotip);

    [PreserveSig]
    int GetCanonicalName(out Guid pguidCommandName);

    [PreserveSig]
    int GetState(IShellItemArray? psiItemArray, int fOkToBeSlow, out uint pCmdState);

    [PreserveSig]
    int Invoke(IShellItemArray? psiItemArray, IntPtr pbc);

    [PreserveSig]
    int GetFlags(out uint pFlags);

    [PreserveSig]
    int EnumSubCommands(out IEnumExplorerCommand? ppEnum);
}

internal static partial class ShellExtHelpers
{
    private const uint SIGDN_FILESYSPATH = 0x80058000;
    private const uint GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS = 0x00000004;
    private const uint GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT = 0x00000002;

    internal static readonly Guid IExplorerCommandIid = new("A08CE4D0-FA25-44AB-B57C-C7B1C323E0B9");

    private static readonly HashSet<string> SupportedExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".zip",
        ".7z",
        ".rar",
        ".tar",
        ".gz",
        ".xz",
        ".bz2",
        ".iso",
        ".001"
    };

    [LibraryImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static partial bool GetModuleHandleExW(uint dwFlags, IntPtr lpModuleName, out IntPtr phModule);

    [LibraryImport("kernel32.dll", SetLastError = true, StringMarshalling = StringMarshalling.Utf16)]
    private static partial uint GetModuleFileNameW(IntPtr hModule, [Out] char[] lpFilename, uint nSize);

    internal static string? GetModuleDirectory()
    {
        unsafe
        {
            delegate* unmanaged<int> selfPtr = &ComExports.DllCanUnloadNow;
            if (!GetModuleHandleExW(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    (IntPtr)selfPtr,
                    out IntPtr hModule))
            {
                return null;
            }

            char[] buffer = new char[1024];
            uint len = GetModuleFileNameW(hModule, buffer, (uint)buffer.Length);
            if (len == 0 || len >= buffer.Length)
                return null;

            string dllPath = new string(buffer, 0, (int)len);
            return Path.GetDirectoryName(dllPath);
        }
    }

    internal static string? GetLauncherPath()
    {
        string? dir = GetModuleDirectory();
        if (string.IsNullOrEmpty(dir))
            return null;

        string exePath = Path.Combine(dir, "Smart7zLauncher.exe");
        return File.Exists(exePath) ? exePath : null;
    }

    internal static string GetIconSpec()
    {
        string? launcherPath = GetLauncherPath();
        return !string.IsNullOrEmpty(launcherPath)
            ? $"{launcherPath},0"
            : "imageres.dll,-165";
    }

    internal static List<string> GetSelectedFilePaths(IShellItemArray? itemArray)
    {
        var paths = new List<string>();
        if (itemArray is null)
            return paths;

        if (itemArray.GetCount(out uint count) != HResults.S_OK || count == 0)
            return paths;

        for (uint i = 0; i < count; i++)
        {
            if (itemArray.GetItemAt(i, out IShellItem? item) == HResults.S_OK && item is not null)
            {
                if (item.GetDisplayName(SIGDN_FILESYSPATH, out IntPtr pPath) == HResults.S_OK && pPath != IntPtr.Zero)
                {
                    try
                    {
                        string? path = Marshal.PtrToStringUni(pPath);
                        if (!string.IsNullOrEmpty(path))
                            paths.Add(path);
                    }
                    finally
                    {
                        Marshal.FreeCoTaskMem(pPath);
                    }
                }
            }
        }

        return paths;
    }

    /// <summary>
    /// Returns true when every selected item is a supported archive file (and not a directory).
    /// Returns true when itemArray is null during initial menu enumeration.
    /// </summary>
    internal static bool IsArchiveSelection(IShellItemArray? itemArray)
    {
        if (itemArray is null)
            return true;

        var paths = GetSelectedFilePaths(itemArray);
        if (paths.Count == 0)
            return true;

        foreach (string path in paths)
        {
            if (Directory.Exists(path))
                return false;

            string ext = Path.GetExtension(path);
            if (!SupportedExtensions.Contains(ext))
                return false;
        }

        return true;
    }

    internal static string BuildQuickZipTitle(IShellItemArray? itemArray)
    {
        var paths = GetSelectedFilePaths(itemArray);
        if (paths.Count == 0)
            return "快速壓縮為 .zip";

        string targetName;
        if (paths.Count == 1)
        {
            string single = paths[0].TrimEnd('\\');
            targetName = Directory.Exists(single)
                ? Path.GetFileName(single)
                : Path.GetFileNameWithoutExtension(single);
        }
        else
        {
            string? parent = Path.GetDirectoryName(paths[0].TrimEnd('\\'));
            targetName = !string.IsNullOrEmpty(parent) ? Path.GetFileName(parent.TrimEnd('\\')) : "Archive";
        }

        if (string.IsNullOrWhiteSpace(targetName))
            targetName = "Archive";

        return $"快速壓縮為 \"{targetName}.zip\"";
    }

    internal static void LaunchSmart7z(IShellItemArray? itemArray, CommandActionMode mode)
    {
        string? launcherPath = GetLauncherPath();
        if (string.IsNullOrEmpty(launcherPath))
            return;

        var paths = GetSelectedFilePaths(itemArray);
        if (paths.Count == 0)
            return;

        var args = new StringBuilder();
        switch (mode)
        {
            case CommandActionMode.ViewArchive:
                args.Append("--view ");
                args.Append('"').Append(paths[0]).Append('"');
                break;

            case CommandActionMode.ExtractDeleteAfter:
                args.Append("--delete-after ");
                AppendQuotedPaths(args, paths);
                break;

            case CommandActionMode.QuickCompressZip:
                args.Append("--quick-zip ");
                AppendQuotedPaths(args, paths);
                break;

            case CommandActionMode.CompressDialog:
                args.Append("--compress ");
                AppendQuotedPaths(args, paths);
                break;

            default:
                AppendQuotedPaths(args, paths);
                break;
        }

        try
        {
            var psi = new ProcessStartInfo
            {
                FileName = launcherPath,
                Arguments = args.ToString(),
                UseShellExecute = true,
                WorkingDirectory = Path.GetDirectoryName(launcherPath) ?? ""
            };
            Process.Start(psi);
        }
        catch
        {
        }
    }

    private static void AppendQuotedPaths(StringBuilder sb, List<string> paths)
    {
        for (int i = 0; i < paths.Count; i++)
        {
            if (i > 0) sb.Append(' ');
            sb.Append('"').Append(paths[i].TrimEnd('\\')).Append('"');
        }
    }

    internal static IntPtr AllocCoTaskString(string text)
    {
        return Marshal.StringToCoTaskMemUni(text);
    }
}

[GeneratedComClass]
internal sealed partial class Smart7zRootCommand : IExplorerCommand
{
    private static readonly Guid CommandGuid = new("7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A01");

    public int GetTitle(IShellItemArray? psiItemArray, out IntPtr ppszName)
    {
        ppszName = ShellExtHelpers.AllocCoTaskString("Smart7z");
        return HResults.S_OK;
    }

    public int GetIcon(IShellItemArray? psiItemArray, out IntPtr ppszIcon)
    {
        ppszIcon = ShellExtHelpers.AllocCoTaskString(ShellExtHelpers.GetIconSpec());
        return HResults.S_OK;
    }

    public int GetToolTip(IShellItemArray? psiItemArray, out IntPtr ppszInfotip)
    {
        string tip = ShellExtHelpers.IsArchiveSelection(psiItemArray)
            ? "使用 Smart7zLauncher 自動修正編碼並智慧解壓縮"
            : "使用 Smart7zLauncher 建立壓縮檔";
        ppszInfotip = ShellExtHelpers.AllocCoTaskString(tip);
        return HResults.S_OK;
    }

    public int GetCanonicalName(out Guid pguidCommandName)
    {
        pguidCommandName = CommandGuid;
        return HResults.S_OK;
    }

    public int GetState(IShellItemArray? psiItemArray, int fOkToBeSlow, out uint pCmdState)
    {
        pCmdState = ExplorerCommandState.ECS_ENABLED;
        return HResults.S_OK;
    }

    public int Invoke(IShellItemArray? psiItemArray, IntPtr pbc)
    {
        var mode = ShellExtHelpers.IsArchiveSelection(psiItemArray)
            ? CommandActionMode.ExtractSmart
            : CommandActionMode.CompressDialog;
        ShellExtHelpers.LaunchSmart7z(psiItemArray, mode);
        return HResults.S_OK;
    }

    public int GetFlags(out uint pFlags)
    {
        pFlags = ExplorerCommandFlags.ECF_HASSUBCOMMANDS;
        return HResults.S_OK;
    }

    public int EnumSubCommands(out IEnumExplorerCommand? ppEnum)
    {
        ppEnum = new Smart7zEnumSubCommands();
        return HResults.S_OK;
    }
}

[GeneratedComClass]
internal sealed partial class Smart7zActionCommand : IExplorerCommand
{
    private readonly string _title;
    private readonly string _toolTip;
    private readonly Guid _guid;
    private readonly CommandActionMode _mode;
    private readonly bool _archiveOnly;

    public Smart7zActionCommand(string title, string toolTip, Guid guid, CommandActionMode mode, bool archiveOnly)
    {
        _title = title;
        _toolTip = toolTip;
        _guid = guid;
        _mode = mode;
        _archiveOnly = archiveOnly;
    }

    public int GetTitle(IShellItemArray? psiItemArray, out IntPtr ppszName)
    {
        string title = _mode == CommandActionMode.QuickCompressZip
            ? ShellExtHelpers.BuildQuickZipTitle(psiItemArray)
            : _title;
        ppszName = ShellExtHelpers.AllocCoTaskString(title);
        return HResults.S_OK;
    }

    public int GetIcon(IShellItemArray? psiItemArray, out IntPtr ppszIcon)
    {
        ppszIcon = ShellExtHelpers.AllocCoTaskString(ShellExtHelpers.GetIconSpec());
        return HResults.S_OK;
    }

    public int GetToolTip(IShellItemArray? psiItemArray, out IntPtr ppszInfotip)
    {
        ppszInfotip = ShellExtHelpers.AllocCoTaskString(_toolTip);
        return HResults.S_OK;
    }

    public int GetCanonicalName(out Guid pguidCommandName)
    {
        pguidCommandName = _guid;
        return HResults.S_OK;
    }

    public int GetState(IShellItemArray? psiItemArray, int fOkToBeSlow, out uint pCmdState)
    {
        bool isArchive = ShellExtHelpers.IsArchiveSelection(psiItemArray);
        bool visible = _archiveOnly ? isArchive : !isArchive;
        pCmdState = visible ? ExplorerCommandState.ECS_ENABLED : ExplorerCommandState.ECS_HIDDEN;
        return HResults.S_OK;
    }

    public int Invoke(IShellItemArray? psiItemArray, IntPtr pbc)
    {
        ShellExtHelpers.LaunchSmart7z(psiItemArray, _mode);
        return HResults.S_OK;
    }

    public int GetFlags(out uint pFlags)
    {
        pFlags = ExplorerCommandFlags.ECF_DEFAULT;
        return HResults.S_OK;
    }

    public int EnumSubCommands(out IEnumExplorerCommand? ppEnum)
    {
        ppEnum = null;
        return HResults.E_NOTIMPL;
    }
}

[GeneratedComClass]
internal sealed partial class Smart7zEnumSubCommands : IEnumExplorerCommand
{
    private static readonly Guid ExtractGuid = new("7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A02");
    private static readonly Guid ExtractDeleteGuid = new("7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A03");
    private static readonly Guid ViewArchiveGuid = new("7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A04");
    private static readonly Guid QuickZipGuid = new("7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A05");
    private static readonly Guid CompressDialogGuid = new("7A4C9E21-5B8D-4F12-9C3A-8D1E6F2B4A06");

    private readonly IExplorerCommand[] _commands;
    private int _index;

    public Smart7zEnumSubCommands()
    {
        _commands =
        [
            new Smart7zActionCommand(
                "智慧解壓縮",
                "自動判斷單一資料夾並修正舊版 ZIP 檔名編碼後解壓縮",
                ExtractGuid,
                CommandActionMode.ExtractSmart,
                archiveOnly: true),
            new Smart7zActionCommand(
                "智慧解壓縮（完成後移至回收筒）",
                "智慧解壓縮成功後，自動將原壓縮檔移至資源回收筒",
                ExtractDeleteGuid,
                CommandActionMode.ExtractDeleteAfter,
                archiveOnly: true),
            new Smart7zActionCommand(
                "檢視壓縮檔內容",
                "以 Smart7zLauncher GUI 視窗檢視壓縮檔結構與切換編碼",
                ViewArchiveGuid,
                CommandActionMode.ViewArchive,
                archiveOnly: true),
            new Smart7zActionCommand(
                "快速壓縮為 .zip",
                "將選取項目快速壓縮為 .zip（同名時自動加流水號）",
                QuickZipGuid,
                CommandActionMode.QuickCompressZip,
                archiveOnly: false),
            new Smart7zActionCommand(
                "壓縮為...",
                "開啟壓縮設定視窗，自訂格式、壓縮等級、密碼與分卷",
                CompressDialogGuid,
                CommandActionMode.CompressDialog,
                archiveOnly: false)
        ];
        _index = 0;
    }

    private Smart7zEnumSubCommands(IExplorerCommand[] commands, int index)
    {
        _commands = commands;
        _index = index;
    }

    public int Next(uint celt, IntPtr pUICommand, IntPtr pceltFetched)
    {
        if (pUICommand == IntPtr.Zero)
            return HResults.E_POINTER;

        unsafe
        {
            IntPtr* dest = (IntPtr*)pUICommand;
            uint fetched = 0;

            while (fetched < celt && _index < _commands.Length)
            {
                IntPtr pUnk = ComExports.Wrappers.GetOrCreateComInterfaceForObject(
                    _commands[_index],
                    CreateComInterfaceFlags.None);

                Guid iid = ShellExtHelpers.IExplorerCommandIid;
                int hr = Marshal.QueryInterface(pUnk, ref iid, out IntPtr pCmd);
                Marshal.Release(pUnk);

                if (hr != HResults.S_OK)
                    return hr;

                dest[fetched] = pCmd;
                fetched++;
                _index++;
            }

            if (pceltFetched != IntPtr.Zero)
            {
                *(uint*)pceltFetched = fetched;
            }

            return fetched == celt ? HResults.S_OK : HResults.S_FALSE;
        }
    }

    public int Skip(uint celt)
    {
        long target = (long)_index + celt;
        if (target >= _commands.Length)
        {
            _index = _commands.Length;
            return HResults.S_FALSE;
        }

        _index = (int)target;
        return HResults.S_OK;
    }

    public int Reset()
    {
        _index = 0;
        return HResults.S_OK;
    }

    public int Clone(out IEnumExplorerCommand? ppenum)
    {
        ppenum = new Smart7zEnumSubCommands(_commands, _index);
        return HResults.S_OK;
    }
}

[GeneratedComClass]
internal sealed partial class Smart7zClassFactory : IClassFactory
{
    public int CreateInstance(IntPtr pUnkOuter, in Guid riid, out IntPtr ppvObject)
    {
        ppvObject = IntPtr.Zero;

        if (pUnkOuter != IntPtr.Zero)
            return HResults.CLASS_E_NOAGGREGATION;

        var rootCommand = new Smart7zRootCommand();
        IntPtr pUnk = ComExports.Wrappers.GetOrCreateComInterfaceForObject(
            rootCommand,
            CreateComInterfaceFlags.None);

        Guid requested = riid;
        int hr = Marshal.QueryInterface(pUnk, ref requested, out ppvObject);
        Marshal.Release(pUnk);
        return hr;
    }

    public int LockServer(int fLock)
    {
        return HResults.S_OK;
    }
}
