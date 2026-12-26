using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows.Forms;
using Microsoft.Win32;

namespace Smart7zLauncher
{
    public static class FileAssociationManager
    {
        public const string ProgId = "Smart7zLauncher.Archive";
        private const string AppKeyName = "Smart7zLauncher";
        private const string CapabilitiesSubKey = @"Software\Smart7zLauncher\Capabilities";
        private const string RegisteredAppsSubKey = @"Software\RegisteredApplications";
        private const string ClassesSubKey = @"Software\Classes";
        private const string AppExeSubKey = @"Software\Classes\Applications\Smart7zLauncher.exe";

        public static readonly string[] SupportedExtensions =
        {
            ".zip", ".7z", ".rar", ".tar", ".gz", ".xz", ".bz2", ".iso", ".001"
        };

        private static readonly Dictionary<string, string> FormatFriendlyNames = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            { ".zip", "ZIP 壓縮檔 (Smart7z)" },
            { ".7z",  "7Z 壓縮檔 (Smart7z)" },
            { ".rar", "RAR 壓縮檔 (Smart7z)" },
            { ".tar", "TAR 封存檔 (Smart7z)" },
            { ".gz",  "GZ 壓縮檔 (Smart7z)" },
            { ".xz",  "XZ 壓縮檔 (Smart7z)" },
            { ".bz2", "BZ2 壓縮檔 (Smart7z)" },
            { ".iso", "ISO 光碟映像檔 (Smart7z)" },
            { ".001", "分卷壓縮檔 (Smart7z)" }
        };

        private static string IconsDirectory =>
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Smart7zLauncher", "Icons");

        public static string GetProgIdForExtension(string ext)
        {
            string clean = (ext ?? string.Empty).Trim().TrimStart('.').ToLowerInvariant();
            if (string.IsNullOrEmpty(clean))
                return ProgId;
            return $"{ProgId}.{clean}";
        }

        private static string ExtractFormatIcon(string ext)
        {
            string clean = (ext ?? string.Empty).Trim().TrimStart('.').ToLowerInvariant();
            if (string.IsNullOrEmpty(clean))
                return null;

            string resourceName = $"Smart7zLauncher.Assets.Icons.{clean}.ico";
            var asm = Assembly.GetExecutingAssembly();
            using (var stream = asm.GetManifestResourceStream(resourceName))
            {
                if (stream == null)
                    return null;

                string dir = IconsDirectory;
                Directory.CreateDirectory(dir);
                string targetPath = Path.Combine(dir, $"{clean}.ico");

                using (var fs = new FileStream(targetPath, FileMode.Create, FileAccess.Write, FileShare.Read))
                {
                    stream.CopyTo(fs);
                }

                return targetPath;
            }
        }

        private static void RegisterProgIdEntry(string progId, string friendlyName, string iconSpec, string exePath)
        {
            using (var progKey = Registry.CurrentUser.CreateSubKey($@"{ClassesSubKey}\{progId}"))
            {
                progKey.SetValue(string.Empty, friendlyName);
                using (var iconKey = progKey.CreateSubKey("DefaultIcon"))
                    iconKey.SetValue(string.Empty, iconSpec);

                using (var openKey = progKey.CreateSubKey(@"shell\open"))
                {
                    openKey.SetValue(string.Empty, "以 Smart7zLauncher 檢視");
                    openKey.SetValue("Icon", $"\"{exePath}\",0");
                    using (var cmdKey = openKey.CreateSubKey("command"))
                        cmdKey.SetValue(string.Empty, $"\"{exePath}\" --view \"%1\"");
                }

                using (var extractKey = progKey.CreateSubKey(@"shell\smart_extract"))
                {
                    extractKey.SetValue(string.Empty, "智慧解壓縮 (Smart7z)");
                    extractKey.SetValue("Icon", $"\"{exePath}\",0");
                    using (var cmdKey = extractKey.CreateSubKey("command"))
                        cmdKey.SetValue(string.Empty, $"\"{exePath}\" \"%1\"");
                }
            }
        }

        private const int SHCNE_ASSOCCHANGED = 0x08000000;
        private const uint SHCNF_IDLIST = 0x0000;

