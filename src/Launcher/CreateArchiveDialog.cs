using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Windows.Forms;

namespace Smart7zLauncher
{
    public sealed class CreateArchiveDialog : Form
    {
        private readonly SevenZipInfo _sevenZip;
        private readonly UiSettings _settings;
        private readonly float _dpiScale;

        private int S(int px96) => ModernTheme.Scale(px96, _dpiScale);

        private readonly ListBox _lstSources;
        private readonly TextBox _txtOutput;
        private readonly ComboBox _cmbFormat;
        private readonly ComboBox _cmbLevel;
        private readonly ComboBox _cmbVolume;

        private readonly TextBox _txtPassword;
        private readonly Button _btnTogglePwd;
        private readonly Label _lblConfirm;
        private readonly TextBox _txtConfirm;
        private readonly Label _lblZipEnc;
        private readonly ComboBox _cmbZipEnc;
        private readonly CheckBox _chkEncryptNames;
        private readonly Label _lblTarNotice;
        private readonly CheckBox _chkSeparateArchives;
        private readonly CheckBox _chkDeleteAfter;

        private bool _showPassword;

        public string CreatedArchivePath { get; private set; }

        public CreateArchiveDialog(SevenZipInfo sevenZip, IEnumerable<string> initialSources = null)
        {
            _sevenZip = sevenZip;
            _settings = UiSettings.Load();
            _dpiScale = ModernTheme.GetDpiScale(this);

            Text = "建立壓縮檔";
            AutoScaleMode = AutoScaleMode.Dpi;
            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            MinimumSize = new Size(S(540), 0);
            FormBorderStyle = FormBorderStyle.FixedDialog;
            StartPosition = FormStartPosition.CenterParent;
            MaximizeBox = false;
            MinimizeBox = false;
            AllowDrop = true;
            Font = ModernTheme.CreateScaledFont(9.25f, _dpiScale);
            BackColor = ModernTheme.Surface;
            ForeColor = ModernTheme.TextPrimary;
            Padding = ModernTheme.ScalePadding(18, _dpiScale);
            HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(Handle);
            Shown += (s, e) => ModernTheme.ClampFormToWorkingArea(this);

            try
            {
                Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? ModernTheme.CreateAppIcon();
            }
            catch
            {
                Icon = ModernTheme.CreateAppIcon();
            }

            DragEnter += (s, e) =>
            {
                if (e.Data.GetDataPresent(DataFormats.FileDrop))
                    e.Effect = DragDropEffects.Copy;
            };
            DragDrop += (s, e) =>
            {
                var files = e.Data.GetData(DataFormats.FileDrop) as string[];
                if (files != null) AddSources(files);
            };

            var root = new TableLayoutPanel
            {
                ColumnCount = 1,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Dock = DockStyle.Fill,
                Margin = new Padding(0)
            };

            int contentW = S(500);

            // Source list
            root.Controls.Add(new Label
            {
                Text = "要壓縮的檔案或資料夾（支援拖曳加入）：",
                AutoSize = true,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 4, _dpiScale)
            });

            _lstSources = new ListBox
            {
                Width = contentW,
                Height = S(112),
                SelectionMode = SelectionMode.MultiExtended,
                BorderStyle = BorderStyle.FixedSingle,
                BackColor = ModernTheme.SidebarBg,
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 6, _dpiScale)
            };
            root.Controls.Add(_lstSources);

