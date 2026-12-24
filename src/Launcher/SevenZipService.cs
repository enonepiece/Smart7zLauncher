using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Windows.Forms;
using Microsoft.VisualBasic.FileIO;
using Microsoft.Win32;

namespace Smart7zLauncher
{
    public sealed class SevenZipInfo
    {
        public string CliPath { get; set; }
        public string GuiPath { get; set; }
        public int MajorVersion { get; set; }
        public bool SupportsMcp => MajorVersion >= 21;
    }

    public sealed class ArchiveEntry
    {
        public string FullPath { get; set; }
        public string Name { get; set; }
        public string ParentPath { get; set; }
        public bool IsDirectory { get; set; }
        public long Size { get; set; }
        public long PackedSize { get; set; }
        public string Modified { get; set; }
        public string Attributes { get; set; }
        public string Crc { get; set; }
        public bool IsEncrypted { get; set; }
    }

    public sealed class ArchiveListResult
    {
        public List<ArchiveEntry> Entries { get; set; } = new List<ArchiveEntry>();
        public Dictionary<string, List<ArchiveEntry>> EntriesByParent { get; set; } = new Dictionary<string, List<ArchiveEntry>>(StringComparer.OrdinalIgnoreCase);
        public bool Success { get; set; }
        public bool RequiresPassword { get; set; }
        public string ErrorMessage { get; set; }
    }

    public sealed class CompressOptions
    {
        public List<string> SourcePaths { get; set; } = new List<string>();
        public string OutputPath { get; set; }
        public string Format { get; set; } = ".zip"; // .zip, .7z, .tar.gz, .tar.xz
        public int CompressionLevel { get; set; } = 5; // 0, 1, 5, 9
        public string Password { get; set; }
        public string ZipEncryptionMethod { get; set; } = "AES256"; // AES256 or ZipCrypto
        public bool Encrypt7zFileNames { get; set; }
        public string SplitVolumeArg { get; set; } // e.g. "-v10m" or empty
    }

    public static class SevenZipService
    {
        private static readonly HashSet<string> JunkTopLevelNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        {
            "__MACOSX",
            ".DS_Store",
            "Thumbs.db",
            "desktop.ini"
        };

        private static readonly string[] CompoundExtensions =
        {
            ".tar.gz",
            ".tar.xz",
            ".tar.bz2",
            ".tar.zst",
            ".tgz",
            ".txz",
            ".tbz2"
        };

        private static readonly System.Text.RegularExpressions.Regex SplitPartRarRegex =
            new System.Text.RegularExpressions.Regex(@"^(?<base>.+)\.part(?<num>\d+)\.rar$", System.Text.RegularExpressions.RegexOptions.IgnoreCase | System.Text.RegularExpressions.RegexOptions.Compiled);

        private static readonly System.Text.RegularExpressions.Regex SplitNumericRegex =
            new System.Text.RegularExpressions.Regex(@"^(?<base>.+?)(?:\.(?:7z|zip|rar|tar|gz|xz|bz2))?\.(?<num>\d{3})$", System.Text.RegularExpressions.RegexOptions.IgnoreCase | System.Text.RegularExpressions.RegexOptions.Compiled);

