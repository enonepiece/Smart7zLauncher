using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Windows.Forms;
using Microsoft.Win32;

namespace Smart7zLauncher
{
    /// <summary>
    /// Stores common archive passwords encrypted with Windows DPAPI (CurrentUser scope)
    /// and automatically tries them when opening/extracting encrypted archives.
    /// </summary>
    public static class PasswordManager
    {
        private const string RegistryPath = @"Software\Smart7zLauncher\Security";
        private const string ValueName = "SavedPasswords";

        public static List<string> LoadPasswords()
        {
            var result = new List<string>();
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(RegistryPath, writable: false))
                {
                    if (key == null)
                        return result;

                    var multi = key.GetValue(ValueName) as string[];
                    if (multi == null)
                        return result;

                    foreach (string b64 in multi)
                    {
                        if (string.IsNullOrEmpty(b64))
                            continue;
                        try
                        {
                            byte[] cipher = Convert.FromBase64String(b64);
                            byte[] plain = ProtectedData.Unprotect(cipher, null, DataProtectionScope.CurrentUser);
                            string pwd = Encoding.UTF8.GetString(plain);
                            if (!string.IsNullOrEmpty(pwd) && !result.Contains(pwd))
                                result.Add(pwd);
                        }
                        catch
                        {
                        }
                    }
                }
            }
            catch
            {
            }
            return result;
        }

        public static void SavePasswords(IEnumerable<string> passwords)
        {
            var encrypted = new List<string>();
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (string pwd in passwords ?? Enumerable.Empty<string>())
            {
                if (string.IsNullOrEmpty(pwd) || !seen.Add(pwd))
                    continue;
                byte[] plain = Encoding.UTF8.GetBytes(pwd);
                byte[] cipher = ProtectedData.Protect(plain, null, DataProtectionScope.CurrentUser);
                encrypted.Add(Convert.ToBase64String(cipher));
            }

            using (var key = Registry.CurrentUser.CreateSubKey(RegistryPath))
            {
                key.SetValue(ValueName, encrypted.ToArray(), RegistryValueKind.MultiString);
            }
        }

        public static void ClearAll()
        {
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(RegistryPath, writable: true))
                {
                    key?.DeleteValue(ValueName, throwOnMissingValue: false);
                }
            }
            catch
            {
            }
        }

        /// <summary>
        /// Tries all saved DPAPI passwords against the archive (or a specific encrypted entry).
        /// Returns the first working password, or null if none match.
        /// </summary>
        public static string TryFindWorkingPassword(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string sampleEntryPath = null)
        {
            if (info == null || !File.Exists(archivePath))
                return null;

            var passwords = LoadPasswords();
            if (passwords.Count == 0)
                return null;

            foreach (string pwd in passwords)
            {
                if (TestPassword(info, archivePath, mcpArg, pwd, sampleEntryPath))
                    return pwd;
            }

            return null;
        }

        private static bool TestPassword(
            SevenZipInfo info,
            string archivePath,
            string mcpArg,
            string password,
            string sampleEntryPath)
        {
            string escapedPwd = (password ?? string.Empty).Replace("\"", "\\\"");
            var args = new StringBuilder();

            if (!string.IsNullOrEmpty(sampleEntryPath))
            {
                args.Append("t -mmt=on -sccUTF-8 ");
                if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
                    args.Append(mcpArg).Append(' ');
                args.Append("-p\"").Append(escapedPwd).Append("\" -- \"").Append(archivePath).Append("\" \"").Append(sampleEntryPath).Append('"');
            }
            else
            {
                args.Append("l -slt -ba -sccUTF-8 ");
                if (info.SupportsMcp && !string.IsNullOrEmpty(mcpArg))
                    args.Append(mcpArg).Append(' ');
                args.Append("-p\"").Append(escapedPwd).Append("\" -- \"").Append(archivePath).Append('"');
            }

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
    }

    public sealed class PasswordManagerDialog : Form
    {
        private readonly List<string> _passwords;
        private readonly ListBox _lstPasswords;
        private readonly TextBox _txtNew;
        private readonly float _dpiScale;
        private bool _showPlain;

        public PasswordManagerDialog()
        {
            _passwords = PasswordManager.LoadPasswords();
            _dpiScale = ModernTheme.GetDpiScale(this);
            int S(int v) => ModernTheme.Scale(v, _dpiScale);
            int contentW = S(404);

            Text = "常用密碼管理";
            AutoScaleMode = AutoScaleMode.Dpi;
            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            MinimumSize = new Size(S(440), 0);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            StartPosition = FormStartPosition.CenterParent;
            MaximizeBox = false;
            MinimizeBox = false;
            Font = ModernTheme.CreateScaledFont(9.25f, _dpiScale);
            BackColor = ModernTheme.Surface;
            ForeColor = ModernTheme.TextPrimary;
            Padding = ModernTheme.ScalePadding(18, _dpiScale);
            HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(Handle);
            Shown += (s, e) => ModernTheme.ClampFormToWorkingArea(this);

            var root = new TableLayoutPanel
            {
                ColumnCount = 1,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Dock = DockStyle.Fill,
                Margin = new Padding(0)
            };

            root.Controls.Add(new Label
            {
                Text = "開啟或解壓加密檔時，會自動依序嘗試下列密碼（以 Windows DPAPI 加密儲存於本機）：",
                AutoSize = true,
                MaximumSize = new Size(contentW, 0),
                ForeColor = ModernTheme.TextSecondary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 8, _dpiScale)
            });

            _lstPasswords = new ListBox
            {
                Width = contentW,
                Height = S(140),
                BorderStyle = BorderStyle.FixedSingle,
                BackColor = ModernTheme.SidebarBg,
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 8, _dpiScale)
            };
            RefreshList();
            root.Controls.Add(_lstPasswords);

            var addRow = new TableLayoutPanel
            {
                ColumnCount = 2,
                Width = contentW,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 8, _dpiScale)
            };
            addRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));
            addRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));

            _txtNew = new TextBox
            {
                Dock = DockStyle.Fill,
                UseSystemPasswordChar = true,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 2, 6, 0, _dpiScale)
            };

            var btnAdd = MakeBtn("新增", primary: false);
            btnAdd.Click += (s, e) => AddCurrentPassword();
            addRow.Controls.Add(_txtNew, 0, 0);
            addRow.Controls.Add(btnAdd, 1, 0);
            root.Controls.Add(addRow);

            var actionRow = new FlowLayoutPanel
            {
                FlowDirection = FlowDirection.LeftToRight,
                AutoSize = true,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 12, _dpiScale)
            };
            var btnShow = MakeBtn("顯示密碼", false);
            btnShow.Click += (s, e) =>
            {
                _showPlain = !_showPlain;
                _txtNew.UseSystemPasswordChar = !_showPlain;
                btnShow.Text = _showPlain ? "隱藏密碼" : "顯示密碼";
                RefreshList();
            };
            var btnRemove = MakeBtn("移除選取", false);
            btnRemove.Click += (s, e) =>
            {
                int idx = _lstPasswords.SelectedIndex;
                if (idx >= 0 && idx < _passwords.Count)
                {
                    _passwords.RemoveAt(idx);
                    RefreshList();
                }
            };
            actionRow.Controls.AddRange(new Control[] { btnShow, btnRemove });
            root.Controls.Add(actionRow);

            var footer = new FlowLayoutPanel
            {
                FlowDirection = FlowDirection.RightToLeft,
                AutoSize = true,
                Dock = DockStyle.Fill,
                Margin = new Padding(0)
            };
            var btnCancel = MakeBtn("取消", false);
            btnCancel.DialogResult = DialogResult.Cancel;
            var btnSave = MakeBtn("儲存", true);
            btnSave.Click += (s, e) =>
            {
                PasswordManager.SavePasswords(_passwords);
                DialogResult = DialogResult.OK;
                Close();
            };
            footer.Controls.Add(btnCancel);
            footer.Controls.Add(btnSave);
            root.Controls.Add(footer);

            Controls.Add(root);
            CancelButton = btnCancel;
        }

        private Button MakeBtn(string text, bool primary)
        {
            var b = new Button
            {
                Text = text,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(76, 28, _dpiScale),
                Padding = ModernTheme.ScalePadding(10, 2, 10, 2, _dpiScale),
                FlatStyle = FlatStyle.Flat,
                BackColor = primary ? ModernTheme.Accent : ModernTheme.SurfaceAlt,
                ForeColor = primary ? Color.White : ModernTheme.TextPrimary,
                Font = primary ? ModernTheme.CreateScaledFont(9f, _dpiScale, FontStyle.Bold) : Font,
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 6, 0, _dpiScale)
            };
            if (primary) b.FlatAppearance.BorderSize = 0;
            else b.FlatAppearance.BorderColor = ModernTheme.Border;
            return b;
        }

        private void AddCurrentPassword()
        {
            string pwd = _txtNew.Text;
            if (string.IsNullOrEmpty(pwd))
                return;
            if (!_passwords.Contains(pwd))
                _passwords.Add(pwd);
            _txtNew.Text = string.Empty;
            RefreshList();
        }

        private void RefreshList()
        {
            _lstPasswords.Items.Clear();
            foreach (string pwd in _passwords)
            {
                _lstPasswords.Items.Add(_showPlain ? pwd : new string('●', Math.Min(16, pwd.Length)));
            }
        }
    }
}