        [DllImport("shell32.dll")]
        private static extern void SHChangeNotify(int wEventId, uint uFlags, IntPtr dwItem1, IntPtr dwItem2);

        public static void RegisterAssociations(IEnumerable<string> extensions, string exePath)
        {
            if (string.IsNullOrWhiteSpace(exePath))
                throw new ArgumentException("exePath is required.", nameof(exePath));

            var selected = new HashSet<string>(
                (extensions ?? Enumerable.Empty<string>())
                    .Where(e => !string.IsNullOrWhiteSpace(e))
                    .Select(e => e.StartsWith(".") ? e.ToLowerInvariant() : "." + e.ToLowerInvariant()),
                StringComparer.OrdinalIgnoreCase);

            // 1. Keep legacy fallback ProgID registered (in case existing UserChoice points to it)
            RegisterProgIdEntry(ProgId, "Smart7zLauncher 壓縮檔", $"\"{exePath}\",0", exePath);

            // 1b. Extract per-format icons and register per-extension ProgIDs
            var extProgIds = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (string ext in selected)
            {
                string extProgId = GetProgIdForExtension(ext);
                extProgIds[ext] = extProgId;

                string iconPath = null;
                try
                {
                    iconPath = ExtractFormatIcon(ext);
                }
                catch
                {
                }

                string iconSpec = !string.IsNullOrEmpty(iconPath)
                    ? $"\"{iconPath}\",0"
                    : $"\"{exePath}\",0";

                string friendlyName;
                if (!FormatFriendlyNames.TryGetValue(ext, out friendlyName))
                    friendlyName = $"{ext.TrimStart('.').ToUpperInvariant()} 壓縮檔 (Smart7z)";

                RegisterProgIdEntry(extProgId, friendlyName, iconSpec, exePath);
            }

            // 2. Register Applications\Smart7zLauncher.exe
            using (var appKey = Registry.CurrentUser.CreateSubKey(AppExeSubKey))
            {
                appKey.SetValue("FriendlyAppName", "Smart7zLauncher");
                using (var iconKey = appKey.CreateSubKey("DefaultIcon"))
                    iconKey.SetValue(string.Empty, $"\"{exePath}\",0");
                using (var cmdKey = appKey.CreateSubKey(@"shell\open\command"))
                    cmdKey.SetValue(string.Empty, $"\"{exePath}\" --view \"%1\"");

                Registry.CurrentUser.DeleteSubKeyTree($@"{AppExeSubKey}\SupportedTypes", throwOnMissingSubKey: false);
                using (var typesKey = appKey.CreateSubKey("SupportedTypes"))
                {
                    foreach (string ext in selected)
                    {
                        typesKey.SetValue(ext, string.Empty);
                    }
                }
            }

            // 3. Register Capabilities & RegisteredApplications (for Windows 11 Default Apps settings)
            Registry.CurrentUser.DeleteSubKeyTree($@"{CapabilitiesSubKey}\FileAssociations", throwOnMissingSubKey: false);
            using (var capKey = Registry.CurrentUser.CreateSubKey(CapabilitiesSubKey))
            {
                capKey.SetValue("ApplicationName", "Smart7zLauncher");
                capKey.SetValue("ApplicationDescription", "Windows 11 智慧解壓縮與壓縮檔內容檢視工具");
                using (var faKey = capKey.CreateSubKey("FileAssociations"))
                {
                    foreach (string ext in selected)
                    {
                        faKey.SetValue(ext, extProgIds[ext]);
                    }
                }
            }

            using (var regAppsKey = Registry.CurrentUser.CreateSubKey(RegisteredAppsSubKey))
            {
                regAppsKey.SetValue(AppKeyName, CapabilitiesSubKey);
            }

            // 4. Register/Unregister per-extension OpenWithProgids and Default ProgID
            foreach (string ext in SupportedExtensions)
            {
                string extProgId = GetProgIdForExtension(ext);
                if (selected.Contains(ext))
                {
                    using (var extKey = Registry.CurrentUser.CreateSubKey($@"{ClassesSubKey}\{ext}"))
                    {
                        extKey.SetValue(string.Empty, extProgId);
                        using (var owpKey = extKey.CreateSubKey("OpenWithProgids"))
                        {
                            owpKey.SetValue(extProgId, string.Empty, RegistryValueKind.String);
                            owpKey.DeleteValue(ProgId, throwOnMissingValue: false);
                        }
                    }
                }
                else
                {
                    CleanupExtensionKey(ext);
                    Registry.CurrentUser.DeleteSubKeyTree($@"{ClassesSubKey}\{extProgId}", throwOnMissingSubKey: false);
                }
            }

            NotifyShellAssocChanged();
        }