        public static SevenZipInfo LocateSevenZip()
        {
            // Fast path: reuse cached 7-Zip location without scanning 4 registry hives & FileVersionInfo
            var settings = UiSettings.Load();
            if (!string.IsNullOrWhiteSpace(settings.CachedSevenZipPath) && File.Exists(settings.CachedSevenZipPath))
            {
                string cachedDir = Path.GetDirectoryName(settings.CachedSevenZipPath) ?? string.Empty;
                string cachedGui = Path.Combine(cachedDir, "7zG.exe");
                return new SevenZipInfo
                {
                    CliPath = settings.CachedSevenZipPath,
                    GuiPath = File.Exists(cachedGui) ? cachedGui : settings.CachedSevenZipPath,
                    MajorVersion = settings.CachedSevenZipMajor
                };
            }

            var candidateDirs = new List<string>();

            AddRegistryPath(candidateDirs, RegistryHive.LocalMachine, RegistryView.Registry64);
            AddRegistryPath(candidateDirs, RegistryHive.CurrentUser, RegistryView.Registry64);
            AddRegistryPath(candidateDirs, RegistryHive.LocalMachine, RegistryView.Registry32);
            AddRegistryPath(candidateDirs, RegistryHive.CurrentUser, RegistryView.Registry32);

            candidateDirs.Add(@"C:\Program Files\7-Zip\");
            candidateDirs.Add(@"C:\Program Files (x86)\7-Zip\");

            foreach (string dir in candidateDirs.Distinct(StringComparer.OrdinalIgnoreCase))
            {
                if (string.IsNullOrWhiteSpace(dir))
                    continue;

                string cli = Path.Combine(dir, "7z.exe");
                string gui = Path.Combine(dir, "7zG.exe");

                if (File.Exists(cli))
                {
                    int major = 0;
                    try
                    {
                        var ver = FileVersionInfo.GetVersionInfo(cli);
                        major = ver.FileMajorPart;
                    }
                    catch
                    {
                    }

                    settings.CachedSevenZipPath = cli;
                    settings.CachedSevenZipMajor = major;
                    settings.Save();

                    return new SevenZipInfo
                    {
                        CliPath = cli,
                        GuiPath = File.Exists(gui) ? gui : cli,
                        MajorVersion = major
                    };
                }
            }

            return null;
        }

        private static void AddRegistryPath(List<string> dirs, RegistryHive hive, RegistryView view)
        {
            try
            {
                using (RegistryKey baseKey = RegistryKey.OpenBaseKey(hive, view))
                using (RegistryKey key = baseKey.OpenSubKey(@"SOFTWARE\7-Zip", false))
                {
                    if (key == null)
                        return;

                    string p = key.GetValue("Path") as string;
                    if (!string.IsNullOrWhiteSpace(p))
                        dirs.Add(p);

                    string p64 = key.GetValue("Path64") as string;
                    if (!string.IsNullOrWhiteSpace(p64))
                        dirs.Add(p64);
                }
            }
            catch
            {
            }
        }

        /// <summary>
        /// High-speed lock-free archive listing via direct StreamReader.ReadLine() while draining stderr concurrently.
        /// Always passes -p"" when password is empty so 7-Zip never blocks waiting for stdin.
        /// </summary>
        public static ArchiveListResult ListArchiveEntries(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string password = null)
        {
            var result = new ArchiveListResult();
            if (info == null || string.IsNullOrWhiteSpace(archivePath) || !File.Exists(archivePath))
            {
                result.ErrorMessage = "找不到壓縮檔或 7-Zip。";
                return result;
            }

            var args = new StringBuilder();
            args.Append("l -slt -ba -sccUTF-8 -mmt=on ");
            if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
            {
                args.Append(mcpArg).Append(' ');
            }
            args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
            args.Append("-- \"").Append(archivePath).Append('"');

            var psi = new ProcessStartInfo
            {
                FileName = info.CliPath,
                Arguments = args.ToString(),
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8,
                StandardErrorEncoding = Encoding.UTF8
            };

            var entryMap = new Dictionary<string, ArchiveEntry>(StringComparer.OrdinalIgnoreCase);
            var block = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            string stderr = string.Empty;
            int exitCode = -1;

            try
            {
                using (var proc = new Process { StartInfo = psi })
                {
                    proc.Start();
                    var stderrTask = proc.StandardError.ReadToEndAsync();

                    string line;
                    while ((line = proc.StandardOutput.ReadLine()) != null)
                    {
                        if (string.IsNullOrWhiteSpace(line))
                        {
                            FlushBlock(block, entryMap);
                            continue;
                        }

                        int eqIdx = line.IndexOf(" = ", StringComparison.Ordinal);
                        if (eqIdx > 0)
                        {
                            string key = line.Substring(0, eqIdx).Trim();
                            string val = line.Substring(eqIdx + 3);
                            block[key] = val;
                        }
                    }

                    FlushBlock(block, entryMap);
                    proc.WaitForExit();
                    stderr = stderrTask.GetAwaiter().GetResult();
                    exitCode = proc.ExitCode;
                }
            }
            catch (Exception ex)
            {
                result.ErrorMessage = ex.Message;
                return result;
            }

            if (exitCode != 0)
            {
                if (LooksLikePasswordError(stderr))
                {
                    result.RequiresPassword = true;
                    result.ErrorMessage = string.IsNullOrEmpty(password)
                        ? "此壓縮檔標頭已加密，請輸入密碼。"
                        : "密碼錯誤，無法開啟此壓縮檔。";
                }
                else
                {
                    result.ErrorMessage = string.IsNullOrWhiteSpace(stderr)
                        ? $"7-Zip 讀取失敗（ExitCode={exitCode}）。"
                        : stderr.Trim();
                }

                return result;
            }

            // Synthesize missing intermediate virtual folder entries for reliable TreeView/ListView navigation
            var synthesized = new List<ArchiveEntry>();
            foreach (var entry in entryMap.Values)
            {
                string parent = entry.ParentPath;
                while (!string.IsNullOrEmpty(parent))
                {
                    if (entryMap.ContainsKey(parent))
                        break;

                    string grandParent = GetParentPath(parent);
                    string folderName = GetEntryName(parent);
                    var dirEntry = new ArchiveEntry
                    {
                        FullPath = parent,
                        Name = folderName,
                        ParentPath = grandParent,
                        IsDirectory = true,
                        Size = 0,
                        PackedSize = 0,
                        Modified = string.Empty,
                        Attributes = "D",
                        Crc = string.Empty,
                        IsEncrypted = false
                    };
                    synthesized.Add(dirEntry);
                    parent = grandParent;
                }
            }

            foreach (var sDir in synthesized)
            {
                if (!entryMap.ContainsKey(sDir.FullPath))
                    entryMap[sDir.FullPath] = sDir;
            }

            result.Entries = entryMap.Values
                .OrderByDescending(e => e.IsDirectory)
                .ThenBy(e => e.FullPath, StringComparer.OrdinalIgnoreCase)
                .ToList();

            // Pre-index by ParentPath on the background thread for O(1) folder switching
            var byParent = new Dictionary<string, List<ArchiveEntry>>(StringComparer.OrdinalIgnoreCase);
            foreach (var entry in result.Entries)
            {
                string parentKey = entry.ParentPath ?? string.Empty;
                List<ArchiveEntry> bucket;
                if (!byParent.TryGetValue(parentKey, out bucket))
                {
                    bucket = new List<ArchiveEntry>();
                    byParent[parentKey] = bucket;
                }
                bucket.Add(entry);
            }
            result.EntriesByParent = byParent;
            result.Success = true;
            return result;
        }

        private static void FlushBlock(
            Dictionary<string, string> block,
            Dictionary<string, ArchiveEntry> entryMap)
        {
            if (block.Count == 0)
                return;

            string rawPath;
            if (!block.TryGetValue("Path", out rawPath) || string.IsNullOrWhiteSpace(rawPath))
            {
                block.Clear();
                return;
            }

            string normalized = NormalizeArchivePath(rawPath);
            if (string.IsNullOrEmpty(normalized))
            {
                block.Clear();
                return;
            }

            bool isDir = false;
            string folderVal;
            if (block.TryGetValue("Folder", out folderVal))
            {
                isDir = string.Equals(folderVal.Trim(), "+", StringComparison.Ordinal);
            }

            string attrs = GetValueOrEmpty(block, "Attributes");
            if (!isDir && attrs.StartsWith("D", StringComparison.OrdinalIgnoreCase))
            {
                isDir = true;
            }

            long size = ParseLong(GetValueOrEmpty(block, "Size"));
            long packed = ParseLong(GetValueOrEmpty(block, "Packed Size"));
            string modified = GetValueOrEmpty(block, "Modified");
            string crc = GetValueOrEmpty(block, "CRC");
            bool encrypted = string.Equals(GetValueOrEmpty(block, "Encrypted").Trim(), "+", StringComparison.Ordinal);

            var entry = new ArchiveEntry
            {
                FullPath = normalized,
                Name = GetEntryName(normalized),
                ParentPath = GetParentPath(normalized),
                IsDirectory = isDir,
                Size = isDir ? 0 : size,
                PackedSize = isDir ? 0 : packed,
                Modified = modified,
                Attributes = attrs,
                Crc = crc,
                IsEncrypted = encrypted
            };

            entryMap[normalized] = entry;
            block.Clear();
        }

        public static bool ShouldCreateSubFolder(List<ArchiveEntry> entries)
        {
            if (entries == null || entries.Count == 0)
                return true;

            var topLevelItems = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var entry in entries)
            {
                if (string.IsNullOrEmpty(entry.FullPath))
                    continue;

                int slash = entry.FullPath.IndexOf('\\');
                string topName = slash >= 0 ? entry.FullPath.Substring(0, slash) : entry.FullPath;
                if (string.IsNullOrEmpty(topName) || topName == "." || topName == "..")
                    continue;

                if (JunkTopLevelNames.Contains(topName))
                    continue;

                topLevelItems.Add(topName);
                if (topLevelItems.Count > 1)
                    return true;
            }

            return false;
        }

        /// <summary>
        /// Ultra-fast check determining whether Smart Extract should create a wrapping subfolder.
        /// For .zip files: uses single-pass binary Central Directory scan (&lt;1ms, zero process spawn).
        /// For other formats (.7z/.rar/.tar): streams 7z.exe and terminates as soon as 2 top-level items are found.
        /// </summary>
        public static bool ShouldCreateSubFolderFast(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string password,
            out HashSet<string> knownTopItems,
            out bool hasEncryptedHint)
        {
            knownTopItems = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            hasEncryptedHint = false;

            string ext = Path.GetExtension(archivePath);
            if (string.Equals(ext, ".zip", StringComparison.OrdinalIgnoreCase))
            {
                var zipInfo = ZipEncodingDetector.AnalyzeZip(archivePath);
                hasEncryptedHint = zipInfo.HasEncryptedEntries;
                if (zipInfo.HasValidStructure)
                {
                    foreach (var item in zipInfo.TopLevelItems)
                        knownTopItems.Add(item);
                    return zipInfo.ShouldCreateSubFolder;
                }
            }

            var args = new StringBuilder();
            args.Append("l -slt -ba -sccUTF-8 ");
            if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
            {
                args.Append(mcpArg).Append(' ');
            }
            args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
            args.Append("-- \"").Append(archivePath).Append('"');

            var psi = new ProcessStartInfo
            {
                FileName = info.CliPath,
                Arguments = args.ToString(),
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8,
                StandardErrorEncoding = Encoding.UTF8
            };

            try
            {
                using (var proc = new Process { StartInfo = psi })
                {
                    proc.Start();
                    var stderrTask = proc.StandardError.ReadToEndAsync();
                    bool shortCircuited = false;

                    string line;
                    while ((line = proc.StandardOutput.ReadLine()) != null)
                    {
                        if (line.StartsWith("Encrypted = +", StringComparison.Ordinal))
                        {
                            hasEncryptedHint = true;
                            continue;
                        }

                        const string prefix = "Path = ";
                        if (!line.StartsWith(prefix, StringComparison.Ordinal))
                            continue;

                        string entryPath = line.Substring(prefix.Length).Trim();
                        string normalized = NormalizeArchivePath(entryPath);
                        if (string.IsNullOrEmpty(normalized))
                            continue;

                        int slash = normalized.IndexOf('\\');
                        string topName = slash >= 0 ? normalized.Substring(0, slash) : normalized;
                        if (string.IsNullOrEmpty(topName) || JunkTopLevelNames.Contains(topName))
                            continue;

                        knownTopItems.Add(topName);
                        if (knownTopItems.Count > 1)
                        {
                            shortCircuited = true;
                            try { if (!proc.HasExited) proc.Kill(); } catch { }
                            break;
                        }
                    }

                    if (!shortCircuited)
                    {
                        proc.WaitForExit();
                        string stderr = stderrTask.GetAwaiter().GetResult();
                        if (proc.ExitCode != 0)
                        {
                            if (LooksLikePasswordError(stderr))
                                hasEncryptedHint = true;
                            return true;
                        }
                    }
                }
            }
            catch
            {
                return true;
            }

            return knownTopItems.Count > 1;
        }

        public static int SmartExtract(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            bool deleteAfter,
            string password = null,
            IWin32Window owner = null,
            string batchLabel = null,
            string overrideBaseName = null)
        {
            // Feature 2: Two-layer compound TAR (.tar.gz / .tar.xz / .tar.bz2 / .tgz / etc.) single-step extraction
            if (IsCompoundTarArchive(archivePath))
            {
                return SmartExtractCompoundTar(info, archivePath, mcpArg, deleteAfter, password, owner, batchLabel);
            }

            HashSet<string> knownTopItems;
            bool hasEncryptedHint;
            bool shouldCreateFolder = ShouldCreateSubFolderFast(
                info, archivePath, mcpArg, password, out knownTopItems, out hasEncryptedHint);

            string parentDir = Path.GetDirectoryName(archivePath);
            if (string.IsNullOrEmpty(parentDir))
                return 1;

            if (!ConfirmDiskSpaceAvailable(archivePath, parentDir, -1, owner))
                return 1;

            string targetDir = parentDir;
            bool createdNewFolder = false;
            string overwriteFlag = "-aoa";

            if (shouldCreateFolder)
            {
                string folderBaseName = !string.IsNullOrWhiteSpace(overrideBaseName)
                    ? overrideBaseName
                    : GetArchiveBaseName(archivePath);
                targetDir = GetUniqueDirectoryPath(parentDir, folderBaseName);
                try
                {
                    Directory.CreateDirectory(targetDir);
                    createdNewFolder = true;
                }
                catch (Exception ex)
                {
                    MessageBox.Show(
                        owner,
                        $"無法建立目標資料夾：\n{targetDir}\n\n{ex.Message}",
                        "Smart7zLauncher 錯誤",
                        MessageBoxButtons.OK,
                        MessageBoxIcon.Error);
                    return 1;
                }
            }
            else if (knownTopItems.Count == 1)
            {
                string singleItem = knownTopItems.First();
                string existingPath = Path.Combine(parentDir, singleItem);
                if (File.Exists(existingPath) || Directory.Exists(existingPath))
                {
                    overwriteFlag = ExtractionProgressDialog.ShowOverwritePrompt(
                        owner,
                        $"目標位置已存在同名項目：\n「{singleItem}」\n\n請選擇處理方式：");
                    if (overwriteFlag == null)
                        return 1;
                }
            }

            int exitCode = ExtractTo(
                info,
                archivePath,
                targetDir,
                mcpArg,
                selectedPaths: null,
                password: password,
                workingDirectory: parentDir,
                owner: owner,
                overwriteFlag: overwriteFlag,
                batchLabel: batchLabel,
                promptPasswordIfHinted: hasEncryptedHint,
                skipDiskSpaceCheck: true);

            if (exitCode != 0)
            {
                CleanupEmptyDirectory(createdNewFolder, targetDir);
                return exitCode;
            }

            if (deleteAfter)
            {
                RecycleArchiveAndVolumes(archivePath, owner);
            }

            return 0;
        }

        private static int SmartExtractCompoundTar(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            bool deleteAfter,
            string password,
            IWin32Window owner,
            string batchLabel)
        {
            string parentDir = Path.GetDirectoryName(archivePath);
            if (string.IsNullOrEmpty(parentDir))
                return 1;

            if (!ConfirmDiskSpaceAvailable(archivePath, parentDir, -1, owner))
                return 1;

            string baseName = GetArchiveBaseName(archivePath);
            string tempDir = Path.Combine(Path.GetTempPath(), $"Smart7zTar_{Guid.NewGuid():N}");

            try
            {
                Directory.CreateDirectory(tempDir);
                string label = string.IsNullOrEmpty(batchLabel)
                    ? Path.GetFileName(archivePath)
                    : $"{batchLabel} {Path.GetFileName(archivePath)}";

                var args = new StringBuilder();
                args.Append("x -bsp1 -bb1 -mmt=on -sccUTF-8 -aoa ");
                args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
                args.Append("-o\"").Append(FormatOutputDirFor7z(tempDir)).Append("\" -- \"").Append(archivePath).Append('"');

                string stdErr;
                bool cancelled;
                int outerRc = ExtractionProgressDialog.RunSevenZipWithProgress(
                    owner,
                    "正在解壓縮外層壓縮檔",
                    label,
                    info.CliPath,
                    args.ToString(),
                    parentDir,
                    out stdErr,
                    out cancelled,
                    showOpenFolderCheckbox: false);

                if (outerRc != 0 || cancelled)
                    return outerRc;

                string innerTar = Directory.GetFiles(tempDir, "*.tar", System.IO.SearchOption.TopDirectoryOnly).FirstOrDefault();
                if (string.IsNullOrEmpty(innerTar))
                    innerTar = Directory.GetFiles(tempDir, "*", System.IO.SearchOption.TopDirectoryOnly).FirstOrDefault();

                if (string.IsNullOrEmpty(innerTar))
                    return 1;

                // Analyze inner TAR structure directly, then extract straight to original parentDir
                HashSet<string> knownTopItems;
                bool hasEnc;
                bool shouldCreateFolder = ShouldCreateSubFolderFast(info, innerTar, mcpArg, password, out knownTopItems, out hasEnc);

                string targetDir = parentDir;
                bool createdNewFolder = false;
                string overwriteFlag = "-aoa";

                if (shouldCreateFolder)
                {
                    targetDir = GetUniqueDirectoryPath(parentDir, baseName);
                    Directory.CreateDirectory(targetDir);
                    createdNewFolder = true;
                }
                else if (knownTopItems.Count == 1)
                {
                    string singleItem = knownTopItems.First();
                    string existingPath = Path.Combine(parentDir, singleItem);
                    if (File.Exists(existingPath) || Directory.Exists(existingPath))
                    {
                        overwriteFlag = ExtractionProgressDialog.ShowOverwritePrompt(
                            owner,
                            $"目標位置已存在同名項目：\n「{singleItem}」\n\n請選擇處理方式：");
                        if (overwriteFlag == null)
                            return 1;
                    }
                }

                int innerRc = ExtractTo(
                    info,
                    innerTar,
                    targetDir,
                    mcpArg,
                    selectedPaths: null,
                    password: password,
                    workingDirectory: parentDir,
                    owner: owner,
                    overwriteFlag: overwriteFlag,
                    batchLabel: batchLabel,
                    promptPasswordIfHinted: false,
                    skipDiskSpaceCheck: true);

                if (innerRc != 0)
                {
                    CleanupEmptyDirectory(createdNewFolder, targetDir);
                    return innerRc;
                }

                if (deleteAfter)
                {
                    RecycleArchiveAndVolumes(archivePath, owner);
                }

                return 0;
            }
            catch (Exception ex)
            {
                MessageBox.Show(owner, $"解壓縮雙層壓縮檔失敗：\n{ex.Message}", "Smart7zLauncher 錯誤", MessageBoxButtons.OK, MessageBoxIcon.Error);
                return 1;
            }
            finally
            {
                try
                {
                    if (Directory.Exists(tempDir))
                        Directory.Delete(tempDir, true);
                }
                catch
                {
                }
            }
        }

        public static int ExtractHere(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string password = null,
            IWin32Window owner = null,
            long knownUncompressedBytes = -1)
        {
            string parentDir = Path.GetDirectoryName(archivePath);
            if (string.IsNullOrEmpty(parentDir))
                return 1;

            if (!ConfirmDiskSpaceAvailable(archivePath, parentDir, knownUncompressedBytes, owner))
                return 1;

            return ExtractTo(
                info,
                archivePath,
                parentDir,
                mcpArg,
                selectedPaths: null,
                password: password,
                workingDirectory: parentDir,
                owner: owner,
                overwriteFlag: null,
                skipDiskSpaceCheck: true);
        }

        public static int ExtractToNamedFolder(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string password = null,
            IWin32Window owner = null,
            long knownUncompressedBytes = -1)
        {
            string parentDir = Path.GetDirectoryName(archivePath);
            if (string.IsNullOrEmpty(parentDir))
                return 1;

            if (!ConfirmDiskSpaceAvailable(archivePath, parentDir, knownUncompressedBytes, owner))
                return 1;

            string targetDir = GetUniqueDirectoryPath(parentDir, GetArchiveBaseName(archivePath));
            try
            {
                Directory.CreateDirectory(targetDir);
            }
            catch (Exception ex)
            {
                MessageBox.Show(owner, $"無法建立目標資料夾：\n{targetDir}\n\n{ex.Message}", "Smart7zLauncher 錯誤", MessageBoxButtons.OK, MessageBoxIcon.Error);
                return 1;
            }

            int rc = ExtractTo(
                info,
                archivePath,
                targetDir,
                mcpArg,
                selectedPaths: null,
                password: password,
                workingDirectory: parentDir,
                owner: owner,
                overwriteFlag: "-aoa",
                skipDiskSpaceCheck: true);

            if (rc != 0)
                CleanupEmptyDirectory(true, targetDir);

            return rc;
        }

        private static void RecycleArchiveAndVolumes(string archivePath, IWin32Window owner)
        {
            var volumes = GetAllVolumeFiles(archivePath);
            foreach (string vol in volumes)
            {
                if (!File.Exists(vol))
                    continue;
                try
                {
                    FileSystem.DeleteFile(vol, UIOption.OnlyErrorDialogs, RecycleOption.SendToRecycleBin);
                }
                catch (Exception ex)
                {
                    MessageBox.Show(
                        owner,
                        $"解壓縮已完成，但無法將原檔移至資源回收筒：\n{vol}\n\n{ex.Message}",
                        "Smart7zLauncher 提示",
                        MessageBoxButtons.OK,
                        MessageBoxIcon.Warning);
                }
            }
        }

        public static int ExtractTo(
            SevenZipInfo info,
            string archivePath,
            string targetDir,
            string mcpArg,
            IEnumerable<string> selectedPaths = null,
            string password = null,
            string workingDirectory = null,
            IWin32Window owner = null,
            string overwriteFlag = null,
            string batchLabel = null,
            bool promptPasswordIfHinted = false,
            bool skipDiskSpaceCheck = false,
            long knownUncompressedBytes = -1)
        {
            if (!skipDiskSpaceCheck && !ConfirmDiskSpaceAvailable(archivePath, targetDir, knownUncompressedBytes, owner))
                return 1;

            string safeTargetDir = FormatOutputDirFor7z(targetDir);
            string listFilePath = null;
            string currentPassword = password;

            if (promptPasswordIfHinted && string.IsNullOrEmpty(currentPassword))
            {
                // Auto-try saved DPAPI common passwords before prompting
                string savedMatch = PasswordManager.TryFindWorkingPassword(info, archivePath, mcpArg);
                if (!string.IsNullOrEmpty(savedMatch))
                {
                    currentPassword = savedMatch;
                }
                else
                {
                    string input = ExtractionProgressDialog.ShowFluentPasswordDialog(
                        owner,
                        "輸入壓縮檔密碼",
                        $"「{Path.GetFileName(archivePath)}」包含加密檔案，請輸入密碼：");
                    if (input == null)
                        return 1;
                    currentPassword = input;
                }
            }

            var selectedList = selectedPaths?.Where(p => !string.IsNullOrWhiteSpace(p)).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            if (selectedList != null && selectedList.Count > 0)
            {
                listFilePath = Path.Combine(Path.GetTempPath(), $"Smart7zList_{Guid.NewGuid():N}.txt");
                File.WriteAllLines(listFilePath, selectedList, new UTF8Encoding(false));
            }

            string effectiveOverwrite = overwriteFlag;
            if (string.IsNullOrEmpty(effectiveOverwrite))
            {
                // Prompt only when targetDir already has items that could collide
                if (Directory.Exists(targetDir) && Directory.EnumerateFileSystemEntries(targetDir).Any())
                {
                    effectiveOverwrite = ExtractionProgressDialog.ShowOverwritePrompt(
                        owner,
                        $"目標資料夾已包含檔案：\n{targetDir}\n\n如遇同名檔案，請選擇處理方式：");
                    if (effectiveOverwrite == null)
                    {
                        if (!string.IsNullOrEmpty(listFilePath)) { try { File.Delete(listFilePath); } catch { } }
                        return 1;
                    }
                }
                else
                {
                    effectiveOverwrite = "-aoa";
                }
            }

            string label = string.IsNullOrEmpty(batchLabel)
                ? Path.GetFileName(archivePath)
                : $"{batchLabel} {Path.GetFileName(archivePath)}";

            try
            {
                while (true)
                {
                    var args = new StringBuilder();
                    args.Append("x -bsp1 -bb1 -mmt=on -sccUTF-8 ").Append(effectiveOverwrite).Append(' ');
                    if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
                    {
                        args.Append(mcpArg).Append(' ');
                    }
                    args.Append("-p\"").Append(EscapePasswordForCmd(currentPassword)).Append("\" ");
                    if (!string.IsNullOrEmpty(listFilePath))
                    {
                        args.Append("-scsUTF-8 -i@\"").Append(listFilePath).Append("\" ");
                    }
                    args.Append("-o\"").Append(safeTargetDir).Append("\" -- \"").Append(archivePath).Append('"');

                    string stdErr;
                    bool cancelled;
                    int exitCode = ExtractionProgressDialog.RunSevenZipWithProgress(
                        owner,
                        "正在解壓縮",
                        label,
                        info.CliPath,
                        args.ToString(),
                        workingDirectory ?? Path.GetDirectoryName(archivePath) ?? string.Empty,
                        out stdErr,
                        out cancelled,
                        showOpenFolderCheckbox: true);

                    if (exitCode == 0)
                    {
                        OpenFolderIfConfigured(targetDir);
                        return 0;
                    }

                    if (cancelled)
                        return exitCode;

                    if (LooksLikePasswordError(stdErr))
                    {
                        string retryPwd = ExtractionProgressDialog.ShowFluentPasswordDialog(
                            owner,
                            string.IsNullOrEmpty(currentPassword) ? "輸入壓縮檔密碼" : "密碼錯誤",
                            $"無法解密「{Path.GetFileName(archivePath)}」，請重新輸入密碼：");
                        if (retryPwd == null)
                            return exitCode;

                        currentPassword = retryPwd;
                        continue;
                    }

                    string errMsg = string.IsNullOrWhiteSpace(stdErr)
                        ? $"解壓縮失敗（ExitCode={exitCode}）。"
                        : stdErr.Trim();
                    MessageBox.Show(owner, errMsg, "Smart7zLauncher - 解壓縮失敗", MessageBoxButtons.OK, MessageBoxIcon.Error);
                    return exitCode;
                }
            }
            finally
            {
                if (!string.IsNullOrEmpty(listFilePath))
                {
                    try { File.Delete(listFilePath); } catch { }
                }
            }
        }

        public static string ExtractSingleToTemp(
            SevenZipInfo info,
            string archivePath,
            string entryPath,
            string tempDir,
            string mcpArg,
            string password = null,
            long expectedSize = -1)
        {
            Directory.CreateDirectory(tempDir);

            // Instant 0ms cache reuse for previewing already-extracted files
            string expected = Path.Combine(tempDir, entryPath.Replace('/', '\\'));
            if (expectedSize >= 0 && File.Exists(expected))
            {
                try
                {
                    if (new FileInfo(expected).Length == expectedSize)
                        return expected;
                }
                catch
                {
                }
            }

            string listFilePath = Path.Combine(Path.GetTempPath(), $"Smart7zPreviewList_{Guid.NewGuid():N}.txt");
            File.WriteAllLines(listFilePath, new[] { entryPath }, new UTF8Encoding(false));

            var args = new StringBuilder();
            args.Append("x -y -mmt=on -sccUTF-8 -scsUTF-8 ");
            if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
            {
                args.Append(mcpArg).Append(' ');
            }
            args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
            args.Append("-i@\"").Append(listFilePath).Append("\" ");
            args.Append("-o\"").Append(FormatOutputDirFor7z(tempDir)).Append("\" ");
            args.Append("-- \"").Append(archivePath).Append('"');

            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = info.CliPath,
                    Arguments = args.ToString(),
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    StandardOutputEncoding = Encoding.UTF8,
                    StandardErrorEncoding = Encoding.UTF8
                };

                using (var proc = Process.Start(psi))
                {
                    if (proc == null)
                        return null;
                    var errTask = proc.StandardError.ReadToEndAsync();
                    proc.StandardOutput.ReadToEnd();
                    proc.WaitForExit();
                    errTask.GetAwaiter().GetResult();
                    if (proc.ExitCode != 0)
                        return null;
                }

                return File.Exists(expected) ? expected : null;
            }
            catch
            {
                return null;
            }
            finally
            {
                try { File.Delete(listFilePath); } catch { }
            }
        }

