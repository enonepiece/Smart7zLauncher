using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Net;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Smart7zLauncher
{
    public static class SevenZipUpdateChecker
    {
        public const string OfficialDownloadUrl = "https://www.7-zip.org/download.html";

        private static readonly Regex PrimaryVersionRegex = new Regex(
            @"Download\s+7-Zip\s+(?<major>\d+)\.(?<minor>\d+)(?<rest>[^\r\n<]*)",
            RegexOptions.IgnoreCase | RegexOptions.Compiled);

        private static readonly Regex FallbackVersionRegex = new Regex(
            @"7-Zip\s+(?<major>\d+)\.(?<minor>\d+)\s*\(\d{4}-\d{2}-\d{2}\)(?<rest>[^\r\n<]*)",
            RegexOptions.IgnoreCase | RegexOptions.Compiled);

        public static void OpenOfficialDownloadPage()
        {
            try
            {
                Process.Start(new ProcessStartInfo(OfficialDownloadUrl)
                {
                    UseShellExecute = true
                });
            }
            catch
            {
                MessageBox.Show(
                    $"無法自動開啟瀏覽器，請手動前往以下網址下載 7-Zip：\n{OfficialDownloadUrl}",
                    "Smart7zLauncher",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Information);
            }
        }

        public static Version GetInstalledVersion(string cliPath)
        {
            if (string.IsNullOrWhiteSpace(cliPath) || !File.Exists(cliPath))
                return null;

            try
            {
                FileVersionInfo ver = FileVersionInfo.GetVersionInfo(cliPath);
                if (ver.FileMajorPart <= 0 && ver.FileMinorPart <= 0)
                    return null;

                var settings = UiSettings.Load();
                if (ver.FileMajorPart > 0 && settings.CachedSevenZipMajor != ver.FileMajorPart)
                {
                    settings.CachedSevenZipMajor = ver.FileMajorPart;
                    settings.Save();
                }

                return new Version(ver.FileMajorPart, ver.FileMinorPart);
            }
            catch
            {
                return null;
            }
        }

        public static string FormatVersion(Version version)
        {
            if (version == null)
                return string.Empty;

            return $"{version.Major}.{version.Minor:D2}";
        }

        public static Version ParseLatestStableVersionFromHtml(string html)
        {
            if (string.IsNullOrEmpty(html))
                return null;

            Version parsed = TryParseStable(PrimaryVersionRegex, html);
            if (parsed != null)
                return parsed;

            return TryParseStable(FallbackVersionRegex, html);
        }

        private static Version TryParseStable(Regex regex, string html)
        {
            foreach (Match m in regex.Matches(html))
            {
                string rest = m.Groups["rest"].Value ?? string.Empty;
                if (rest.IndexOf("alpha", StringComparison.OrdinalIgnoreCase) >= 0 ||
                    rest.IndexOf("beta", StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    continue;
                }

                int major;
                int minor;
                if (int.TryParse(m.Groups["major"].Value, out major) &&
                    int.TryParse(m.Groups["minor"].Value, out minor))
                {
                    return new Version(major, minor);
                }
            }

            return null;
        }

        public static Version FetchLatestOfficialVersion(int timeoutMs = 5000)
        {
            try
            {
                ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
                var request = (HttpWebRequest)WebRequest.Create(OfficialDownloadUrl);
                request.Method = "GET";
                request.Timeout = timeoutMs;
                request.ReadWriteTimeout = timeoutMs;
                request.UserAgent = "Smart7zLauncher/1.0";
                request.AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate;

                using (var response = (HttpWebResponse)request.GetResponse())
                using (var stream = response.GetResponseStream())
                {
                    if (stream == null)
                        return null;

                    using (var reader = new StreamReader(stream, Encoding.UTF8))
                    {
                        string html = reader.ReadToEnd();
                        return ParseLatestStableVersionFromHtml(html);
                    }
                }
            }
            catch
            {
                return null;
            }
        }

        public static Task CheckForUpdateAsync(Form owner, string cliPath, bool isManual)
        {
            return Task.Run(() =>
            {
                var settings = UiSettings.Load();
                string today = DateTime.Today.ToString("yyyy-MM-dd");

                if (!isManual && string.Equals(settings.LastSevenZipUpdateCheckDate, today, StringComparison.Ordinal))
                    return;

                Version installed = GetInstalledVersion(cliPath);
                if (installed == null)
                {
                    if (isManual)
                    {
                        RunOnUi(owner, () =>
                            MessageBox.Show(
                                owner,
                                "無法讀取本機 7-Zip 版本資訊，請確認 7-Zip 是否安裝完整。",
                                "Smart7zLauncher - 檢查 7-Zip 更新",
                                MessageBoxButtons.OK,
                                MessageBoxIcon.Warning));
                    }
                    return;
                }

                Version latest = FetchLatestOfficialVersion(5000);
                if (latest == null)
                {
                    if (isManual)
                    {
                        RunOnUi(owner, () =>
                            MessageBox.Show(
                                owner,
                                "無法連線至 7-Zip 官方網站確認版本，請檢查網路連線或稍後再試。",
                                "Smart7zLauncher - 檢查 7-Zip 更新",
                                MessageBoxButtons.OK,
                                MessageBoxIcon.Information));
                    }
                    return;
                }

                // Persist successful check date
                settings.LastSevenZipUpdateCheckDate = today;
                settings.Save();

                string installedDisplay = FormatVersion(installed);
                string latestDisplay = FormatVersion(latest);

                if (latest > installed)
                {
                    if (!isManual && string.Equals(settings.IgnoredSevenZipVersion, latestDisplay, StringComparison.OrdinalIgnoreCase))
                        return;

                    bool belowMcp = installed.Major < 21;
                    RunOnUi(owner, () => ShowUpdateAvailableDialog(owner, installedDisplay, latestDisplay, belowMcp));
                }
                else if (isManual)
                {
                    RunOnUi(owner, () =>
                        MessageBox.Show(
                            owner,
                            $"目前已安裝最新版本的 7-Zip（{installedDisplay}），無需更新。",
                            "Smart7zLauncher - 檢查 7-Zip 更新",
                            MessageBoxButtons.OK,
                            MessageBoxIcon.Information));
                }
            });
        }

        private static void RunOnUi(Form owner, Action action)
        {
            if (owner == null || action == null)
                return;

            try
            {
                if (owner.IsDisposed || !owner.IsHandleCreated)
                    return;

                owner.BeginInvoke(new Action(() =>
                {
                    try
                    {
                        if (!owner.IsDisposed)
                            action();
                    }
                    catch
                    {
                    }
                }));
            }
            catch (ObjectDisposedException)
            {
            }
            catch (InvalidOperationException)
            {
            }
        }

        public static void ShowMissingSevenZipDialog()
        {
            using (var form = CreateFluentDialogForm("Smart7zLauncher - 尚未安裝 7-Zip"))
            {
                float dpi = ModernTheme.GetDpiScale(form);
                int S(int v) => ModernTheme.Scale(v, dpi);
                int contentW = S(452);

                var root = new TableLayoutPanel
                {
                    ColumnCount = 1,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    Dock = DockStyle.Fill,
                    Margin = new Padding(0),
                    Padding = new Padding(0)
                };

                var bodyPanel = new TableLayoutPanel
                {
                    ColumnCount = 1,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    Dock = DockStyle.Fill,
                    Padding = ModernTheme.ScalePadding(24, 20, 24, 18, dpi),
                    Margin = new Padding(0)
                };

                var lblTitle = new Label
                {
                    Text = "找不到已安裝的 7-Zip",
                    Font = new Font("Microsoft JhengHei UI", 12f, FontStyle.Bold),
                    ForeColor = ModernTheme.TextPrimary,
                    AutoSize = true,
                    MaximumSize = new Size(contentW, 0),
                    Margin = ModernTheme.ScalePadding(0, 0, 0, 10, dpi)
                };

                var lblBody = new Label
                {
                    Text =
                        "Smart7zLauncher 需要呼叫本機安裝的 7-Zip（7z.exe）才能進行解壓縮、壓縮與預覽。\n\n" +
                        "本專案不包含 7-Zip 執行檔。建議前往官方網站下載並安裝最新版本（21.00 以上以支援舊版 ZIP 編碼自動修正 -mcp）。",
                    Font = new Font("Microsoft JhengHei UI", 9.5f, FontStyle.Regular),
                    ForeColor = ModernTheme.TextSecondary,
                    AutoSize = true,
                    MaximumSize = new Size(contentW, 0),
                    Margin = new Padding(0)
                };

                bodyPanel.Controls.Add(lblTitle);
                bodyPanel.Controls.Add(lblBody);

                var footer = CreateFooterFlowPanel(dpi);

                var btnClose = CreateSecondaryButton("關閉", dpi);
                btnClose.Click += (s, e) => form.Close();

                var btnDownload = CreatePrimaryButton("前往 7-Zip 官網下載", dpi);
                btnDownload.Click += (s, e) =>
                {
                    OpenOfficialDownloadPage();
                    form.Close();
                };

                footer.Controls.Add(btnClose);
                footer.Controls.Add(btnDownload);

                root.Controls.Add(bodyPanel);
                root.Controls.Add(footer);
                form.Controls.Add(root);
                form.MinimumSize = new Size(S(460), 0);
                form.AcceptButton = btnDownload;
                form.CancelButton = btnClose;

                form.ShowDialog();
            }
        }

        public static void ShowUpdateAvailableDialog(IWin32Window owner, string installedDisplay, string latestDisplay, bool belowMcpVersion)
        {
            string bodyText =
                $"偵測到官方新版 7-Zip {latestDisplay}（目前本機版本：{installedDisplay}）。\n" +
                "建議更新至最新版本，以獲得安全性修補與最佳相容性。";

            if (belowMcpVersion)
            {
                bodyText += "\n\n提示：目前版本低於 21.00，更新後將自動啟用舊版 ZIP 編碼自動修正（-mcp）。";
            }

            using (var form = CreateFluentDialogForm("7-Zip 有新版本可供更新"))
            {
                float dpi = ModernTheme.GetDpiScale(form);
                int S(int v) => ModernTheme.Scale(v, dpi);
                int contentW = S(452);

                form.StartPosition = owner != null ? FormStartPosition.CenterParent : FormStartPosition.CenterScreen;

                var root = new TableLayoutPanel
                {
                    ColumnCount = 1,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    Dock = DockStyle.Fill,
                    Margin = new Padding(0),
                    Padding = new Padding(0)
                };

                var bodyPanel = new TableLayoutPanel
                {
                    ColumnCount = 1,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    Dock = DockStyle.Fill,
                    Padding = ModernTheme.ScalePadding(24, 20, 24, 18, dpi),
                    Margin = new Padding(0)
                };

                var lblTitle = new Label
                {
                    Text = $"發現 7-Zip 新版本 {latestDisplay}",
                    Font = new Font("Microsoft JhengHei UI", 12f, FontStyle.Bold),
                    ForeColor = ModernTheme.TextPrimary,
                    AutoSize = true,
                    MaximumSize = new Size(contentW, 0),
                    Margin = ModernTheme.ScalePadding(0, 0, 0, 10, dpi)
                };

                var lblBody = new Label
                {
                    Text = bodyText,
                    Font = new Font("Microsoft JhengHei UI", 9.5f, FontStyle.Regular),
                    ForeColor = ModernTheme.TextSecondary,
                    AutoSize = true,
                    MaximumSize = new Size(contentW, 0),
                    Margin = new Padding(0)
                };

                bodyPanel.Controls.Add(lblTitle);
                bodyPanel.Controls.Add(lblBody);

                var footer = CreateFooterFlowPanel(dpi);

                var btnLater = CreateSecondaryButton("稍後提醒", dpi);
                btnLater.Click += (s, e) => form.Close();

                var btnIgnore = CreateSecondaryButton("略過此版本", dpi);
                btnIgnore.Click += (s, e) =>
                {
                    var s2 = UiSettings.Load();
                    s2.IgnoredSevenZipVersion = latestDisplay;
                    s2.Save();
                    form.Close();
                };

                var btnDownload = CreatePrimaryButton("前往官網下載", dpi);
                btnDownload.Click += (s, e) =>
                {
                    OpenOfficialDownloadPage();
                    form.Close();
                };

                footer.Controls.Add(btnLater);
                footer.Controls.Add(btnIgnore);
                footer.Controls.Add(btnDownload);

                root.Controls.Add(bodyPanel);
                root.Controls.Add(footer);
                form.Controls.Add(root);
                form.MinimumSize = new Size(S(460), 0);
                form.AcceptButton = btnDownload;
                form.CancelButton = btnLater;

                if (owner != null)
                    form.ShowDialog(owner);
                else
                    form.ShowDialog();
            }
        }

        private static Form CreateFluentDialogForm(string title)
        {
            var form = new Form
            {
                Text = title,
                AutoScaleMode = AutoScaleMode.Dpi,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                FormBorderStyle = FormBorderStyle.FixedDialog,
                MaximizeBox = false,
                MinimizeBox = false,
                ShowInTaskbar = true,
                StartPosition = FormStartPosition.CenterScreen,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.TextPrimary,
                Font = new Font("Microsoft JhengHei UI", 9.25f, FontStyle.Regular)
            };

            try
            {
                form.Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? ModernTheme.CreateAppIcon();
            }
            catch
            {
                form.Icon = ModernTheme.CreateAppIcon();
            }

            form.HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(form.Handle);
            form.Shown += (s, e) => ModernTheme.ClampFormToWorkingArea(form);
            return form;
        }

        private static FlowLayoutPanel CreateFooterFlowPanel(float dpi)
        {
            var panel = new FlowLayoutPanel
            {
                Dock = DockStyle.Fill,
                FlowDirection = FlowDirection.RightToLeft,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                WrapContents = true,
                BackColor = ModernTheme.SurfaceAlt,
                Padding = ModernTheme.ScalePadding(20, 12, 20, 12, dpi),
                Margin = new Padding(0)
            };
            panel.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawLine(pen, 0, 0, panel.Width, 0);
            };
            return panel;
        }

        private static Button CreatePrimaryButton(string text, float dpi)
        {
            var btn = new Button
            {
                Text = text,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(104, 34, dpi),
                Padding = ModernTheme.ScalePadding(14, 4, 14, 4, dpi),
                Margin = ModernTheme.ScalePadding(8, 0, 0, 0, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.Accent,
                ForeColor = Color.White,
                Font = new Font("Microsoft JhengHei UI", 9.25f, FontStyle.Bold),
                Cursor = Cursors.Hand
            };
            btn.FlatAppearance.BorderSize = 0;
            btn.FlatAppearance.MouseOverBackColor = ModernTheme.AccentHover;
            return btn;
        }

        private static Button CreateSecondaryButton(string text, float dpi)
        {
            var btn = new Button
            {
                Text = text,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(84, 34, dpi),
                Padding = ModernTheme.ScalePadding(12, 4, 12, 4, dpi),
                Margin = ModernTheme.ScalePadding(8, 0, 0, 0, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand
            };
            btn.FlatAppearance.BorderColor = ModernTheme.Border;
            btn.FlatAppearance.BorderSize = 1;
            btn.FlatAppearance.MouseOverBackColor = ModernTheme.AccentSoft;
            return btn;
        }
    }
}