        public static void UnregisterAll()
        {
            foreach (string ext in SupportedExtensions)
            {
                CleanupExtensionKey(ext);
                Registry.CurrentUser.DeleteSubKeyTree($@"{ClassesSubKey}\{GetProgIdForExtension(ext)}", throwOnMissingSubKey: false);
            }

            Registry.CurrentUser.DeleteSubKeyTree($@"{ClassesSubKey}\{ProgId}", throwOnMissingSubKey: false);
            Registry.CurrentUser.DeleteSubKeyTree(AppExeSubKey, throwOnMissingSubKey: false);
            Registry.CurrentUser.DeleteSubKeyTree(@"Software\Smart7zLauncher", throwOnMissingSubKey: false);

            using (var regAppsKey = Registry.CurrentUser.OpenSubKey(RegisteredAppsSubKey, writable: true))
            {
                regAppsKey?.DeleteValue(AppKeyName, throwOnMissingValue: false);
            }

            try
            {
                string dir = IconsDirectory;
                if (Directory.Exists(dir))
                    Directory.Delete(dir, recursive: true);
            }
            catch
            {
            }

            NotifyShellAssocChanged();
        }

        public static HashSet<string> GetRegisteredExtensions()
        {
            var result = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            using (var faKey = Registry.CurrentUser.OpenSubKey($@"{CapabilitiesSubKey}\FileAssociations", writable: false))
            {
                if (faKey != null)
                {
                    foreach (string name in faKey.GetValueNames())
                    {
                        var val = faKey.GetValue(name) as string;
                        if (string.Equals(val, ProgId, StringComparison.OrdinalIgnoreCase) ||
                            string.Equals(val, GetProgIdForExtension(name), StringComparison.OrdinalIgnoreCase))
                        {
                            result.Add(name.ToLowerInvariant());
                        }
                    }
                }
            }

            foreach (string ext in SupportedExtensions)
            {
                string extProgId = GetProgIdForExtension(ext);
                using (var owpKey = Registry.CurrentUser.OpenSubKey($@"{ClassesSubKey}\{ext}\OpenWithProgids", writable: false))
                {
                    if (owpKey != null && owpKey.GetValueNames().Any(n =>
                        string.Equals(n, ProgId, StringComparison.OrdinalIgnoreCase) ||
                        string.Equals(n, extProgId, StringComparison.OrdinalIgnoreCase)))
                    {
                        result.Add(ext);
                    }
                }
            }

            return result;
        }

        public static void OpenWindowsDefaultAppsSettings()
        {
            try
            {
                Process.Start(new ProcessStartInfo
                {
                    FileName = $"ms-settings:defaultapps?registeredAppUser={AppKeyName}",
                    UseShellExecute = true
                });
            }
            catch
            {
                try
                {
                    Process.Start(new ProcessStartInfo
                    {
                        FileName = "ms-settings:defaultapps",
                        UseShellExecute = true
                    });
                }
                catch
                {
                }
            }
        }

        private static void CleanupExtensionKey(string ext)
        {
            try
            {
                string extProgId = GetProgIdForExtension(ext);
                using (var extKey = Registry.CurrentUser.OpenSubKey($@"{ClassesSubKey}\{ext}", writable: true))
                {
                    if (extKey == null)
                        return;

                    var currentDefault = extKey.GetValue(string.Empty) as string;
                    if (string.Equals(currentDefault, ProgId, StringComparison.OrdinalIgnoreCase) ||
                        string.Equals(currentDefault, extProgId, StringComparison.OrdinalIgnoreCase))
                    {
                        extKey.DeleteValue(string.Empty, throwOnMissingValue: false);
                    }

                    using (var owpKey = extKey.OpenSubKey("OpenWithProgids", writable: true))
                    {
                        owpKey?.DeleteValue(ProgId, throwOnMissingValue: false);
                        owpKey?.DeleteValue(extProgId, throwOnMissingValue: false);
                    }
                }
            }
            catch
            {
            }
        }