            var srcBtnRow = new FlowLayoutPanel
            {
                FlowDirection = FlowDirection.LeftToRight,
                AutoSize = true,
                WrapContents = true,
                MaximumSize = new Size(contentW, 0),
                Margin = ModernTheme.ScalePadding(0, 0, 0, 10, _dpiScale)
            };
            var btnAddFiles = MakeSecondaryButton("加入檔案...");
            btnAddFiles.Click += (s, e) =>
            {
                using (var ofd = new OpenFileDialog { Multiselect = true, Title = "選擇要壓縮的檔案" })
                {
                    if (ofd.ShowDialog(this) == DialogResult.OK) AddSources(ofd.FileNames);
                }
            };
            var btnAddFolder = MakeSecondaryButton("加入資料夾...");
            btnAddFolder.Click += (s, e) =>
            {
                using (var fbd = new FolderBrowserDialog { Description = "選擇要壓縮的資料夾" })
                {
                    if (fbd.ShowDialog(this) == DialogResult.OK) AddSources(new[] { fbd.SelectedPath });
                }
            };
            var btnRemove = MakeSecondaryButton("移除選取");
            btnRemove.Click += (s, e) =>
            {
                var toRemove = _lstSources.SelectedItems.Cast<object>().ToList();
                foreach (var item in toRemove) _lstSources.Items.Remove(item);
            };
            srcBtnRow.Controls.AddRange(new Control[] { btnAddFiles, btnAddFolder, btnRemove });
            root.Controls.Add(srcBtnRow);