        public static bool ExtractAllToTemp(
            SevenZipInfo info,
            string archivePath,
            string targetDir,
            string mcpArg,
            string password = null)
        {
            if (info == null || string.IsNullOrEmpty(targetDir) || !File.Exists(archivePath))
                return false;

            Directory.CreateDirectory(targetDir);

            var args = new StringBuilder();
            args.Append("x -y -mmt=on -sccUTF-8 -aoa ");
            if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
            {
                args.Append(mcpArg).Append(' ');
            }
            args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
            args.Append("-o\"").Append(FormatOutputDirFor7z(targetDir)).Append("\" ");
            args.Append("-- \"").Append(archivePath).Append('"');

            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = info.CliPath,
                    Arguments = args.ToString(),
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    StandardOutputEncoding = Encoding.UTF8,
                    StandardErrorEncoding = Encoding.UTF8
                };

                using (var proc = Process.Start(psi))
                {
                    if (proc == null)
                        return false;
                    var errTask = proc.StandardError.ReadToEndAsync();
                    proc.StandardOutput.ReadToEnd();
                    proc.WaitForExit();
                    errTask.GetAwaiter().GetResult();
                    return proc.ExitCode == 0;
                }
            }
            catch
            {
                return false;
            }
        }

        public static bool ExtractEntriesToTemp(
            SevenZipInfo info,
            string archivePath,
            IEnumerable<string> entryPaths,
            string tempDir,
            string mcpArg,
            string password = null)
        {
            var list = entryPaths?.Where(p => !string.IsNullOrWhiteSpace(p)).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            if (info == null || list == null || list.Count == 0 || !File.Exists(archivePath))
                return false;

            Directory.CreateDirectory(tempDir);
            string listFilePath = Path.Combine(Path.GetTempPath(), $"Smart7zDragList_{Guid.NewGuid():N}.txt");
            File.WriteAllLines(listFilePath, list, new UTF8Encoding(false));

            var args = new StringBuilder();
            args.Append("x -y -mmt=on -sccUTF-8 -scsUTF-8 ");
            if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
            {
                args.Append(mcpArg).Append(' ');
            }
            args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
            args.Append("-i@\"").Append(listFilePath).Append("\" ");
            args.Append("-o\"").Append(FormatOutputDirFor7z(tempDir)).Append("\" ");
            args.Append("-- \"").Append(archivePath).Append('"');

            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = info.CliPath,
                    Arguments = args.ToString(),
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    StandardOutputEncoding = Encoding.UTF8,
                    StandardErrorEncoding = Encoding.UTF8
                };

                using (var proc = Process.Start(psi))
                {
                    if (proc == null)
                        return false;
                    var errTask = proc.StandardError.ReadToEndAsync();
                    proc.StandardOutput.ReadToEnd();
                    proc.WaitForExit();
                    errTask.GetAwaiter().GetResult();
                    return proc.ExitCode == 0;
                }
            }
            catch
            {
                return false;
            }
            finally
            {
                try { File.Delete(listFilePath); } catch { }
            }
        }

        public static int TestArchive(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string password = null,
            IWin32Window owner = null)
        {
            var args = new StringBuilder();
            args.Append("t -bsp1 -mmt=on -sccUTF-8 ");
            if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
            {
                args.Append(mcpArg).Append(' ');
            }
            args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
            args.Append("-- \"").Append(archivePath).Append('"');

            string stdErr;
            bool cancelled;
            int exitCode = ExtractionProgressDialog.RunSevenZipWithProgress(
                owner,
                "正在測試壓縮檔完整性",
                Path.GetFileName(archivePath),
                info.CliPath,
                args.ToString(),
                Path.GetDirectoryName(archivePath) ?? string.Empty,
                out stdErr,
                out cancelled);

            if (cancelled)
                return exitCode;

            if (exitCode == 0)
            {
                MessageBox.Show(
                    owner,
                    $"測試完成：「{Path.GetFileName(archivePath)}」完整無誤！",
                    "Smart7zLauncher - 測試通過",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Information);
            }
            else
            {
                string msg = string.IsNullOrWhiteSpace(stdErr)
                    ? $"壓縮檔測試失敗（ExitCode={exitCode}）。"
                    : stdErr.Trim();
                MessageBox.Show(
                    owner,
                    msg,
                    "Smart7zLauncher - 測試失敗",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Error);
            }

            return exitCode;
        }

        public static int AddFilesToArchive(
            SevenZipInfo info,
            string archivePath,
            IEnumerable<string> sourcePaths,
            string targetSubFolder,
            string mcpArg,
            string password,
            out string errorMessage,
            IWin32Window owner = null)
        {
            errorMessage = null;
            string ext = Path.GetExtension(archivePath) ?? string.Empty;
            if (string.Equals(ext, ".rar", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(ext, ".iso", StringComparison.OrdinalIgnoreCase))
            {
                errorMessage = $"7-Zip 不支援將檔案加入 {ext.ToUpperInvariant()} 壓縮檔。";
                return 1;
            }

            var sources = sourcePaths?.Where(p => File.Exists(p) || Directory.Exists(p)).ToList();
            if (sources == null || sources.Count == 0)
            {
                errorMessage = "沒有可加入的檔案或資料夾。";
                return 1;
            }

            string listFilePath = null;
            string stagingRoot = null;
            string workDir = Path.GetDirectoryName(archivePath) ?? string.Empty;

            try
            {
                var args = new StringBuilder();
                args.Append("a -bsp1 -bb1 -mmt=on -sccUTF-8 ");
                if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
                {
                    args.Append(mcpArg).Append(' ');
                }
                if (!string.IsNullOrEmpty(password))
                {
                    args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
                }

                string cleanSub = (targetSubFolder ?? string.Empty).Replace('/', '\\').Trim().Trim('\\');
                if (string.IsNullOrEmpty(cleanSub))
                {
                    listFilePath = Path.Combine(Path.GetTempPath(), $"Smart7zAddList_{Guid.NewGuid():N}.txt");
                    File.WriteAllLines(listFilePath, sources, new UTF8Encoding(false));
                    args.Append("-scsUTF-8 -i@\"").Append(listFilePath).Append("\" ");
                    args.Append("-- \"").Append(archivePath).Append('"');
                }
                else
                {
                    stagingRoot = Path.Combine(Path.GetTempPath(), $"Smart7zAdd_{Guid.NewGuid():N}");
                    string destSub = Path.Combine(stagingRoot, cleanSub);
                    Directory.CreateDirectory(destSub);

                    foreach (string src in sources)
                    {
                        string name = Path.GetFileName(src.TrimEnd('\\'));
                        if (string.IsNullOrEmpty(name))
                            continue;

                        string dest = Path.Combine(destSub, name);
                        if (Directory.Exists(src))
                            CopyDirectoryRecursive(src, dest);
                        else if (File.Exists(src))
                            File.Copy(src, dest, overwrite: true);
                    }

                    string topSegment = cleanSub.Contains("\\") ? cleanSub.Substring(0, cleanSub.IndexOf('\\')) : cleanSub;
                    workDir = stagingRoot;
                    args.Append("-- \"").Append(archivePath).Append("\" \"").Append(topSegment).Append('"');
                }

                string stdErr;
                bool cancelled;
                int exitCode = ExtractionProgressDialog.RunSevenZipWithProgress(
                    owner,
                    "正在加入檔案",
                    Path.GetFileName(archivePath),
                    info.CliPath,
                    args.ToString(),
                    workDir,
                    out stdErr,
                    out cancelled);

                if (exitCode != 0 && !cancelled)
                {
                    errorMessage = string.IsNullOrWhiteSpace(stdErr)
                        ? $"加入檔案失敗（ExitCode={exitCode}）。"
                        : stdErr.Trim();
                }

                return exitCode;
            }
            catch (Exception ex)
            {
                errorMessage = ex.Message;
                return 1;
            }
            finally
            {
                if (!string.IsNullOrEmpty(listFilePath))
                {
                    try { File.Delete(listFilePath); } catch { }
                }
                if (!string.IsNullOrEmpty(stagingRoot))
                {
                    try { Directory.Delete(stagingRoot, true); } catch { }
                }
            }
        }

        private static bool LooksLikePasswordError(string stderr)
        {
            if (string.IsNullOrEmpty(stderr))
                return false;
            return stderr.IndexOf("password", StringComparison.OrdinalIgnoreCase) >= 0 ||
                   stderr.IndexOf("encrypted", StringComparison.OrdinalIgnoreCase) >= 0 ||
                   stderr.IndexOf("Can not open encrypted archive", StringComparison.OrdinalIgnoreCase) >= 0 ||
                   stderr.IndexOf("Data Error in encrypted file", StringComparison.OrdinalIgnoreCase) >= 0;
        }

        private static void CopyDirectoryRecursive(string sourceDir, string targetDir)
        {
            Directory.CreateDirectory(targetDir);
            foreach (string file in Directory.GetFiles(sourceDir))
            {
                string destFile = Path.Combine(targetDir, Path.GetFileName(file));
                File.Copy(file, destFile, overwrite: true);
            }
            foreach (string dir in Directory.GetDirectories(sourceDir))
            {
                string destSub = Path.Combine(targetDir, Path.GetFileName(dir));
                CopyDirectoryRecursive(dir, destSub);
            }
        }

        public static int DeleteEntriesFromArchive(
            SevenZipInfo info,
            string archivePath,
            IEnumerable<string> entryPaths,
            string mcpArg,
            string password,
            out string errorMessage,
            IWin32Window owner = null)
        {
            errorMessage = null;
            string ext = Path.GetExtension(archivePath) ?? string.Empty;
            if (string.Equals(ext, ".rar", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(ext, ".iso", StringComparison.OrdinalIgnoreCase))
            {
                errorMessage = $"7-Zip 不支援刪除 {ext.ToUpperInvariant()} 壓縮檔內的檔案。";
                return 1;
            }

            var list = entryPaths?.Where(p => !string.IsNullOrWhiteSpace(p)).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            if (list == null || list.Count == 0)
            {
                errorMessage = "沒有選取要刪除的項目。";
                return 1;
            }

            string listFilePath = Path.Combine(Path.GetTempPath(), $"Smart7zDelList_{Guid.NewGuid():N}.txt");
            File.WriteAllLines(listFilePath, list, new UTF8Encoding(false));

            try
            {
                var args = new StringBuilder();
                args.Append("d -bsp1 -bb1 -mmt=on -sccUTF-8 -scsUTF-8 ");
                if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
                    args.Append(mcpArg).Append(' ');
                if (!string.IsNullOrEmpty(password))
                    args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
                args.Append("-i@\"").Append(listFilePath).Append("\" -- \"").Append(archivePath).Append('"');

                string stdErr;
                bool cancelled;
                int rc = ExtractionProgressDialog.RunSevenZipWithProgress(
                    owner,
                    "正在刪除檔案",
                    Path.GetFileName(archivePath),
                    info.CliPath,
                    args.ToString(),
                    Path.GetDirectoryName(archivePath) ?? string.Empty,
                    out stdErr,
                    out cancelled);

                if (rc != 0 && !cancelled)
                {
                    errorMessage = string.IsNullOrWhiteSpace(stdErr) ? $"刪除失敗（ExitCode={rc}）。" : stdErr.Trim();
                }
                return rc;
            }
            catch (Exception ex)
            {
                errorMessage = ex.Message;
                return 1;
            }
            finally
            {
                try { File.Delete(listFilePath); } catch { }
            }
        }

        public static int RenameEntryInArchive(
            SevenZipInfo info,
            string archivePath,
            string oldInternalPath,
            string newInternalPath,
            string mcpArg,
            string password,
            out string errorMessage,
            IWin32Window owner = null)
        {
            errorMessage = null;
            string ext = Path.GetExtension(archivePath) ?? string.Empty;
            if (string.Equals(ext, ".rar", StringComparison.OrdinalIgnoreCase) ||
                string.Equals(ext, ".iso", StringComparison.OrdinalIgnoreCase))
            {
                errorMessage = $"7-Zip 不支援重新命名 {ext.ToUpperInvariant()} 壓縮檔內的檔案。";
                return 1;
            }

            if (string.IsNullOrWhiteSpace(oldInternalPath) || string.IsNullOrWhiteSpace(newInternalPath))
            {
                errorMessage = "檔名不可為空白。";
                return 1;
            }

            try
            {
                var args = new StringBuilder();
                args.Append("rn -bsp1 -mmt=on -sccUTF-8 ");
                if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
                    args.Append(mcpArg).Append(' ');
                if (!string.IsNullOrEmpty(password))
                    args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
                args.Append("-- \"").Append(archivePath).Append("\" \"").Append(oldInternalPath).Append("\" \"").Append(newInternalPath).Append('"');

                string stdErr;
                bool cancelled;
                int rc = ExtractionProgressDialog.RunSevenZipWithProgress(
                    owner,
                    "正在重新命名",
                    Path.GetFileName(archivePath),
                    info.CliPath,
                    args.ToString(),
                    Path.GetDirectoryName(archivePath) ?? string.Empty,
                    out stdErr,
                    out cancelled);

                if (rc != 0 && !cancelled)
                {
                    errorMessage = string.IsNullOrWhiteSpace(stdErr) ? $"重新命名失敗（ExitCode={rc}）。" : stdErr.Trim();
                }
                return rc;
            }
            catch (Exception ex)
            {
                errorMessage = ex.Message;
                return 1;
            }
        }

        public static string ReadArchiveComment(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string password = null)
        {
            if (info == null || !File.Exists(archivePath))
                return string.Empty;

            var args = new StringBuilder();
            args.Append("l -slt -sccUTF-8 ");
            if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
                args.Append(mcpArg).Append(' ');
            args.Append("-p\"").Append(EscapePasswordForCmd(password)).Append("\" ");
            args.Append("-- \"").Append(archivePath).Append('"');

            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = info.CliPath,
                    Arguments = args.ToString(),
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    StandardOutputEncoding = Encoding.UTF8,
                    StandardErrorEncoding = Encoding.UTF8
                };

                using (var proc = Process.Start(psi))
                {
                    if (proc == null)
                        return string.Empty;

                    var errTask = proc.StandardError.ReadToEndAsync();
                    var commentBuilder = new StringBuilder();
                    bool inCommentBlock = false;
                    bool foundComment = false;

                    string line;
                    while ((line = proc.StandardOutput.ReadLine()) != null)
                    {
                        if (line.StartsWith("----------", StringComparison.Ordinal))
                        {
                            try { if (!proc.HasExited) proc.Kill(); } catch { }
                            break;
                        }

                        if (!foundComment && line.StartsWith("Comment = ", StringComparison.Ordinal))
                        {
                            foundComment = true;
                            string firstVal = line.Substring(10);
                            if (firstVal == "{")
                            {
                                inCommentBlock = true;
                            }
                            else
                            {
                                commentBuilder.Append(firstVal);
                            }
                            continue;
                        }

                        if (inCommentBlock)
                        {
                            if (line == "}")
                            {
                                inCommentBlock = false;
                            }
                            else
                            {
                                commentBuilder.AppendLine(line);
                            }
                        }
                    }

                    if (!proc.HasExited)
                        proc.WaitForExit();
                    try { errTask.GetAwaiter().GetResult(); } catch { }
                    return commentBuilder.ToString().TrimEnd();
                }
            }
            catch
            {
                return string.Empty;
            }
        }

        public static bool IsCompoundTarArchive(string archivePath)
        {
            if (string.IsNullOrEmpty(archivePath))
                return false;
            string fileName = Path.GetFileName(archivePath);
            foreach (string ext in CompoundExtensions)
            {
                if (fileName.EndsWith(ext, StringComparison.OrdinalIgnoreCase))
                    return true;
            }
            return false;
        }

        public static List<string> GetAllVolumeFiles(string archivePath)
        {
            var result = new List<string>();
            if (string.IsNullOrEmpty(archivePath) || !File.Exists(archivePath))
                return result;

            result.Add(archivePath);
            string dir = Path.GetDirectoryName(archivePath) ?? string.Empty;
            string fileName = Path.GetFileName(archivePath);

            try
            {
                var partMatch = SplitPartRarRegex.Match(fileName);
                if (partMatch.Success)
                {
                    string baseName = partMatch.Groups["base"].Value;
                    var pat = new System.Text.RegularExpressions.Regex($@"^{System.Text.RegularExpressions.Regex.Escape(baseName)}\.part\d+\.rar$", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
                    foreach (string f in Directory.GetFiles(dir, $"{baseName}.part*.rar"))
                    {
                        if (pat.IsMatch(Path.GetFileName(f)) && !result.Contains(f, StringComparer.OrdinalIgnoreCase))
                            result.Add(f);
                    }
                    return result;
                }

                var numMatch = SplitNumericRegex.Match(fileName);
                if (numMatch.Success)
                {
                    string prefix = fileName.Substring(0, fileName.Length - 3);
                    for (int i = 1; i <= 999; i++)
                    {
                        string candidate = Path.Combine(dir, prefix + i.ToString("D3"));
                        if (!File.Exists(candidate))
                            break;
                        if (!result.Contains(candidate, StringComparer.OrdinalIgnoreCase))
                            result.Add(candidate);
                    }
                    return result;
                }

                string ext = Path.GetExtension(fileName);
                string stem = Path.GetFileNameWithoutExtension(fileName);
                if (string.Equals(ext, ".zip", StringComparison.OrdinalIgnoreCase))
                {
                    for (int i = 1; i <= 99; i++)
                    {
                        string candidate = Path.Combine(dir, $"{stem}.z{i:D2}");
                        if (!File.Exists(candidate)) break;
                        result.Add(candidate);
                    }
                }
                else if (string.Equals(ext, ".rar", StringComparison.OrdinalIgnoreCase))
                {
                    for (int i = 0; i <= 99; i++)
                    {
                        string candidate = Path.Combine(dir, $"{stem}.r{i:D2}");
                        if (!File.Exists(candidate)) break;
                        result.Add(candidate);
                    }
                }
            }
            catch
            {
            }

            return result;
        }

        public static bool ConfirmDiskSpaceAvailable(string archivePath, string targetDir, long knownUncompressedBytes, IWin32Window owner)
        {
            try
            {
                string root = Path.GetPathRoot(Path.GetFullPath(targetDir));
                if (string.IsNullOrEmpty(root))
                    return true;

                var drive = new DriveInfo(root);
                if (!drive.IsReady)
                    return true;

                long required = knownUncompressedBytes > 0
                    ? knownUncompressedBytes
                    : new FileInfo(archivePath).Length;

                if (drive.AvailableFreeSpace < required)
                {
                    DialogResult dr = MessageBox.Show(
                        owner,
                        $"目標磁碟 ({root}) 剩餘空間可能不足：\n\n" +
                        $"預估需要：{FormatBytes(required)}\n" +
                        $"目前可用：{FormatBytes(drive.AvailableFreeSpace)}\n\n" +
                        "是否仍要繼續解壓縮？",
                        "Smart7zLauncher - 空間不足警告",
                        MessageBoxButtons.YesNo,
                        MessageBoxIcon.Warning,
                        MessageBoxDefaultButton.Button2);
                    return dr == DialogResult.Yes;
                }
            }
            catch
            {
            }

            return true;
        }

        private static void OpenFolderIfConfigured(string targetDir)
        {
            try
            {
                if (!UiSettings.Load().OpenFolderAfterExtract)
                    return;

                if (Directory.Exists(targetDir))
                {
                    Process.Start(new ProcessStartInfo
                    {
                        FileName = targetDir,
                        UseShellExecute = true
                    });
                }
            }
            catch
            {
            }
        }

        public static int CompressFiles(
            SevenZipInfo info,
            CompressOptions options,
            IWin32Window owner,
            out string createdPath,
            out string errorMessage)
        {
            createdPath = null;
            errorMessage = null;

            if (info == null || options == null || options.SourcePaths == null || options.SourcePaths.Count == 0)
            {
                errorMessage = "沒有可壓縮的檔案或資料夾。";
                return 1;
            }

            if (string.IsNullOrWhiteSpace(options.OutputPath))
            {
                errorMessage = "請指定輸出壓縮檔路徑。";
                return 1;
            }

            string format = (options.Format ?? ".zip").ToLowerInvariant();
            string outPath = options.OutputPath.Trim();
            string outDir = Path.GetDirectoryName(outPath) ?? Environment.CurrentDirectory;
            if (!Directory.Exists(outDir))
            {
                try { Directory.CreateDirectory(outDir); } catch { }
            }

            var validSources = options.SourcePaths
                .Where(p => !string.IsNullOrWhiteSpace(p) && (File.Exists(p) || Directory.Exists(p)))
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .ToList();

            if (validSources.Count == 0)
            {
                errorMessage = "找不到要壓縮的來源檔案或資料夾。";
                return 1;
            }

            string listFile = Path.Combine(Path.GetTempPath(), $"Smart7zCompList_{Guid.NewGuid():N}.txt");
            File.WriteAllLines(listFile, validSources, new UTF8Encoding(false));

            string stagingDir = null;
            try
            {
                if (format == ".tar.gz" || format == ".tar.xz")
                {
                    stagingDir = Path.Combine(Path.GetTempPath(), $"Smart7zPack_{Guid.NewGuid():N}");
                    Directory.CreateDirectory(stagingDir);

                    string stem = GetArchiveBaseName(outPath);
                    string tempTar = Path.Combine(stagingDir, stem + ".tar");

                    var tarArgs = new StringBuilder();
                    tarArgs.Append("a -bsp1 -bb1 -mmt=on -sccUTF-8 -scsUTF-8 -ttar ");
                    tarArgs.Append("-i@\"").Append(listFile).Append("\" -- \"").Append(tempTar).Append('"');

                    string stdErr1;
                    bool cancelled1;
                    int rc1 = ExtractionProgressDialog.RunSevenZipWithProgress(
                        owner,
                        "正在建立 TAR 封裝 (1/2)",
                        Path.GetFileName(outPath),
                        info.CliPath,
                        tarArgs.ToString(),
                        outDir,
                        out stdErr1,
                        out cancelled1);

                    if (cancelled1)
                        return rc1;
                    if (rc1 != 0)
                    {
                        errorMessage = string.IsNullOrWhiteSpace(stdErr1) ? $"建立 TAR 失敗（ExitCode={rc1}）。" : stdErr1.Trim();
                        return rc1;
                    }

                    string outerType = format == ".tar.xz" ? "xz" : "gzip";
                    var outerArgs = new StringBuilder();
                    outerArgs.Append("a -bsp1 -bb1 -mmt=on -sccUTF-8 -t").Append(outerType).Append(' ');
                    outerArgs.Append("-mx=").Append(options.CompressionLevel).Append(' ');
                    if (!string.IsNullOrWhiteSpace(options.SplitVolumeArg))
                        outerArgs.Append(options.SplitVolumeArg.Trim()).Append(' ');
                    outerArgs.Append("-- \"").Append(outPath).Append("\" \"").Append(tempTar).Append('"');

                    string stdErr2;
                    bool cancelled2;
                    int rc2 = ExtractionProgressDialog.RunSevenZipWithProgress(
                        owner,
                        $"正在壓縮為 {format} (2/2)",
                        Path.GetFileName(outPath),
                        info.CliPath,
                        outerArgs.ToString(),
                        stagingDir,
                        out stdErr2,
                        out cancelled2);

                    if (cancelled2)
                        return rc2;
                    if (rc2 != 0)
                    {
                        errorMessage = string.IsNullOrWhiteSpace(stdErr2) ? $"壓縮失敗（ExitCode={rc2}）。" : stdErr2.Trim();
                        return rc2;
                    }

                    createdPath = ResolveCreatedArchivePath(outPath);
                    return 0;
                }
                else
                {
                    string typeArg = format == ".7z" ? "7z" : "zip";
                    var args = new StringBuilder();
                    args.Append("a -bsp1 -bb1 -mmt=on -sccUTF-8 -scsUTF-8 -t").Append(typeArg).Append(' ');
                    args.Append("-mx=").Append(options.CompressionLevel).Append(' ');
                    if (!string.IsNullOrWhiteSpace(options.SplitVolumeArg))
                        args.Append(options.SplitVolumeArg.Trim()).Append(' ');

                    if (!string.IsNullOrEmpty(options.Password))
                    {
                        args.Append("-p\"").Append(EscapePasswordForCmd(options.Password)).Append("\" ");
                        if (typeArg == "zip")
                        {
                            string mem = string.Equals(options.ZipEncryptionMethod, "ZipCrypto", StringComparison.OrdinalIgnoreCase)
                                ? "ZipCrypto"
                                : "AES256";
                            args.Append("-mem=").Append(mem).Append(' ');
                        }
                        else if (typeArg == "7z" && options.Encrypt7zFileNames)
                        {
                            args.Append("-mhe=on ");
                        }
                    }

                    args.Append("-i@\"").Append(listFile).Append("\" -- \"").Append(outPath).Append('"');

                    string stdErr;
                    bool cancelled;
                    int rc = ExtractionProgressDialog.RunSevenZipWithProgress(
                        owner,
                        "正在建立壓縮檔",
                        Path.GetFileName(outPath),
                        info.CliPath,
                        args.ToString(),
                        outDir,
                        out stdErr,
                        out cancelled);

                    if (cancelled)
                        return rc;
                    if (rc != 0)
                    {
                        errorMessage = string.IsNullOrWhiteSpace(stdErr) ? $"壓縮失敗（ExitCode={rc}）。" : stdErr.Trim();
                        return rc;
                    }

                    createdPath = ResolveCreatedArchivePath(outPath);
                    return 0;
                }
            }
            catch (Exception ex)
            {
                errorMessage = ex.Message;
                return 1;
            }
            finally
            {
                try { File.Delete(listFile); } catch { }
                if (!string.IsNullOrEmpty(stagingDir))
                {
                    try { Directory.Delete(stagingDir, true); } catch { }
                }
            }
        }

        public static string GetUniqueArchivePath(string directory, string baseName, string extension)
        {
            string cleanBase = string.IsNullOrWhiteSpace(baseName) ? "Archive" : baseName.Trim();
            string cleanExt = string.IsNullOrWhiteSpace(extension) ? ".zip" : extension;
            if (!cleanExt.StartsWith(".")) cleanExt = "." + cleanExt;

            string candidate = Path.Combine(directory, cleanBase + cleanExt);
            if (!File.Exists(candidate) && !Directory.Exists(candidate))
                return candidate;

            int index = 1;
            while (true)
            {
                candidate = Path.Combine(directory, $"{cleanBase} ({index}){cleanExt}");
                if (!File.Exists(candidate) && !Directory.Exists(candidate))
                    return candidate;
                index++;
            }
        }

        public static int QuickCompressToZip(
            SevenZipInfo info,
            IEnumerable<string> sourcePaths,
            IWin32Window owner,
            out string createdPath,
            out string errorMessage)
        {
            createdPath = null;
            errorMessage = null;

            var sources = sourcePaths?
                .Where(p => !string.IsNullOrWhiteSpace(p) && (File.Exists(p) || Directory.Exists(p)))
                .Select(p => p.TrimEnd('\\'))
                .Distinct(StringComparer.OrdinalIgnoreCase)
                .ToList();

            if (sources == null || sources.Count == 0)
            {
                errorMessage = "沒有可壓縮的檔案或資料夾。";
                return 1;
            }

            string first = sources[0];
            string parentDir = Path.GetDirectoryName(first);
            if (string.IsNullOrEmpty(parentDir))
                parentDir = Directory.Exists(first) ? first : Environment.GetFolderPath(Environment.SpecialFolder.Desktop);

            string baseName;
            if (sources.Count == 1)
            {
                baseName = Directory.Exists(first)
                    ? Path.GetFileName(first)
                    : Path.GetFileNameWithoutExtension(first);
            }
            else
            {
                baseName = Path.GetFileName(parentDir.TrimEnd('\\'));
            }

            if (string.IsNullOrWhiteSpace(baseName))
                baseName = "Archive";

            string outputPath = GetUniqueArchivePath(parentDir, baseName, ".zip");
            var options = new CompressOptions
            {
                SourcePaths = sources,
                OutputPath = outputPath,
                Format = ".zip",
                CompressionLevel = 5
            };

            return CompressFiles(info, options, owner, out createdPath, out errorMessage);
        }

        private static string ResolveCreatedArchivePath(string outPath)
        {
            if (File.Exists(outPath)) return outPath;
            if (File.Exists(outPath + ".001")) return outPath + ".001";
            return outPath;
        }

        public static string GetArchiveBaseName(string archivePath)
        {
            string fileName = Path.GetFileName(archivePath);

            // Handle split archives: foo.part01.rar -> foo, foo.7z.001 -> foo, foo.001 -> foo
            var partMatch = SplitPartRarRegex.Match(fileName);
            if (partMatch.Success && !string.IsNullOrWhiteSpace(partMatch.Groups["base"].Value))
                return partMatch.Groups["base"].Value;

            var numMatch = SplitNumericRegex.Match(fileName);
            if (numMatch.Success && !string.IsNullOrWhiteSpace(numMatch.Groups["base"].Value))
                return numMatch.Groups["base"].Value;

            foreach (string compound in CompoundExtensions)
            {
                if (fileName.EndsWith(compound, StringComparison.OrdinalIgnoreCase))
                {
                    string stem = fileName.Substring(0, fileName.Length - compound.Length);
                    if (!string.IsNullOrWhiteSpace(stem))
                        return stem;
                }
            }

            string nameWithoutExt = Path.GetFileNameWithoutExtension(fileName);
            return string.IsNullOrWhiteSpace(nameWithoutExt) ? "Extracted" : nameWithoutExt;
        }

        public static string GetUniqueDirectoryPath(string parentDir, string baseName)
        {
            string candidate = Path.Combine(parentDir, baseName);
            if (!Directory.Exists(candidate) && !File.Exists(candidate))
                return candidate;

            int index = 1;
            while (true)
            {
                candidate = Path.Combine(parentDir, $"{baseName} ({index})");
                if (!Directory.Exists(candidate) && !File.Exists(candidate))
                    return candidate;
                index++;
            }
        }

        public static string FormatOutputDirFor7z(string targetDir)
        {
            if (targetDir.EndsWith("\\", StringComparison.Ordinal))
                return targetDir + ".";
            return targetDir;
        }

        public static string FormatBytes(long bytes)
        {
            if (bytes < 0)
                return string.Empty;
            if (bytes < 1024)
                return $"{bytes} B";
            double kb = bytes / 1024.0;
            if (kb < 1024)
                return $"{kb:0.##} KB";
            double mb = kb / 1024.0;
            if (mb < 1024)
                return $"{mb:0.##} MB";
            double gb = mb / 1024.0;
            return $"{gb:0.##} GB";
        }

        private static void CleanupEmptyDirectory(bool createdNewFolder, string targetDir)
        {
            if (!createdNewFolder || string.IsNullOrEmpty(targetDir))
                return;

            try
            {
                if (Directory.Exists(targetDir) &&
                    !Directory.EnumerateFileSystemEntries(targetDir).Any())
                {
                    Directory.Delete(targetDir, false);
                }
            }
            catch
            {
            }
        }

        private static string NormalizeArchivePath(string path)
        {
            string normalized = path.Replace('/', '\\').Trim().Trim('\\');
            if (normalized == "." || normalized == "..")
                return string.Empty;
            return normalized;
        }

        private static string GetParentPath(string normalizedPath)
        {
            int idx = normalizedPath.LastIndexOf('\\');
            return idx > 0 ? normalizedPath.Substring(0, idx) : string.Empty;
        }

        private static string GetEntryName(string normalizedPath)
        {
            int idx = normalizedPath.LastIndexOf('\\');
            return idx >= 0 ? normalizedPath.Substring(idx + 1) : normalizedPath;
        }

        private static string GetValueOrEmpty(Dictionary<string, string> block, string key)
        {
            string val;
            return block.TryGetValue(key, out val) ? val : string.Empty;
        }

        private static long ParseLong(string raw)
        {
            long val;
            return long.TryParse(raw.Trim(), out val) ? val : 0;
        }

        private static string EscapePasswordForCmd(string password)
        {
            if (string.IsNullOrEmpty(password))
                return string.Empty;
            return password.Replace("\"", "\\\"");
        }
    }
}