        private static void NotifyShellAssocChanged()
        {
            try
            {
                SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, IntPtr.Zero, IntPtr.Zero);
            }
            catch
            {
            }
        }
    }

    public sealed class FileAssociationDialog : Form
    {
        private readonly CheckedListBox _clbExtensions;
        private readonly Label _lblStatus;
        private readonly Label _lblWin11Status;

        public FileAssociationDialog()
        {
            float dpi = ModernTheme.GetDpiScale(this);
            int S(int v) => ModernTheme.Scale(v, dpi);
            int contentW = S(454);

            Text = "檔案關聯與 Win11 右鍵選單";
            AutoScaleMode = AutoScaleMode.Dpi;
            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            MinimumSize = new Size(S(490), 0);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            StartPosition = FormStartPosition.CenterParent;
            MaximizeBox = false;
            MinimizeBox = false;
            Font = ModernTheme.CreateScaledFont(9.25f, dpi);
            BackColor = ModernTheme.Surface;
            ForeColor = ModernTheme.TextPrimary;
            Padding = ModernTheme.ScalePadding(18, dpi);
            HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(Handle);
            Shown += (s, e) => ModernTheme.ClampFormToWorkingArea(this);

            try
            {
                Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
            }
            catch
            {
                Icon = ModernTheme.CreateAppIcon();
            }

            var root = new TableLayoutPanel
            {
                Dock = DockStyle.Fill,
                ColumnCount = 1,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Margin = new Padding(0),
                Padding = new Padding(0)
            };
            root.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));

            var lblHeader = new Label
            {
                Text = "選擇要註冊給 Smart7zLauncher 開啟的壓縮檔副檔名（免管理員權限）：",
                AutoSize = true,
                MaximumSize = new Size(contentW, 0),
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 6, dpi)
            };

            var linkRow = new FlowLayoutPanel
            {
                FlowDirection = FlowDirection.LeftToRight,
                AutoSize = true,
                WrapContents = false,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 4, dpi)
            };
            var linkSelectAll = new LinkLabel { Text = "全選", AutoSize = true, LinkColor = ModernTheme.Accent, Margin = ModernTheme.ScalePadding(0, 0, 12, 0, dpi) };
            var linkClearAll = new LinkLabel { Text = "全不選", AutoSize = true, LinkColor = ModernTheme.Accent, Margin = new Padding(0) };
            linkRow.Controls.AddRange(new Control[] { linkSelectAll, linkClearAll });

            _clbExtensions = new CheckedListBox
            {
                Width = contentW,
                Height = S(148),
                CheckOnClick = true,
                BorderStyle = BorderStyle.FixedSingle,
                BackColor = ModernTheme.SidebarBg,
                ForeColor = ModernTheme.TextPrimary,
                Font = ModernTheme.CreateScaledFont(9.75f, dpi, FontStyle.Regular, "Segoe UI"),
                Margin = ModernTheme.ScalePadding(0, 0, 0, 10, dpi)
            };

            var existing = FileAssociationManager.GetRegisteredExtensions();
            bool hasExisting = existing.Count > 0;
            foreach (string ext in FileAssociationManager.SupportedExtensions)
            {
                bool isChecked = hasExisting ? existing.Contains(ext) : true;
                _clbExtensions.Items.Add(ext, isChecked);
            }

            linkSelectAll.LinkClicked += (s, e) =>
            {
                for (int i = 0; i < _clbExtensions.Items.Count; i++)
                    _clbExtensions.SetItemChecked(i, true);
            };
            linkClearAll.LinkClicked += (s, e) =>
            {
                for (int i = 0; i < _clbExtensions.Items.Count; i++)
                    _clbExtensions.SetItemChecked(i, false);
            };

            var notePanel = new Panel
            {
                Width = contentW,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                BackColor = ModernTheme.AccentSoft,
                Padding = ModernTheme.ScalePadding(12, 8, 12, 8, dpi),
                Margin = ModernTheme.ScalePadding(0, 0, 0, 8, dpi)
            };
            var lblNote = new Label
            {
                AutoSize = true,
                MaximumSize = new Size(S(430), 0),
                Text = "Windows 11 提醒：套用後若雙擊 .zip 仍由檔案總管開啟，請點下方「Windows 預設應用程式」指定 Smart7zLauncher。",
                ForeColor = ModernTheme.TextSecondary,
                Font = ModernTheme.CreateScaledFont(8.5f, dpi)
            };
            notePanel.Controls.Add(lblNote);

            _lblStatus = new Label
            {
                AutoSize = true,
                MaximumSize = new Size(contentW, 0),
                ForeColor = ModernTheme.Accent,
                Font = ModernTheme.CreateScaledFont(8.5f, dpi),
                Margin = ModernTheme.ScalePadding(0, 0, 0, 8, dpi)
            };

            var actionRow = new FlowLayoutPanel
            {
                FlowDirection = FlowDirection.LeftToRight,
                AutoSize = true,
                WrapContents = true,
                MaximumSize = new Size(S(460), 0),
                Margin = ModernTheme.ScalePadding(0, 0, 0, 6, dpi)
            };

            var btnApply = new Button
            {
                Text = "套用並註冊",
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(100, 32, dpi),
                Padding = ModernTheme.ScalePadding(12, 3, 12, 3, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.Accent,
                ForeColor = Color.White,
                Font = ModernTheme.CreateScaledFont(9f, dpi, FontStyle.Bold),
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 8, 4, dpi)
            };
            btnApply.FlatAppearance.BorderSize = 0;
            btnApply.Click += (s, e) => ApplyAssociations();

            var btnWinSettings = new Button
            {
                Text = "Windows 預設應用程式",
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(140, 32, dpi),
                Padding = ModernTheme.ScalePadding(10, 3, 10, 3, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 8, 4, dpi)
            };
            btnWinSettings.FlatAppearance.BorderColor = ModernTheme.Border;
            btnWinSettings.Click += (s, e) => FileAssociationManager.OpenWindowsDefaultAppsSettings();

            var btnClose = new Button
            {
                Text = "關閉",
                DialogResult = DialogResult.Cancel,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(74, 32, dpi),
                Padding = ModernTheme.ScalePadding(10, 3, 10, 3, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 4, dpi)
            };
            btnClose.FlatAppearance.BorderColor = ModernTheme.Border;
            actionRow.Controls.AddRange(new Control[] { btnApply, btnWinSettings, btnClose });

            var linkRemove = new LinkLabel
            {
                Text = "移除所有副檔名關聯",
                AutoSize = true,
                LinkColor = Color.FromArgb(190, 50, 50),
                Margin = ModernTheme.ScalePadding(0, 0, 0, 12, dpi)
            };
            linkRemove.LinkClicked += (s, e) => RemoveAssociations();

            // --- Windows 11 Top-Level Native Context Menu Section ---
            var win11Panel = new TableLayoutPanel
            {
                ColumnCount = 1,
                Width = contentW,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                BackColor = ModernTheme.SidebarBg,
                Padding = ModernTheme.ScalePadding(12, 10, 12, 10, dpi),
                Margin = new Padding(0)
            };
            win11Panel.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawRectangle(pen, 0, 0, win11Panel.Width - 1, win11Panel.Height - 1);
            };

            var lblWin11Title = new Label
            {
                Text = "Windows 11 原生右鍵選單 (Sparse Package)",
                AutoSize = true,
                Font = ModernTheme.CreateScaledFont(9f, dpi, FontStyle.Bold),
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 4, dpi)
            };

            _lblWin11Status = new Label
            {
                Text = GetWin11MenuStatusText(),
                AutoSize = true,
                MaximumSize = new Size(S(426), 0),
                Font = ModernTheme.CreateScaledFont(8.25f, dpi),
                ForeColor = Win11ContextMenuRegistrar.IsRegistered() ? Color.FromArgb(22, 130, 68) : ModernTheme.TextSecondary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 8, dpi)
            };

            var win11Btns = new FlowLayoutPanel
            {
                FlowDirection = FlowDirection.LeftToRight,
                AutoSize = true,
                WrapContents = true,
                MaximumSize = new Size(S(430), 0),
                Margin = new Padding(0)
            };

            var btnInstallWin11 = new Button
            {
                Text = "安裝 Win11 右鍵選單",
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(140, 30, dpi),
                Padding = ModernTheme.ScalePadding(10, 2, 10, 2, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.Accent,
                Font = ModernTheme.CreateScaledFont(8.5f, dpi, FontStyle.Bold),
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 12, 2, dpi)
            };
            btnInstallWin11.FlatAppearance.BorderColor = ModernTheme.Accent;
            btnInstallWin11.Click += (s, e) =>
            {
                Win11ContextMenuRegistrar.InstallInteractive(this);
                RefreshWin11Status();
            };

            var linkUninstallWin11 = new LinkLabel
            {
                Text = "移除右鍵選單",
                AutoSize = true,
                LinkColor = Color.FromArgb(190, 50, 50),
                Margin = ModernTheme.ScalePadding(0, 7, 12, 2, dpi)
            };
            linkUninstallWin11.LinkClicked += (s, e) =>
            {
                Win11ContextMenuRegistrar.UninstallInteractive(this);
                RefreshWin11Status();
            };

            var linkCtxSettings = new LinkLabel
            {
                Text = "開啟右鍵設定",
                AutoSize = true,
                LinkColor = ModernTheme.Accent,
                Margin = ModernTheme.ScalePadding(0, 7, 0, 2, dpi)
            };
            linkCtxSettings.LinkClicked += (s, e) =>
            {
                try { Process.Start(new ProcessStartInfo { FileName = "ms-settings:personalization", UseShellExecute = true }); } catch { }
            };

            win11Btns.Controls.AddRange(new Control[] { btnInstallWin11, linkUninstallWin11, linkCtxSettings });
            win11Panel.Controls.Add(lblWin11Title);
            win11Panel.Controls.Add(_lblWin11Status);
            win11Panel.Controls.Add(win11Btns);

            root.Controls.Add(lblHeader);
            root.Controls.Add(linkRow);
            root.Controls.Add(_clbExtensions);
            root.Controls.Add(notePanel);
            root.Controls.Add(_lblStatus);
            root.Controls.Add(actionRow);
            root.Controls.Add(linkRemove);
            root.Controls.Add(win11Panel);

            Controls.Add(root);
            CancelButton = btnClose;
        }

        private void RefreshWin11Status()
        {
            bool registered = Win11ContextMenuRegistrar.IsRegistered();
            _lblWin11Status.Text = GetWin11MenuStatusText();
            _lblWin11Status.ForeColor = registered ? Color.FromArgb(22, 130, 68) : ModernTheme.TextSecondary;
        }

        private static string GetWin11MenuStatusText()
        {
            return Win11ContextMenuRegistrar.IsRegistered()
                ? "狀態：已註冊（若在 App extensions 子選單內，可在 Win11 設定切換至第一層）"
                : "狀態：尚未註冊（點擊下方按鈕將自動提權並註冊）";
        }

        private void ApplyAssociations()
        {
            var selected = new List<string>();
            foreach (var item in _clbExtensions.CheckedItems)
            {
                selected.Add(item.ToString());
            }

            try
            {
                FileAssociationManager.RegisterAssociations(selected, Application.ExecutablePath);
                _lblStatus.ForeColor = Color.FromArgb(22, 130, 68);
                _lblStatus.Text = selected.Count > 0
                    ? $"已註冊 {selected.Count} 個副檔名並重新整理系統圖示。"
                    : "已清除未勾選的副檔名關聯。";
            }
            catch (Exception ex)
            {
                _lblStatus.ForeColor = Color.FromArgb(190, 50, 50);
                _lblStatus.Text = "註冊失敗：" + ex.Message;
            }
        }

        private void RemoveAssociations()
        {
            try
            {
                FileAssociationManager.UnregisterAll();
                for (int i = 0; i < _clbExtensions.Items.Count; i++)
                    _clbExtensions.SetItemChecked(i, false);
                _lblStatus.ForeColor = ModernTheme.TextSecondary;
                _lblStatus.Text = "已移除所有 Smart7zLauncher 副檔名關聯。";
            }
            catch (Exception ex)
            {
                _lblStatus.ForeColor = Color.FromArgb(190, 50, 50);
                _lblStatus.Text = "移除失敗：" + ex.Message;
            }
        }
    }
}
