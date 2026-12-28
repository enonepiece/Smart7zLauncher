using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime;
using System.Windows.Forms;

namespace Smart7zLauncher
{
    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
            // Enable .NET 4.8 Multi-Core JIT background compilation for faster cold startup
            try
            {
                string profileDir = Path.Combine(
                    Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                    "Smart7zLauncher");
                Directory.CreateDirectory(profileDir);
                ProfileOptimization.SetProfileRoot(profileDir);
                ProfileOptimization.StartProfile("Startup.profile");
            }
            catch
            {
            }

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            ModernTheme.ApplyThemeMode(UiSettings.Load().ThemeMode);

            bool deleteAfter = false;
            bool viewMode = false;
            bool registerAssoc = false;
            bool unregisterAssoc = false;
            bool installWin11Menu = false;
            bool uninstallWin11Menu = false;
            bool quickZipMode = false;
            bool compressMode = false;
            var inputPaths = new List<string>();

            foreach (string rawArg in args)
            {
                if (string.IsNullOrWhiteSpace(rawArg))
                    continue;

                if (string.Equals(rawArg, "--delete-after", StringComparison.OrdinalIgnoreCase))
                {
                    deleteAfter = true;
                    continue;
                }

                if (string.Equals(rawArg, "--view", StringComparison.OrdinalIgnoreCase))
                {
                    viewMode = true;
                    continue;
                }

                if (string.Equals(rawArg, "--quick-zip", StringComparison.OrdinalIgnoreCase))
                {
                    quickZipMode = true;
                    continue;
                }

                if (string.Equals(rawArg, "--compress", StringComparison.OrdinalIgnoreCase))
                {
                    compressMode = true;
                    continue;
                }

                if (string.Equals(rawArg, "--register-assoc", StringComparison.OrdinalIgnoreCase))
                {
                    registerAssoc = true;
                    continue;
                }

                if (string.Equals(rawArg, "--unregister-assoc", StringComparison.OrdinalIgnoreCase))
                {
                    unregisterAssoc = true;
                    continue;
                }

                if (string.Equals(rawArg, "--install-win11-menu", StringComparison.OrdinalIgnoreCase))
                {
                    installWin11Menu = true;
                    continue;
                }

                if (string.Equals(rawArg, "--uninstall-win11-menu", StringComparison.OrdinalIgnoreCase))
                {
                    uninstallWin11Menu = true;
                    continue;
                }

                string path = rawArg.Trim().Trim('"');
                if (File.Exists(path) || Directory.Exists(path))
                {
                    inputPaths.Add(Path.GetFullPath(path));
                }
            }

            if (installWin11Menu)
            {
                return Win11ContextMenuRegistrar.InstallInteractive(null) ? 0 : 1;
            }

            if (uninstallWin11Menu)
            {
                return Win11ContextMenuRegistrar.UninstallInteractive(null) ? 0 : 1;
            }

            if (registerAssoc)
            {
                FileAssociationManager.RegisterAssociations(FileAssociationManager.SupportedExtensions, Application.ExecutablePath);
                return 0;
            }

            if (unregisterAssoc)
            {
                FileAssociationManager.UnregisterAll();
                return 0;
            }

            SevenZipInfo sevenZip = SevenZipService.LocateSevenZip();
            if (sevenZip == null)
            {
                SevenZipUpdateChecker.ShowMissingSevenZipDialog();
                return 1;
            }

            // Quick compress to .zip (from Win11 context menu)
            if (quickZipMode)
            {
                string created;
                string err;
                int rc = SevenZipService.QuickCompressToZip(sevenZip, inputPaths, null, out created, out err);
                if (rc != 0 && !string.IsNullOrEmpty(err))
                {
                    MessageBox.Show(err, "Smart7zLauncher - 快速壓縮失敗", MessageBoxButtons.OK, MessageBoxIcon.Error);
                }
                return rc;
            }

            // Open Create Archive dialog pre-populated with selected files/folders
            if (compressMode)
            {
                using (var dlg = new CreateArchiveDialog(sevenZip, inputPaths))
                {
                    dlg.StartPosition = FormStartPosition.CenterScreen;
                    return dlg.ShowDialog() == DialogResult.OK ? 0 : 1;
                }
            }

            var archivePaths = inputPaths.FindAll(File.Exists);

            // No arguments or explicit --view flag -> open Smart7zLauncher GUI Archive Viewer
            if (viewMode || archivePaths.Count == 0)
            {
                string initialPath = archivePaths.Count > 0 ? archivePaths[0] : null;
                Application.Run(new ArchiveViewerForm(sevenZip, initialPath));
                return 0;
            }

            // Headless fast Smart Extract workflow (default when launched with archive path(s))
            int exitCode = 0;
            for (int i = 0; i < archivePaths.Count; i++)
            {
                string archivePath = archivePaths[i];
                string mcpArg = sevenZip.SupportsMcp ? ZipEncodingDetector.DetectMcpArgument(archivePath) : null;
                string batchLabel = archivePaths.Count > 1 ? $"({i + 1}/{archivePaths.Count})" : null;
                int r = SevenZipService.SmartExtract(sevenZip, archivePath, mcpArg, deleteAfter, batchLabel: batchLabel);
                if (r != 0)
                    exitCode = r;
            }

            return exitCode;
        }
    }
}
