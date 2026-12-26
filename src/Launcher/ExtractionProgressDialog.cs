using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Smart7zLauncher
{
    /// <summary>
    /// Modern Windows 11 Fluent progress dialog replacing legacy 7zG.exe UI.
    /// Features real-time -bsp1 progress, Windows Taskbar progress (ITaskbarList3),
    /// ETA estimation, Pause/Resume (NtSuspendProcess/NtResumeProcess), and cancellation.
    /// </summary>
    public sealed class ExtractionProgressDialog : Form
    {
        private static readonly Regex ProgressRegex = new Regex(@"^\s*(\d{1,3})%(?:\s+\d+)?(?:\s+-\s+(.+))?$", RegexOptions.Compiled);

        [DllImport("ntdll.dll", PreserveSig = true)]
        private static extern int NtSuspendProcess(IntPtr processHandle);

        [DllImport("ntdll.dll", PreserveSig = true)]
        private static extern int NtResumeProcess(IntPtr processHandle);

        private enum TBPFLAG
        {
            TBPF_NOPROGRESS = 0x0,
            TBPF_INDETERMINATE = 0x1,
            TBPF_NORMAL = 0x2,
            TBPF_ERROR = 0x4,
            TBPF_PAUSED = 0x8
        }

        [ComImport]
        [Guid("EA1AFB91-9E28-4B86-90E9-9E9F8A5EEFAF")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface ITaskbarList3
        {
            [PreserveSig] void HrInit();
            [PreserveSig] void AddTab(IntPtr hwnd);
            [PreserveSig] void DeleteTab(IntPtr hwnd);
            [PreserveSig] void ActivateTab(IntPtr hwnd);
            [PreserveSig] void SetActiveAlt(IntPtr hwnd);
            [PreserveSig] void MarkFullscreenWindow(IntPtr hwnd, [MarshalAs(UnmanagedType.Bool)] bool fFullscreen);
            [PreserveSig] void SetProgressValue(IntPtr hwnd, ulong ullCompleted, ulong ullTotal);
            [PreserveSig] void SetProgressState(IntPtr hwnd, TBPFLAG tbpFlags);
        }

        [ComImport]
        [Guid("56FDF344-FD6D-11d0-958A-006097C9A090")]
        [ClassInterface(ClassInterfaceType.None)]
        private class CTaskbarList { }

        private readonly string _cliPath;
        private readonly string _arguments;
        private readonly string _workingDir;

        private readonly Label _lblTitle;
        private readonly Label _lblCurrentFile;
        private readonly ProgressBar _progressBar;
        private readonly Label _lblPercent;
        private readonly Label _lblElapsed;
        private readonly CheckBox _chkOpenFolder;
        private readonly Button _btnPause;
        private readonly Button _btnCancel;
        private readonly Timer _elapsedTimer;
        private readonly Stopwatch _stopwatch = new Stopwatch();
        private ITaskbarList3 _taskbar;

        private Process _process;
        private volatile bool _cancelRequested;
        private volatile bool _isPaused;
        private volatile int _lastPercent = -1;
        private volatile string _lastFile = string.Empty;
        private long _lastUiTick;

        public int ExitCode { get; private set; } = -1;
        public string StandardErrorOutput { get; private set; } = string.Empty;
        public bool WasCancelled => _cancelRequested;
        public bool OpenFolderAfterExtract => _chkOpenFolder != null && _chkOpenFolder.Checked;

        public ExtractionProgressDialog(
            string title,
            string archiveLabel,
            string cliPath,
            string arguments,
            string workingDir,
            bool showOpenFolderCheckbox = false)
        {
            _cliPath = cliPath;
            _arguments = arguments;
            _workingDir = workingDir;

            Text = title;
            AutoScaleMode = AutoScaleMode.Dpi;
            float dpi = ModernTheme.GetDpiScale(this);
            int S(int v) => ModernTheme.Scale(v, dpi);

            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            MinimumSize = new Size(S(500), 0);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            MaximizeBox = false;
            MinimizeBox = true;
            StartPosition = FormStartPosition.CenterScreen;
            Font = ModernTheme.CreateScaledFont(9.25f, dpi);
            BackColor = ModernTheme.Surface;
            ForeColor = ModernTheme.TextPrimary;
            Padding = ModernTheme.ScalePadding(18, 16, 18, 14, dpi);
            HandleCreated += (s, e) =>
            {
                ModernTheme.ApplyModernTitleBar(Handle);
                InitTaskbar();
            };

            try
            {
                Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? ModernTheme.CreateAppIcon();
            }
            catch
            {
                Icon = ModernTheme.CreateAppIcon();
            }

            int contentW = S(474);
            var layout = new TableLayoutPanel
            {
                Dock = DockStyle.Fill,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                ColumnCount = 1,
                RowCount = 4,
                Margin = new Padding(0),
                Padding = new Padding(0)
            };
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));

            var titleFont = ModernTheme.CreateScaledFont(10f, dpi, FontStyle.Bold);
            _lblTitle = new Label
            {
                Text = archiveLabel,
                AutoEllipsis = true,
                Width = contentW,
                Height = Math.Max(S(24), titleFont.Height + S(4)),
                Dock = DockStyle.Top,
                Font = titleFont,
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 4, dpi)
            };

            var fileFont = ModernTheme.CreateScaledFont(8.5f, dpi);
            _lblCurrentFile = new Label
            {
                Text = "正在準備...",
                AutoEllipsis = true,
                Width = contentW,
                Height = Math.Max(S(20), fileFont.Height + S(4)),
                Dock = DockStyle.Top,
                Font = fileFont,
                ForeColor = ModernTheme.TextSecondary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 10, dpi)
            };

            var barRow = new TableLayoutPanel
            {
                Dock = DockStyle.Top,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Width = contentW,
                ColumnCount = 2,
                RowCount = 1,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 14, dpi)
            };
            barRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));
            barRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));

            _progressBar = new ProgressBar
            {
                Dock = DockStyle.Fill,
                Height = S(20),
                Style = ProgressBarStyle.Marquee,
                MarqueeAnimationSpeed = 24,
                Minimum = 0,
                Maximum = 100,
                Margin = ModernTheme.ScalePadding(0, 2, 10, 2, dpi)
            };

            _lblPercent = new Label
            {
                Text = "--%",
                AutoSize = true,
                MinimumSize = new Size(S(46), 0),
                Anchor = AnchorStyles.Right,
                TextAlign = ContentAlignment.MiddleRight,
                Font = ModernTheme.CreateScaledFont(9.5f, dpi, FontStyle.Bold, "Segoe UI"),
                ForeColor = ModernTheme.Accent,
                Margin = new Padding(0)
            };

            barRow.Controls.Add(_progressBar, 0, 0);
            barRow.Controls.Add(_lblPercent, 1, 0);

            var footerRow = new TableLayoutPanel
            {
                Dock = DockStyle.Top,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Width = contentW,
                ColumnCount = 4,
                RowCount = 1,
                Margin = new Padding(0)
            };
            footerRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            footerRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));
            footerRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            footerRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));

            _lblElapsed = new Label
            {
                Text = "00:00",
                AutoSize = true,
                TextAlign = ContentAlignment.MiddleLeft,
                Anchor = AnchorStyles.Left,
                Font = ModernTheme.CreateScaledFont(8.5f, dpi, FontStyle.Regular, "Segoe UI"),
                ForeColor = ModernTheme.TextMuted,
                Margin = ModernTheme.ScalePadding(0, 0, 10, 0, dpi)
            };

            if (showOpenFolderCheckbox)
            {
                var settings = UiSettings.Load();
                _chkOpenFolder = new CheckBox
                {
                    Text = "完成後開啟資料夾",
                    AutoSize = true,
                    Checked = settings.OpenFolderAfterExtract,
                    ForeColor = ModernTheme.TextSecondary,
                    Anchor = AnchorStyles.Left,
                    Margin = new Padding(0)
                };
                _chkOpenFolder.CheckedChanged += (s, e) =>
                {
                    var current = UiSettings.Load();
                    current.OpenFolderAfterExtract = _chkOpenFolder.Checked;
                    current.Save();
                };
            }

            _btnPause = new Button
            {
                Text = "暫停",
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(68, 30, dpi),
                Padding = ModernTheme.ScalePadding(10, 2, 10, 2, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 6, 0, dpi)
            };
            _btnPause.FlatAppearance.BorderColor = ModernTheme.Border;
            _btnPause.Click += (s, e) => TogglePause();

            _btnCancel = new Button
            {
                Text = "取消",
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(68, 30, dpi),
                Padding = ModernTheme.ScalePadding(10, 2, 10, 2, dpi),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                Margin = new Padding(0)
            };
            _btnCancel.FlatAppearance.BorderColor = ModernTheme.Border;
            _btnCancel.Click += (s, e) => CancelOperation();

            footerRow.Controls.Add(_lblElapsed, 0, 0);
            if (_chkOpenFolder != null)
                footerRow.Controls.Add(_chkOpenFolder, 1, 0);
            footerRow.Controls.Add(_btnPause, 2, 0);
            footerRow.Controls.Add(_btnCancel, 3, 0);

            layout.Controls.Add(_lblTitle, 0, 0);
            layout.Controls.Add(_lblCurrentFile, 0, 1);
            layout.Controls.Add(barRow, 0, 2);
            layout.Controls.Add(footerRow, 0, 3);
            Controls.Add(layout);

            _elapsedTimer = new Timer { Interval = 500 };
            _elapsedTimer.Tick += (s, e) => UpdateElapsedAndEta();

            FormClosing += (s, e) =>
            {
                ClearTaskbarProgress();
                if (_process != null && !_process.HasExited)
                {
                    _cancelRequested = true;
                    TryResumeIfPaused();
                    TryKillProcess();
                }
            };

            Shown += async (s, e) =>
            {
                ModernTheme.ClampFormToWorkingArea(this);
                await StartProcessAsync();
            };
        }

        private void InitTaskbar()
        {
            try
            {
                _taskbar = (ITaskbarList3)new CTaskbarList();
                _taskbar.HrInit();
                _taskbar.SetProgressState(Handle, TBPFLAG.TBPF_INDETERMINATE);
            }
            catch
            {
                _taskbar = null;
            }
        }

        private void UpdateTaskbarProgress(int percent, bool paused)
        {
            if (_taskbar == null || !IsHandleCreated)
                return;

            try
            {
                if (paused)
                {
                    _taskbar.SetProgressState(Handle, TBPFLAG.TBPF_PAUSED);
                    if (percent >= 0) _taskbar.SetProgressValue(Handle, (ulong)percent, 100UL);
                }
                else if (percent >= 0)
                {
                    _taskbar.SetProgressState(Handle, TBPFLAG.TBPF_NORMAL);
                    _taskbar.SetProgressValue(Handle, (ulong)percent, 100UL);
                }
                else
                {
                    _taskbar.SetProgressState(Handle, TBPFLAG.TBPF_INDETERMINATE);
                }
            }
            catch
            {
            }
        }

        private void ClearTaskbarProgress()
        {
            try
            {
                if (_taskbar != null && IsHandleCreated)
                    _taskbar.SetProgressState(Handle, TBPFLAG.TBPF_NOPROGRESS);
            }
            catch
            {
            }
        }

        private void UpdateElapsedAndEta()
        {
            TimeSpan elapsed = _stopwatch.Elapsed;
            int pct = _lastPercent;
            if (!_isPaused && pct >= 3 && pct < 100 && elapsed.TotalSeconds >= 1.0)
            {
                double totalEstimated = elapsed.TotalSeconds / (pct / 100.0);
                TimeSpan eta = TimeSpan.FromSeconds(Math.Max(0, totalEstimated - elapsed.TotalSeconds));
                _lblElapsed.Text = $"{elapsed:mm\\:ss} • 剩餘 {eta:mm\\:ss}";
            }
            else if (_isPaused)
            {
                _lblElapsed.Text = $"{elapsed:mm\\:ss} • 已暫停";
            }
            else
            {
                _lblElapsed.Text = $"{elapsed:mm\\:ss}";
            }
        }

        private void TogglePause()
        {
            var proc = _process;
            if (proc == null || proc.HasExited)
                return;

            try
            {
                if (!_isPaused)
                {
                    if (NtSuspendProcess(proc.Handle) == 0)
                    {
                        _isPaused = true;
                        _stopwatch.Stop();
                        _btnPause.Text = "繼續";
                        UpdateTaskbarProgress(_lastPercent, paused: true);
                        UpdateElapsedAndEta();
                    }
                }
                else
                {
                    if (NtResumeProcess(proc.Handle) == 0)
                    {
                        _isPaused = false;
                        _stopwatch.Start();
                        _btnPause.Text = "暫停";
                        UpdateTaskbarProgress(_lastPercent, paused: false);
                        UpdateElapsedAndEta();
                    }
                }
            }
            catch
            {
            }
        }

        private void TryResumeIfPaused()
        {
            if (!_isPaused)
                return;

            try
            {
                var p = _process;
                if (p != null && !p.HasExited)
                    NtResumeProcess(p.Handle);
                _isPaused = false;
            }
            catch
            {
            }
        }

        private async Task StartProcessAsync()
        {
            _stopwatch.Start();
            _elapsedTimer.Start();

            try
            {
                await Task.Run(() => ExecuteProcess());
            }
            catch (Exception ex)
            {
                StandardErrorOutput = ex.Message;
                ExitCode = 1;
            }
            finally
            {
                _elapsedTimer.Stop();
                _stopwatch.Stop();
                ClearTaskbarProgress();
            }

            if (!IsDisposed && IsHandleCreated)
            {
                DialogResult = (_cancelRequested || ExitCode != 0) ? DialogResult.Cancel : DialogResult.OK;
                Close();
            }
        }

        private void ExecuteProcess()
        {
            var psi = new ProcessStartInfo
            {
                FileName = _cliPath,
                Arguments = _arguments,
                UseShellExecute = false,
                CreateNoWindow = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8,
                StandardErrorEncoding = Encoding.UTF8,
                WorkingDirectory = string.IsNullOrEmpty(_workingDir) ? Environment.CurrentDirectory : _workingDir
            };

            using (var proc = new Process { StartInfo = psi })
            {
                _process = proc;
                proc.Start();

                var stderrTask = proc.StandardError.ReadToEndAsync();
                ReadProgressStream(proc.StandardOutput);

                proc.WaitForExit();
                try { StandardErrorOutput = stderrTask.GetAwaiter().GetResult(); } catch { }
                ExitCode = proc.ExitCode;
                _process = null;
            }
        }

        private void ReadProgressStream(StreamReader reader)
        {
            var buffer = new char[512];
            var line = new StringBuilder(256);

            while (true)
            {
                int count;
                try { count = reader.Read(buffer, 0, buffer.Length); }
                catch { break; }

                if (count <= 0)
                    break;

                for (int i = 0; i < count; i++)
                {
                    char c = buffer[i];
                    if (c == '\r' || c == '\n')
                    {
                        if (line.Length > 0)
                        {
                            ParseProgressLine(line.ToString());
                            line.Clear();
                        }
                    }
                    else
                    {
                        line.Append(c);
                    }
                }
            }

            if (line.Length > 0)
                ParseProgressLine(line.ToString());
        }

        private void ParseProgressLine(string raw)
        {
            string trimmed = raw.Trim();
            if (trimmed.Length == 0)
                return;

            var match = ProgressRegex.Match(trimmed);
            if (match.Success)
            {
                int pct;
                if (int.TryParse(match.Groups[1].Value, out pct))
                    _lastPercent = Math.Max(0, Math.Min(100, pct));
                if (match.Groups[2].Success)
                    _lastFile = match.Groups[2].Value.Trim();
                PostUiUpdate(force: false);
            }
            else if (trimmed.StartsWith("- ", StringComparison.Ordinal) ||
                     trimmed.StartsWith("+ ", StringComparison.Ordinal) ||
                     trimmed.StartsWith("T ", StringComparison.Ordinal))
            {
                _lastFile = trimmed.Substring(2).Trim();
                PostUiUpdate(force: false);
            }
        }

        private void PostUiUpdate(bool force)
        {
            long now = Environment.TickCount;
            if (!force && Math.Abs(now - _lastUiTick) < 50)
                return;

            _lastUiTick = now;

            if (IsDisposed || !IsHandleCreated)
                return;

            try
            {
                BeginInvoke((Action)(() =>
                {
                    if (IsDisposed)
                        return;

                    int pct = _lastPercent;
                    if (pct >= 0)
                    {
                        if (_progressBar.Style != ProgressBarStyle.Continuous)
                            _progressBar.Style = ProgressBarStyle.Continuous;
                        _progressBar.Value = pct;
                        _lblPercent.Text = pct + "%";
                        UpdateTaskbarProgress(pct, _isPaused);
                    }

                    if (!string.IsNullOrEmpty(_lastFile))
                        _lblCurrentFile.Text = _lastFile;
                }));
            }
            catch
            {
            }
        }

        private void CancelOperation()
        {
            _cancelRequested = true;
            _btnPause.Enabled = false;
            _btnCancel.Enabled = false;
            _lblCurrentFile.Text = "正在取消...";
            TryResumeIfPaused();
            TryKillProcess();
        }

        private void TryKillProcess()
        {
            try
            {
                var p = _process;
                if (p != null && !p.HasExited)
                    p.Kill();
            }
            catch
            {
            }
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                _elapsedTimer?.Dispose();
            }
            base.Dispose(disposing);
        }

        public static int RunSevenZipWithProgress(
            IWin32Window owner,
            string title,
            string archiveLabel,
            string cliPath,
            string arguments,
            string workingDir,
            out string stdErr,
            out bool wasCancelled,
            bool showOpenFolderCheckbox = false)
        {
            using (var dlg = new ExtractionProgressDialog(title, archiveLabel, cliPath, arguments, workingDir, showOpenFolderCheckbox))
            {
                if (owner != null)
                {
                    dlg.StartPosition = FormStartPosition.CenterParent;
                    dlg.ShowDialog(owner);
                }
                else
                {
                    dlg.StartPosition = FormStartPosition.CenterScreen;
                    dlg.ShowDialog();
                }

                stdErr = dlg.StandardErrorOutput;
                wasCancelled = dlg.WasCancelled;
                return dlg.ExitCode;
            }
        }

        public static string ShowOverwritePrompt(IWin32Window owner, string conflictSummary)
        {
            using (var dlg = new Form())
            {
                float dpi = ModernTheme.GetDpiScale(dlg, owner);
                int S(int v) => ModernTheme.Scale(v, dpi);

                dlg.Text = "檔案已存在";
                dlg.AutoScaleMode = AutoScaleMode.Dpi;
                dlg.AutoSize = true;
                dlg.AutoSizeMode = AutoSizeMode.GrowAndShrink;
                dlg.MinimumSize = new Size(S(420), 0);
                dlg.FormBorderStyle = FormBorderStyle.FixedDialog;
                dlg.StartPosition = owner != null ? FormStartPosition.CenterParent : FormStartPosition.CenterScreen;
                dlg.MaximizeBox = false;
                dlg.MinimizeBox = false;
                dlg.Font = ModernTheme.CreateScaledFont(9.25f, dpi);
                dlg.BackColor = ModernTheme.Surface;
                dlg.ForeColor = ModernTheme.TextPrimary;
                dlg.Padding = ModernTheme.ScalePadding(18, dpi);
                dlg.HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(dlg.Handle);
                dlg.Shown += (s, e) => ModernTheme.ClampFormToWorkingArea(dlg);

                string chosen = null;

                var panel = new TableLayoutPanel
                {
                    ColumnCount = 1,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    Dock = DockStyle.Fill,
                    Margin = new Padding(0)
                };

                var lbl = new Label
                {
                    Text = conflictSummary,
                    AutoSize = true,
                    MaximumSize = new Size(S(420), 0),
                    ForeColor = ModernTheme.TextPrimary,
                    Margin = ModernTheme.ScalePadding(0, 0, 0, 14, dpi)
                };

                var btnRow = new FlowLayoutPanel
                {
                    FlowDirection = FlowDirection.LeftToRight,
                    AutoSize = true,
                    WrapContents = true,
                    MaximumSize = new Size(S(440), 0),
                    Margin = new Padding(0)
                };

                Func<string, string, bool, Button> makeBtn = (text, flag, primary) =>
                {
                    var b = new Button
                    {
                        Text = text,
                        AutoSize = true,
                        AutoSizeMode = AutoSizeMode.GrowAndShrink,
                        MinimumSize = ModernTheme.ScaleSize(88, 30, dpi),
                        Padding = ModernTheme.ScalePadding(10, 2, 10, 2, dpi),
                        FlatStyle = FlatStyle.Flat,
                        BackColor = primary ? ModernTheme.Accent : ModernTheme.SurfaceAlt,
                        ForeColor = primary ? Color.White : ModernTheme.TextPrimary,
                        Font = primary ? ModernTheme.CreateScaledFont(9f, dpi, FontStyle.Bold) : dlg.Font,
                        Cursor = Cursors.Hand,
                        Margin = ModernTheme.ScalePadding(0, 0, 8, 4, dpi)
                    };
                    if (primary) b.FlatAppearance.BorderSize = 0;
                    else b.FlatAppearance.BorderColor = ModernTheme.Border;
                    b.Click += (s, e) =>
                    {
                        chosen = flag;
                        dlg.DialogResult = flag == null ? DialogResult.Cancel : DialogResult.OK;
                        dlg.Close();
                    };
                    return b;
                };

                btnRow.Controls.Add(makeBtn("覆蓋全部", "-aoa", true));
                btnRow.Controls.Add(makeBtn("略過已存在", "-aos", false));
                btnRow.Controls.Add(makeBtn("自動重新命名", "-aou", false));
                btnRow.Controls.Add(makeBtn("取消", null, false));

                panel.Controls.Add(lbl);
                panel.Controls.Add(btnRow);
                dlg.Controls.Add(panel);

                if (owner != null) dlg.ShowDialog(owner);
                else dlg.ShowDialog();

                return chosen;
            }
        }

        public static string ShowFluentPasswordDialog(IWin32Window owner, string title, string prompt, string initialValue = null)
        {
            using (var dlg = new Form())
            {
                float dpi = ModernTheme.GetDpiScale(dlg, owner);
                int S(int v) => ModernTheme.Scale(v, dpi);

                dlg.Text = title;
                dlg.AutoScaleMode = AutoScaleMode.Dpi;
                dlg.AutoSize = true;
                dlg.AutoSizeMode = AutoSizeMode.GrowAndShrink;
                dlg.MinimumSize = new Size(S(380), 0);
                dlg.FormBorderStyle = FormBorderStyle.FixedDialog;
                dlg.StartPosition = owner != null ? FormStartPosition.CenterParent : FormStartPosition.CenterScreen;
                dlg.MaximizeBox = false;
                dlg.MinimizeBox = false;
                dlg.Font = ModernTheme.CreateScaledFont(9.25f, dpi);
                dlg.BackColor = ModernTheme.Surface;
                dlg.ForeColor = ModernTheme.TextPrimary;
                dlg.Padding = ModernTheme.ScalePadding(18, dpi);
                dlg.HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(dlg.Handle);
                dlg.Shown += (s, e) =>
                {
                    ModernTheme.ClampFormToWorkingArea(dlg);
                };

                var panel = new TableLayoutPanel
                {
                    ColumnCount = 1,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    Dock = DockStyle.Fill,
                    Margin = new Padding(0)
                };

                var lbl = new Label
                {
                    Text = prompt,
                    AutoSize = true,
                    MaximumSize = new Size(S(360), 0),
                    ForeColor = ModernTheme.TextSecondary,
                    Margin = ModernTheme.ScalePadding(0, 0, 0, 10, dpi)
                };

                var txt = new TextBox
                {
                    Width = S(360),
                    UseSystemPasswordChar = true,
                    BackColor = ModernTheme.SurfaceAlt,
                    ForeColor = ModernTheme.TextPrimary,
                    Text = initialValue ?? string.Empty,
                    Margin = ModernTheme.ScalePadding(0, 0, 0, 14, dpi)
                };

                var btnRow = new FlowLayoutPanel
                {
                    FlowDirection = FlowDirection.RightToLeft,
                    AutoSize = true,
                    Dock = DockStyle.Fill,
                    Margin = new Padding(0)
                };

                var btnCancel = new Button
                {
                    Text = "取消",
                    DialogResult = DialogResult.Cancel,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    MinimumSize = ModernTheme.ScaleSize(76, 30, dpi),
                    Padding = ModernTheme.ScalePadding(10, 2, 10, 2, dpi),
                    FlatStyle = FlatStyle.Flat,
                    BackColor = ModernTheme.SurfaceAlt,
                    ForeColor = ModernTheme.TextPrimary,
                    Margin = new Padding(0)
                };
                btnCancel.FlatAppearance.BorderColor = ModernTheme.Border;

                var btnOk = new Button
                {
                    Text = "確定",
                    DialogResult = DialogResult.OK,
                    AutoSize = true,
                    AutoSizeMode = AutoSizeMode.GrowAndShrink,
                    MinimumSize = ModernTheme.ScaleSize(76, 30, dpi),
                    Padding = ModernTheme.ScalePadding(10, 2, 10, 2, dpi),
                    FlatStyle = FlatStyle.Flat,
                    BackColor = ModernTheme.Accent,
                    ForeColor = Color.White,
                    Font = ModernTheme.CreateScaledFont(9f, dpi, FontStyle.Bold),
                    Margin = ModernTheme.ScalePadding(0, 0, 8, 0, dpi)
                };
                btnOk.FlatAppearance.BorderSize = 0;

                btnRow.Controls.Add(btnCancel);
                btnRow.Controls.Add(btnOk);

                panel.Controls.Add(lbl);
                panel.Controls.Add(txt);
                panel.Controls.Add(btnRow);
                dlg.Controls.Add(panel);

                dlg.AcceptButton = btnOk;
                dlg.CancelButton = btnCancel;
                dlg.Shown += (s, e) => txt.Focus();

                DialogResult dr = owner != null ? dlg.ShowDialog(owner) : dlg.ShowDialog();
                return dr == DialogResult.OK ? txt.Text : null;
            }
        }
    }
}