            // Output path
            root.Controls.Add(new Label { Text = "輸出壓縮檔路徑：", AutoSize = true, Margin = ModernTheme.ScalePadding(0, 0, 0, 4, _dpiScale) });
            var outRow = new TableLayoutPanel
            {
                ColumnCount = 2,
                Width = contentW,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 10, _dpiScale)
            };
            outRow.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));
            outRow.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));

            _txtOutput = new TextBox { Dock = DockStyle.Fill, BackColor = ModernTheme.SurfaceAlt, ForeColor = ModernTheme.TextPrimary, Margin = ModernTheme.ScalePadding(0, 2, 6, 0, _dpiScale) };
            var btnBrowse = MakeSecondaryButton("瀏覽...");
            btnBrowse.Click += (s, e) =>
            {
                using (var sfd = new SaveFileDialog())
                {
                    string fmt = _cmbFormat.SelectedItem?.ToString() ?? ".zip";
                    sfd.Filter = $"壓縮檔 (*{fmt})|*{fmt}|所有檔案|*.*";
                    if (!string.IsNullOrWhiteSpace(_txtOutput.Text))
                        sfd.FileName = Path.GetFileName(_txtOutput.Text);
                    if (sfd.ShowDialog(this) == DialogResult.OK)
                        _txtOutput.Text = sfd.FileName;
                }
            };
            outRow.Controls.Add(_txtOutput, 0, 0);
            outRow.Controls.Add(btnBrowse, 1, 0);
            root.Controls.Add(outRow);

            // Format / Level / Volume grid
            var grid = new TableLayoutPanel
            {
                ColumnCount = 4,
                Width = contentW,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 10, _dpiScale)
            };
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50f));
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            grid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50f));

            _cmbFormat = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Dock = DockStyle.Fill, Margin = ModernTheme.ScalePadding(4, 2, 12, 6, _dpiScale) };
            _cmbFormat.Items.AddRange(new object[] { ".zip", ".7z", ".tar.gz", ".tar.xz" });

            _cmbLevel = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Dock = DockStyle.Fill, Margin = ModernTheme.ScalePadding(4, 2, 0, 6, _dpiScale) };
            _cmbLevel.Items.AddRange(new object[] { "儲存 (最快)", "快速", "標準", "極致壓縮" });

            _cmbVolume = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Dock = DockStyle.Fill, Margin = ModernTheme.ScalePadding(4, 2, 12, 2, _dpiScale) };
            _cmbVolume.Items.AddRange(new object[] { "不分卷", "10 MB", "100 MB", "700 MB (CD)", "4092 MB (FAT32)" });

            grid.Controls.Add(new Label { Text = "格式：", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 0);
            grid.Controls.Add(_cmbFormat, 1, 0);
            grid.Controls.Add(new Label { Text = "等級：", AutoSize = true, Anchor = AnchorStyles.Left }, 2, 0);
            grid.Controls.Add(_cmbLevel, 3, 0);
            grid.Controls.Add(new Label { Text = "分卷：", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 1);
            grid.Controls.Add(_cmbVolume, 1, 1);
            root.Controls.Add(grid);

            // Encryption card
            var encPanel = new TableLayoutPanel
            {
                ColumnCount = 1,
                Width = contentW,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                BackColor = ModernTheme.SidebarBg,
                Padding = ModernTheme.ScalePadding(12, 10, 12, 10, _dpiScale),
                Margin = ModernTheme.ScalePadding(0, 0, 0, 12, _dpiScale)
            };
            encPanel.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawRectangle(pen, 0, 0, encPanel.Width - 1, encPanel.Height - 1);
            };

            encPanel.Controls.Add(new Label
            {
                Text = "加密與密碼（選填）",
                AutoSize = true,
                Font = ModernTheme.CreateScaledFont(9f, _dpiScale, FontStyle.Bold),
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 6, _dpiScale)
            });

            var pwdGrid = new TableLayoutPanel
            {
                ColumnCount = 3,
                Width = S(472),
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Margin = new Padding(0)
            };
            pwdGrid.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            pwdGrid.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));
            pwdGrid.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));

            _txtPassword = new TextBox { UseSystemPasswordChar = true, Dock = DockStyle.Fill, Margin = ModernTheme.ScalePadding(4, 2, 6, 6, _dpiScale) };
            _btnTogglePwd = MakeSecondaryButton("顯示");
            _btnTogglePwd.MinimumSize = ModernTheme.ScaleSize(56, 26, _dpiScale);
            _btnTogglePwd.Margin = ModernTheme.ScalePadding(0, 1, 0, 6, _dpiScale);
            _btnTogglePwd.Click += (s, e) =>
            {
                _showPassword = !_showPassword;
                _txtPassword.UseSystemPasswordChar = !_showPassword;
                _btnTogglePwd.Text = _showPassword ? "隱藏" : "顯示";
                _lblConfirm.Visible = !_showPassword;
                _txtConfirm.Visible = !_showPassword;
            };

            _lblConfirm = new Label { Text = "確認密碼：", AutoSize = true, Anchor = AnchorStyles.Left, Margin = ModernTheme.ScalePadding(0, 0, 0, 6, _dpiScale) };
            _txtConfirm = new TextBox { UseSystemPasswordChar = true, Dock = DockStyle.Fill, Margin = ModernTheme.ScalePadding(4, 2, 6, 6, _dpiScale) };

            _lblZipEnc = new Label { Text = "加密方式：", AutoSize = true, Anchor = AnchorStyles.Left, Margin = ModernTheme.ScalePadding(0, 0, 0, 4, _dpiScale) };
            _cmbZipEnc = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Dock = DockStyle.Fill, Margin = ModernTheme.ScalePadding(4, 2, 6, 4, _dpiScale) };
            _cmbZipEnc.Items.AddRange(new object[] { "AES-256 (推薦)", "ZipCrypto (相容舊系統)" });

            pwdGrid.Controls.Add(new Label { Text = "輸入密碼：", AutoSize = true, Anchor = AnchorStyles.Left, Margin = ModernTheme.ScalePadding(0, 0, 0, 6, _dpiScale) }, 0, 0);
            pwdGrid.Controls.Add(_txtPassword, 1, 0);
            pwdGrid.Controls.Add(_btnTogglePwd, 2, 0);
            pwdGrid.Controls.Add(_lblConfirm, 0, 1);
            pwdGrid.Controls.Add(_txtConfirm, 1, 1);
            pwdGrid.Controls.Add(_lblZipEnc, 0, 2);
            pwdGrid.Controls.Add(_cmbZipEnc, 1, 2);
            encPanel.Controls.Add(pwdGrid);

            _chkEncryptNames = new CheckBox
            {
                Text = "加密檔案名稱 (-mhe=on，隱藏壓縮檔內部檔名清單)",
                AutoSize = true,
                Margin = ModernTheme.ScalePadding(0, 4, 0, 2, _dpiScale)
            };
            encPanel.Controls.Add(_chkEncryptNames);

            _lblTarNotice = new Label
            {
                Text = "tar.gz / tar.xz 格式不支援密碼加密，如需密碼請改選 .zip 或 .7z",
                AutoSize = true,
                MaximumSize = new Size(S(468), 0),
                ForeColor = ModernTheme.WarningText,
                BackColor = ModernTheme.WarningBg,
                Padding = ModernTheme.ScalePadding(8, 4, 8, 4, _dpiScale),
                Margin = ModernTheme.ScalePadding(0, 6, 0, 0, _dpiScale),
                Visible = false
            };
            encPanel.Controls.Add(_lblTarNotice);
            root.Controls.Add(encPanel);

            // Batch & post-compression options
            _chkSeparateArchives = new CheckBox
            {
                Text = "每個項目各自壓縮成獨立壓縮檔",
                AutoSize = true,
                Enabled = false,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 4, _dpiScale)
            };
            _chkDeleteAfter = new CheckBox
            {
                Text = "壓縮完成後將原檔移至資源回收筒",
                AutoSize = true,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 10, _dpiScale)
            };
            root.Controls.Add(_chkSeparateArchives);
            root.Controls.Add(_chkDeleteAfter);

            // Footer buttons
            var footerRow = new FlowLayoutPanel
            {
                FlowDirection = FlowDirection.RightToLeft,
                AutoSize = true,
                Dock = DockStyle.Fill,
                Margin = new Padding(0)
            };

            var btnCancel = MakeSecondaryButton("取消");
            btnCancel.MinimumSize = ModernTheme.ScaleSize(78, 32, _dpiScale);
            btnCancel.DialogResult = DialogResult.Cancel;

            var btnCreate = new Button
            {
                Text = "開始壓縮",
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(98, 32, _dpiScale),
                Padding = ModernTheme.ScalePadding(14, 3, 14, 3, _dpiScale),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.Accent,
                ForeColor = Color.White,
                Font = ModernTheme.CreateScaledFont(9f, _dpiScale, FontStyle.Bold),
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 8, 0, _dpiScale)
            };
            btnCreate.FlatAppearance.BorderSize = 0;
            btnCreate.Click += (s, e) => ExecuteCreate();

            footerRow.Controls.Add(btnCancel);
            footerRow.Controls.Add(btnCreate);
            root.Controls.Add(footerRow);
            Controls.Add(root);
            CancelButton = btnCancel;

            // Load remembered preferences
            int fmtIdx = _cmbFormat.Items.IndexOf(_settings.LastCompressFormat);
            _cmbFormat.SelectedIndex = fmtIdx >= 0 ? fmtIdx : 0;
            _cmbLevel.SelectedIndex = Math.Max(0, Math.Min(3, _settings.LastCompressLevel));
            _cmbZipEnc.SelectedIndex = string.Equals(_settings.LastZipEncryption, "ZipCrypto", StringComparison.OrdinalIgnoreCase) ? 1 : 0;
            _chkEncryptNames.Checked = _settings.LastEncrypt7zNames;
            _cmbVolume.SelectedIndex = Math.Max(0, Math.Min(4, _settings.LastSplitVolumeIndex));

            _cmbFormat.SelectedIndexChanged += (s, e) =>
            {
                string fmt = _cmbFormat.SelectedItem?.ToString() ?? ".zip";
                UpdateOutputExtension(fmt);
                UpdateEncryptionControlsState(fmt);
            };
            UpdateEncryptionControlsState(_cmbFormat.SelectedItem?.ToString() ?? ".zip");

            if (initialSources != null)
                AddSources(initialSources);
        }

        private void UpdateEncryptionControlsState(string format)
        {
            bool isZip = string.Equals(format, ".zip", StringComparison.OrdinalIgnoreCase);
            bool is7z = string.Equals(format, ".7z", StringComparison.OrdinalIgnoreCase);
            bool supportsPwd = isZip || is7z;

            _txtPassword.Enabled = supportsPwd;
            _btnTogglePwd.Enabled = supportsPwd;
            _txtConfirm.Enabled = supportsPwd;
            _lblConfirm.Enabled = supportsPwd;

            _lblZipEnc.Visible = isZip;
            _cmbZipEnc.Visible = isZip;
            _cmbZipEnc.Enabled = isZip;

            _chkEncryptNames.Visible = is7z;
            _chkEncryptNames.Enabled = is7z;

            _lblTarNotice.Visible = !supportsPwd;
        }

        private Button MakeSecondaryButton(string text)
        {
            var b = new Button
            {
                Text = text,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(76, 28, _dpiScale),
                Padding = ModernTheme.ScalePadding(8, 2, 8, 2, _dpiScale),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 0, 6, 0, _dpiScale)
            };
            b.FlatAppearance.BorderColor = ModernTheme.Border;
            return b;
        }

        private void AddSources(IEnumerable<string> paths)
        {
            foreach (string p in paths)
            {
                if (string.IsNullOrWhiteSpace(p)) continue;
                if (!File.Exists(p) && !Directory.Exists(p)) continue;
                if (!_lstSources.Items.Cast<string>().Any(x => string.Equals(x, p, StringComparison.OrdinalIgnoreCase)))
                {
                    _lstSources.Items.Add(p);
                }
            }

            _chkSeparateArchives.Enabled = _lstSources.Items.Count >= 2;
            if (_lstSources.Items.Count < 2)
                _chkSeparateArchives.Checked = false;

            if (string.IsNullOrWhiteSpace(_txtOutput.Text) && _lstSources.Items.Count > 0)
            {
                string first = _lstSources.Items[0].ToString().TrimEnd('\\');
                string dir = Path.GetDirectoryName(first) ?? Environment.GetFolderPath(Environment.SpecialFolder.Desktop);
                string stem = _lstSources.Items.Count == 1
                    ? (Directory.Exists(first) ? Path.GetFileName(first) : Path.GetFileNameWithoutExtension(first))
                    : Path.GetFileName(dir.TrimEnd('\\'));
                if (string.IsNullOrWhiteSpace(stem)) stem = "Archive";
                string fmt = _cmbFormat.SelectedItem?.ToString() ?? ".zip";
                _txtOutput.Text = SevenZipService.GetUniqueArchivePath(dir, stem, fmt);
            }
        }

        private void UpdateOutputExtension(string newExt)
        {
            if (string.IsNullOrWhiteSpace(_txtOutput.Text))
                return;

            string dir = Path.GetDirectoryName(_txtOutput.Text) ?? string.Empty;
            string stem = SevenZipService.GetArchiveBaseName(_txtOutput.Text);
            if (!string.IsNullOrWhiteSpace(stem))
                _txtOutput.Text = Path.Combine(dir, stem + newExt);
        }

        private void ExecuteCreate()
        {
            var sources = _lstSources.Items.Cast<string>().ToList();
            if (sources.Count == 0)
            {
                MessageBox.Show(this, "請先加入至少一個檔案或資料夾。", "提示", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }

            string outPath = _txtOutput.Text.Trim();
            if (string.IsNullOrWhiteSpace(outPath))
            {
                MessageBox.Show(this, "請指定輸出壓縮檔路徑。", "提示", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }

            string fmt = _cmbFormat.SelectedItem?.ToString() ?? ".zip";
            bool supportsPwd = (fmt == ".zip" || fmt == ".7z");
            string pwd = supportsPwd ? _txtPassword.Text : string.Empty;

            if (supportsPwd && !string.IsNullOrEmpty(pwd) && !_showPassword)
            {
                if (!string.Equals(pwd, _txtConfirm.Text, StringComparison.Ordinal))
                {
                    MessageBox.Show(this, "兩次輸入的密碼不一致，請重新確認。", "密碼不一致", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                    _txtConfirm.Focus();
                    return;
                }
            }

            int level;
            switch (_cmbLevel.SelectedIndex)
            {
                case 0: level = 0; break;
                case 1: level = 1; break;
                case 3: level = 9; break;
                default: level = 5; break;
            }

            string volArg = string.Empty;
            switch (_cmbVolume.SelectedIndex)
            {
                case 1: volArg = "-v10m"; break;
                case 2: volArg = "-v100m"; break;
                case 3: volArg = "-v700m"; break;
                case 4: volArg = "-v4092m"; break;
            }

            string zipEnc = _cmbZipEnc.SelectedIndex == 1 ? "ZipCrypto" : "AES256";

            // Persist preferences for next time
            _settings.LastCompressFormat = fmt;
            _settings.LastCompressLevel = _cmbLevel.SelectedIndex;
            _settings.LastZipEncryption = zipEnc;
            _settings.LastEncrypt7zNames = _chkEncryptNames.Checked;
            _settings.LastSplitVolumeIndex = _cmbVolume.SelectedIndex;
            _settings.Save();

            if (_chkSeparateArchives.Checked && sources.Count >= 2)
            {
                string outDir = Path.GetDirectoryName(outPath) ?? Environment.GetFolderPath(Environment.SpecialFolder.Desktop);
                string lastCreated = null;
                foreach (string src in sources)
                {
                    string cleanSrc = src.TrimEnd('\\');
                    string itemStem = Directory.Exists(cleanSrc)
                        ? Path.GetFileName(cleanSrc)
                        : Path.GetFileNameWithoutExtension(cleanSrc);
                    string itemOut = SevenZipService.GetUniqueArchivePath(outDir, itemStem, fmt);

                    var itemOpts = new CompressOptions
                    {
                        SourcePaths = new List<string> { src },
                        OutputPath = itemOut,
                        Format = fmt,
                        CompressionLevel = level,
                        Password = pwd,
                        ZipEncryptionMethod = zipEnc,
                        Encrypt7zFileNames = _chkEncryptNames.Checked,
                        SplitVolumeArg = volArg
                    };

                    string created;
                    string err;
                    int rcItem = SevenZipService.CompressFiles(_sevenZip, itemOpts, this, out created, out err);
                    if (rcItem != 0)
                    {
                        if (!string.IsNullOrEmpty(err))
                            MessageBox.Show(this, err, "建立壓縮檔失敗", MessageBoxButtons.OK, MessageBoxIcon.Error);
                        return;
                    }

                    lastCreated = created;
                    if (_chkDeleteAfter.Checked)
                        RecycleSourceItem(src);
                }

                CreatedArchivePath = lastCreated;
                DialogResult = DialogResult.OK;
                Close();
                return;
            }

            var options = new CompressOptions
            {
                SourcePaths = sources,
                OutputPath = outPath,
                Format = fmt,
                CompressionLevel = level,
                Password = pwd,
                ZipEncryptionMethod = zipEnc,
                Encrypt7zFileNames = _chkEncryptNames.Checked,
                SplitVolumeArg = volArg
            };

            string createdPath;
            string errorMsg;
            int rc = SevenZipService.CompressFiles(_sevenZip, options, this, out createdPath, out errorMsg);
            if (rc == 0)
            {
                if (_chkDeleteAfter.Checked)
                {
                    foreach (string src in sources)
                        RecycleSourceItem(src);
                }

                CreatedArchivePath = createdPath;
                DialogResult = DialogResult.OK;
                Close();
            }
            else if (!string.IsNullOrEmpty(errorMsg))
            {
                MessageBox.Show(this, errorMsg, "建立壓縮檔失敗", MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        private static void RecycleSourceItem(string path)
        {
            try
            {
                if (File.Exists(path))
                    Microsoft.VisualBasic.FileIO.FileSystem.DeleteFile(path, Microsoft.VisualBasic.FileIO.UIOption.OnlyErrorDialogs, Microsoft.VisualBasic.FileIO.RecycleOption.SendToRecycleBin);
                else if (Directory.Exists(path))
                    Microsoft.VisualBasic.FileIO.FileSystem.DeleteDirectory(path, Microsoft.VisualBasic.FileIO.UIOption.OnlyErrorDialogs, Microsoft.VisualBasic.FileIO.RecycleOption.SendToRecycleBin);
            }
            catch
            {
            }
        }
    }
}
