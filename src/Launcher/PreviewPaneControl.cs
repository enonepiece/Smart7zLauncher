using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Smart7zLauncher
{
    public sealed class PreviewPaneControl : UserControl
    {
        private const long MaxImageBytes = 15L * 1024 * 1024;
        private const int MaxTextBytes = 512 * 1024;
        private const int MaxHexBytes = 2048;
        private const long MaxAutoBinaryBytes = 2L * 1024 * 1024;

        private static readonly HashSet<string> ImageExtensions = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        {
            ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".ico", ".tif", ".tiff"
        };

        private static readonly HashSet<string> TextExtensions = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        {
            ".txt", ".md", ".log", ".json", ".xml", ".yaml", ".yml", ".ini", ".cfg", ".conf", ".toml",
            ".csv", ".tsv", ".sql", ".html", ".htm", ".css", ".js", ".ts", ".jsx", ".tsx",
            ".cs", ".cpp", ".c", ".h", ".hpp", ".java", ".py", ".rb", ".go", ".rs", ".php",
            ".ps1", ".bat", ".cmd", ".sh", ".reg", ".nss", ".csproj", ".sln", ".props", ".targets",
            ".gitignore", ".editorconfig", ".svg", ".manifest"
        };

        private static readonly UTF8Encoding StrictUtf8 = new UTF8Encoding(false, true);

        public event EventHandler RequestExternalOpen;
        public event EventHandler RequestPasswordPrompt;

        private readonly ToolTip _toolTip = new ToolTip();
        private float _dpiScale = 1.0f;
        private Panel _headerPanel;
        private PictureBox _headerIcon;
        private Label _lblTitle;
        private Button _btnCopyText;
        private Button _btnExternalOpen;

        private Panel _contentPanel;
        private Label _lblBanner;
        private Panel _imageContainer;
        private PictureBox _pictureBox;
        private Label _lblImageMeta;
        private RichTextBox _textBox;
        private Panel _cardScrollHost;
        private FlowLayoutPanel _cardLayout;
        private Label _lblCardTitle;
        private Label _lblCardDetails;
        private Button _btnCardAction;

        private Panel _footerPanel;
        private Label _lblFooter;

        private Image _currentImage;
        private Action _cardActionCallback;

        private SevenZipInfo _lastInfo;
        private string _lastArchivePath;
        private ArchiveEntry _lastEntry;
        private string _lastTempRoot;
        private string _lastMcpArg;
        private string _lastPassword;

        public string CurrentMode { get; private set; } = "empty";
        public bool LastExtractionFailed { get; private set; }
        public string CurrentTextContent => _textBox?.Text ?? string.Empty;
        public Size CurrentImageSize => _currentImage?.Size ?? Size.Empty;

        public PreviewPaneControl()
        {
            BackColor = ModernTheme.SidebarBg;
            _dpiScale = ModernTheme.GetDpiScale(this);
            InitializeComponents();
            ShowEmpty("選取檔案以即時預覽內容");
        }

        private int S(int px96) => ModernTheme.Scale(px96, _dpiScale);

        public void ApplyDpiScale(float dpiScale)
        {
            _dpiScale = Math.Max(1.0f, Math.Min(3.0f, dpiScale));
            if (_headerPanel == null)
                return;

            SuspendLayout();
            try
            {
                _headerPanel.MinimumSize = new Size(0, S(38));
                _headerPanel.Padding = ModernTheme.ScalePadding(10, 6, 8, 6, _dpiScale);
                _headerIcon.Size = new Size(S(20), S(20));

                int btnPx = S(28);
                int iconPx = S(16);
                _btnCopyText.Size = new Size(btnPx, btnPx);
                var oldCopy = _btnCopyText.Image;
                _btnCopyText.Image = ModernTheme.CreateToolbarIcon("copy", ModernTheme.TextPrimary, iconPx);
                oldCopy?.Dispose();

                _btnExternalOpen.Size = new Size(btnPx, btnPx);
                var oldExt = _btnExternalOpen.Image;
                _btnExternalOpen.Image = ModernTheme.CreateToolbarIcon("external", ModernTheme.TextPrimary, iconPx);
                oldExt?.Dispose();

                _footerPanel.MinimumSize = new Size(0, S(26));
                _footerPanel.Padding = ModernTheme.ScalePadding(10, 4, 10, 4, _dpiScale);
                if (_lblImageMeta != null)
                    _lblImageMeta.Height = Math.Max(S(24), _lblImageMeta.Font.Height + S(8));
                _lblBanner.MaximumSize = new Size(0, S(96));
                _lblBanner.Padding = ModernTheme.ScalePadding(8, 5, 8, 5, _dpiScale);
                _contentPanel.Padding = ModernTheme.ScalePadding(6, _dpiScale);
                _cardScrollHost.Padding = ModernTheme.ScalePadding(12, _dpiScale);
                _btnCardAction.MinimumSize = new Size(S(100), S(30));
                _btnCardAction.Padding = ModernTheme.ScalePadding(12, 3, 12, 3, _dpiScale);
            }
            finally
            {
                ResumeLayout(true);
            }
        }

        private void InitializeComponents()
        {
            Padding = new Padding(0);

            // Header (clean compact bar for bottom-left placement)
            _headerPanel = new Panel
            {
                Dock = DockStyle.Top,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = new Size(0, 38),
                BackColor = ModernTheme.Surface,
                Padding = new Padding(10, 6, 8, 6)
            };
            _headerPanel.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawLine(pen, 0, _headerPanel.Height - 1, _headerPanel.Width, _headerPanel.Height - 1);
            };

            var headerTable = new TableLayoutPanel
            {
                Dock = DockStyle.Fill,
                ColumnCount = 4,
                RowCount = 1,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                Margin = new Padding(0),
                Padding = new Padding(0)
            };
            headerTable.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            headerTable.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));
            headerTable.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            headerTable.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));

            _headerIcon = new PictureBox
            {
                Size = new Size(20, 20),
                SizeMode = PictureBoxSizeMode.CenterImage,
                Anchor = AnchorStyles.Left,
                Margin = new Padding(0, 2, 6, 2)
            };

            _lblTitle = new Label
            {
                Text = "預覽",
                Font = ModernTheme.CreateScaledFont(9.25f, _dpiScale, FontStyle.Bold),
                ForeColor = ModernTheme.TextPrimary,
                TextAlign = ContentAlignment.MiddleLeft,
                AutoEllipsis = true,
                Dock = DockStyle.Fill,
                Margin = new Padding(0, 0, 6, 0)
            };

            _btnCopyText = new Button
            {
                Text = string.Empty,
                Image = ModernTheme.CreateToolbarIcon("copy", ModernTheme.TextPrimary, 16),
                ImageAlign = ContentAlignment.MiddleCenter,
                Size = new Size(26, 26),
                Padding = new Padding(0),
                Margin = new Padding(0, 0, 4, 0),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                Visible = false,
                Anchor = AnchorStyles.Right,
                TabStop = false
            };
            _btnCopyText.FlatAppearance.BorderColor = ModernTheme.Border;
            _btnCopyText.FlatAppearance.MouseOverBackColor = ModernTheme.AccentSoft;
            _btnCopyText.Click += (s, e) =>
            {
                if (_textBox != null && !string.IsNullOrEmpty(_textBox.Text))
                {
                    try
                    {
                        Clipboard.SetText(_textBox.Text);
                        _lblFooter.Text = "已複製預覽文字到剪貼簿";
                    }
                    catch { }
                }
            };
            _toolTip.SetToolTip(_btnCopyText, "複製預覽文字");

            _btnExternalOpen = new Button
            {
                Text = string.Empty,
                Image = ModernTheme.CreateToolbarIcon("external", ModernTheme.TextPrimary, 16),
                ImageAlign = ContentAlignment.MiddleCenter,
                Size = new Size(26, 26),
                Padding = new Padding(0),
                Margin = new Padding(0),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.SurfaceAlt,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                Enabled = false,
                Anchor = AnchorStyles.Right,
                TabStop = false
            };
            _btnExternalOpen.FlatAppearance.BorderColor = ModernTheme.Border;
            _btnExternalOpen.FlatAppearance.MouseOverBackColor = ModernTheme.AccentSoft;
            _btnExternalOpen.Click += (s, e) => RequestExternalOpen?.Invoke(this, EventArgs.Empty);
            _toolTip.SetToolTip(_btnExternalOpen, "以外部程式開啟");

            headerTable.Controls.Add(_headerIcon, 0, 0);
            headerTable.Controls.Add(_lblTitle, 1, 0);
            headerTable.Controls.Add(_btnCopyText, 2, 0);
            headerTable.Controls.Add(_btnExternalOpen, 3, 0);
            _headerPanel.Controls.Add(headerTable);

            // Footer
            _footerPanel = new Panel
            {
                Dock = DockStyle.Bottom,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = new Size(0, S(26)),
                BackColor = ModernTheme.SurfaceAlt,
                Padding = ModernTheme.ScalePadding(10, 4, 10, 4, _dpiScale)
            };
            _footerPanel.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawLine(pen, 0, 0, _footerPanel.Width, 0);
            };

            _lblFooter = new Label
            {
                Dock = DockStyle.Fill,
                AutoSize = true,
                Text = string.Empty,
                Font = ModernTheme.CreateScaledFont(8.25f, _dpiScale),
                ForeColor = ModernTheme.TextSecondary,
                TextAlign = ContentAlignment.MiddleLeft,
                AutoEllipsis = true
            };
            _footerPanel.Controls.Add(_lblFooter);

            // Content area
            _contentPanel = new Panel
            {
                Dock = DockStyle.Fill,
                BackColor = ModernTheme.SidebarBg,
                Padding = new Padding(6)
            };

            _lblBanner = new Label
            {
                Dock = DockStyle.Top,
                AutoSize = true,
                MaximumSize = new Size(0, S(96)),
                BackColor = ModernTheme.WarningBg,
                ForeColor = ModernTheme.WarningText,
                Font = ModernTheme.CreateScaledFont(8.25f, _dpiScale),
                Padding = ModernTheme.ScalePadding(8, 5, 8, 5, _dpiScale),
                Visible = false
            };

            // _imageContainer and _textBox (RichTextBox / Msftedit.dll) are lazy-created on first use
            // to eliminate ~90ms of cold-start native DLL loading when opening the viewer.

            // Scrollable, DPI-safe Info / Folder / Lock / Large-file card
            _cardScrollHost = new Panel
            {
                Dock = DockStyle.Fill,
                AutoScroll = true,
                BackColor = ModernTheme.Surface,
                Padding = ModernTheme.ScalePadding(12, _dpiScale),
                Visible = false
            };
            _cardScrollHost.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawRectangle(pen, 0, 0, _cardScrollHost.ClientSize.Width - 1, _cardScrollHost.ClientSize.Height - 1);
            };

            _cardLayout = new FlowLayoutPanel
            {
                Dock = DockStyle.Top,
                FlowDirection = FlowDirection.TopDown,
                WrapContents = false,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                BackColor = ModernTheme.Surface,
                Padding = new Padding(2)
            };

            _lblCardTitle = new Label
            {
                AutoSize = true,
                Font = ModernTheme.CreateScaledFont(9.75f, _dpiScale, FontStyle.Bold),
                ForeColor = ModernTheme.TextPrimary,
                Margin = ModernTheme.ScalePadding(0, 2, 0, 6, _dpiScale)
            };

            _lblCardDetails = new Label
            {
                AutoSize = true,
                Font = ModernTheme.CreateScaledFont(8.75f, _dpiScale),
                ForeColor = ModernTheme.TextSecondary,
                Margin = ModernTheme.ScalePadding(0, 0, 0, 10, _dpiScale)
            };

            _btnCardAction = new Button
            {
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = ModernTheme.ScaleSize(100, 30, _dpiScale),
                Padding = ModernTheme.ScalePadding(12, 3, 12, 3, _dpiScale),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.Accent,
                ForeColor = Color.White,
                Font = ModernTheme.CreateScaledFont(8.75f, _dpiScale, FontStyle.Bold),
                Cursor = Cursors.Hand,
                Margin = ModernTheme.ScalePadding(0, 2, 0, 4, _dpiScale),
                Visible = false
            };
            _btnCardAction.FlatAppearance.BorderSize = 0;
            _btnCardAction.Click += (s, e) => _cardActionCallback?.Invoke();

            _cardLayout.Controls.Add(_lblCardTitle);
            _cardLayout.Controls.Add(_lblCardDetails);
            _cardLayout.Controls.Add(_btnCardAction);
            _cardScrollHost.Controls.Add(_cardLayout);
            _cardScrollHost.Resize += (s, e) => UpdateCardTextWrapWidth();

            _contentPanel.Controls.Add(_cardScrollHost);
            _contentPanel.Controls.Add(_lblBanner);

            Controls.Add(_contentPanel);
            Controls.Add(_footerPanel);
            Controls.Add(_headerPanel);
        }

        private void UpdateCardTextWrapWidth()
        {
            int maxW = Math.Max(140, _cardScrollHost.ClientSize.Width - _cardScrollHost.Padding.Horizontal - 12);
            _lblCardTitle.MaximumSize = new Size(maxW, 0);
            _lblCardDetails.MaximumSize = new Size(maxW, 0);
        }

        private void EnsureImageContainerCreated()
        {
            if (_imageContainer != null)
                return;

            _imageContainer = new Panel
            {
                Dock = DockStyle.Fill,
                BackColor = ModernTheme.Surface,
                Visible = false,
                Padding = ModernTheme.ScalePadding(6, _dpiScale)
            };
            _pictureBox = new PictureBox
            {
                Dock = DockStyle.Fill,
                SizeMode = PictureBoxSizeMode.Zoom,
                BackColor = ModernTheme.Surface
            };
            var metaFont = ModernTheme.CreateScaledFont(8.25f, _dpiScale);
            _lblImageMeta = new Label
            {
                Dock = DockStyle.Bottom,
                Height = Math.Max(S(24), metaFont.Height + S(8)),
                Font = metaFont,
                ForeColor = ModernTheme.TextSecondary,
                TextAlign = ContentAlignment.MiddleCenter,
                BackColor = ModernTheme.SurfaceAlt
            };
            _imageContainer.Controls.Add(_pictureBox);
            _imageContainer.Controls.Add(_lblImageMeta);
            _contentPanel.Controls.Add(_imageContainer);
            _contentPanel.Controls.SetChildIndex(_imageContainer, 0);
        }

        private void EnsureTextBoxCreated()
        {
            if (_textBox != null)
                return;

            _textBox = new RichTextBox
            {
                Dock = DockStyle.Fill,
                ReadOnly = true,
                BorderStyle = BorderStyle.None,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.TextPrimary,
                Font = ModernTheme.CreateScaledFont(9f, _dpiScale, FontStyle.Regular, "Consolas"),
                WordWrap = true,
                ScrollBars = RichTextBoxScrollBars.Both,
                DetectUrls = false,
                Visible = false
            };
            _contentPanel.Controls.Add(_textBox);
            _contentPanel.Controls.SetChildIndex(_textBox, 0);
        }

        private void HideRichPreviews()
        {
            if (_imageContainer != null) _imageContainer.Visible = false;
            if (_textBox != null) _textBox.Visible = false;
        }

        public void ShowEmpty(string message)
        {
            CurrentMode = "empty";
            LastExtractionFailed = false;
            ClearImage();
            SetHeader("預覽", "file", false);
            _lblFooter.Text = string.Empty;
            _lblBanner.Visible = false;
            HideRichPreviews();
            _cardScrollHost.Visible = true;
            _lblCardTitle.Text = "即時預覽";
            _lblCardDetails.Text = message ?? "選取檔案以即時預覽內容";
            _btnCardAction.Visible = false;
            _cardActionCallback = null;
            UpdateCardTextWrapWidth();
        }

        public void ShowFolderSummary(ArchiveEntry folder, IEnumerable<ArchiveEntry> allEntries)
        {
            CurrentMode = "folder";
            LastExtractionFailed = false;
            ClearImage();
            SetHeader(folder.Name, folder, false);

            string prefix = folder.FullPath + "\\";
            var descendants = allEntries
                .Where(e => e.FullPath.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
                .ToList();
            int fileCount = descendants.Count(e => !e.IsDirectory);
            int dirCount = descendants.Count(e => e.IsDirectory);
            long totalSize = descendants.Where(e => !e.IsDirectory).Sum(e => e.Size);
            long totalPacked = descendants.Where(e => !e.IsDirectory).Sum(e => e.PackedSize);

            _lblBanner.Visible = false;
            HideRichPreviews();
            _cardScrollHost.Visible = true;
            _lblCardTitle.Text = folder.Name;
            _lblCardDetails.Text =
                $"路徑：{folder.FullPath}\n" +
                $"內含：{fileCount} 個檔案、{dirCount} 個子資料夾\n" +
                $"原始大小：{SevenZipService.FormatBytes(totalSize)}\n" +
                $"壓縮大小：{SevenZipService.FormatBytes(totalPacked)}";
            _btnCardAction.Visible = false;
            _cardActionCallback = null;
            _lblFooter.Text = $"資料夾 • {fileCount} 個檔案";
            UpdateCardTextWrapWidth();
        }

        public async Task ShowEntryAsync(
            SevenZipInfo info,
            string archivePath,
            ArchiveEntry entry,
            string tempRoot,
            string mcpArg,
            string password,
            CancellationToken token,
            bool forceLargeLoad = false)
        {
            _lastInfo = info;
            _lastArchivePath = archivePath;
            _lastEntry = entry;
            _lastTempRoot = tempRoot;
            _lastMcpArg = mcpArg;
            _lastPassword = password;
            LastExtractionFailed = false;

            if (entry == null || string.IsNullOrEmpty(archivePath))
            {
                ShowEmpty("選取檔案以即時預覽內容");
                return;
            }

            if (entry.IsEncrypted && string.IsNullOrEmpty(password))
            {
                CurrentMode = "encrypted";
                ClearImage();
                SetHeader(entry.Name, entry, true);
                _lblBanner.Visible = false;
                HideRichPreviews();
                _cardScrollHost.Visible = true;
                _lblCardTitle.Text = "檔案已加密";
                _lblCardDetails.Text = $"大小：{SevenZipService.FormatBytes(entry.Size)}\n\n此檔案受密碼保護，請輸入密碼以預覽或開啟。";
                _btnCardAction.Text = "輸入密碼";
                _btnCardAction.Visible = true;
                _cardActionCallback = () => RequestPasswordPrompt?.Invoke(this, EventArgs.Empty);
                _lblFooter.Text = BuildFooter(entry);
                UpdateCardTextWrapWidth();
                return;
            }

            string ext = Path.GetExtension(entry.Name);
            bool isImage = ImageExtensions.Contains(ext);
            bool isKnownText = TextExtensions.Contains(ext);

            if (!forceLargeLoad)
            {
                if (isImage && entry.Size > MaxImageBytes)
                {
                    ShowLargeFileGuard(entry, $"圖片較大（{SevenZipService.FormatBytes(entry.Size)}），已暫停自動預覽。");
                    return;
                }
                if (!isImage && !isKnownText && entry.Size > MaxAutoBinaryBytes)
                {
                    ShowLargeFileGuard(entry, $"檔案較大（{SevenZipService.FormatBytes(entry.Size)}），已暫停自動預覽。");
                    return;
                }
            }

            SetHeader(entry.Name, entry, true);
            _lblFooter.Text = "正在載入預覽...";
            _lblBanner.Visible = false;
            HideRichPreviews();
            _cardScrollHost.Visible = true;
            _lblCardTitle.Text = "載入中...";
            _lblCardDetails.Text = entry.Name;
            _btnCardAction.Visible = false;
            _cardActionCallback = null;
            UpdateCardTextWrapWidth();

            string extractedPath;
            try
            {
                extractedPath = await Task.Run(() =>
                {
                    if (token.IsCancellationRequested)
                        return null;
                    return SevenZipService.ExtractSingleToTemp(info, archivePath, entry.FullPath, tempRoot, mcpArg, password, entry.Size);
                }, token);
            }
            catch (OperationCanceledException)
            {
                return;
            }

            if (token.IsCancellationRequested)
                return;

            if (string.IsNullOrEmpty(extractedPath) || !File.Exists(extractedPath))
            {
                CurrentMode = "error";
                LastExtractionFailed = true;
                _lblCardTitle.Text = entry.IsEncrypted ? "密碼錯誤" : "無法載入預覽";
                _lblCardDetails.Text = entry.IsEncrypted
                    ? "密碼不正確或已加密，請重新輸入密碼。"
                    : "7-Zip 無法擷取此檔案進行預覽。";
                _btnCardAction.Visible = entry.IsEncrypted;
                _btnCardAction.Text = "重新輸入密碼";
                _cardActionCallback = () => RequestPasswordPrompt?.Invoke(this, EventArgs.Empty);
                _lblFooter.Text = BuildFooter(entry);
                UpdateCardTextWrapWidth();
                return;
            }

            if (isImage)
            {
                await DisplayImageAsync(extractedPath, entry, token);
                return;
            }

            await DisplayTextOrHexAsync(extractedPath, entry, isKnownText, mcpArg, token);
        }

        private async Task DisplayImageAsync(string filePath, ArchiveEntry entry, CancellationToken token)
        {
            Bitmap bmp = null;
            try
            {
                bmp = await Task.Run(() =>
                {
                    byte[] bytes = File.ReadAllBytes(filePath);
                    using (var ms = new MemoryStream(bytes))
                    using (var temp = Image.FromStream(ms))
                    {
                        return new Bitmap(temp);
                    }
                }, token);
            }
            catch (OperationCanceledException)
            {
                bmp?.Dispose();
                return;
            }
            catch
            {
                bmp?.Dispose();
                await DisplayTextOrHexAsync(filePath, entry, isKnownText: false, _lastMcpArg, token);
                return;
            }

            if (token.IsCancellationRequested)
            {
                bmp.Dispose();
                return;
            }

            ClearImage();
            EnsureImageContainerCreated();
            _currentImage = bmp;
            _pictureBox.Image = _currentImage;
            _lblImageMeta.Text = $"{bmp.Width} × {bmp.Height} px  •  {SevenZipService.FormatBytes(entry.Size)}";
            _cardScrollHost.Visible = false;
            if (_textBox != null) _textBox.Visible = false;
            _lblBanner.Visible = false;
            _imageContainer.Visible = true;
            _lblFooter.Text = BuildFooter(entry);
            CurrentMode = "image";
        }

        private async Task DisplayTextOrHexAsync(string filePath, ArchiveEntry entry, bool isKnownText, string mcpArg, CancellationToken token)
        {
            byte[] buffer;
            long fileLen;
            try
            {
                var result = await Task.Run(() =>
                {
                    using (var fs = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
                    {
                        long len = fs.Length;
                        int toRead = (int)Math.Min(len, MaxTextBytes);
                        byte[] data = new byte[toRead];
                        int total = 0;
                        while (total < toRead)
                        {
                            int r = fs.Read(data, total, toRead - total);
                            if (r <= 0) break;
                            total += r;
                        }
                        if (total < toRead)
                            Array.Resize(ref data, total);
                        return Tuple.Create(data, len);
                    }
                }, token);

                buffer = result.Item1;
                fileLen = result.Item2;
            }
            catch (OperationCanceledException)
            {
                return;
            }
            catch (Exception ex)
            {
                CurrentMode = "error";
                _lblCardTitle.Text = "讀取失敗";
                _lblCardDetails.Text = ex.Message;
                _lblFooter.Text = BuildFooter(entry);
                UpdateCardTextWrapWidth();
                return;
            }

            if (token.IsCancellationRequested)
                return;

            ClearImage();
            bool treatAsText = isKnownText || !ContainsBinaryNullByte(buffer);

            if (treatAsText)
            {
                EnsureTextBoxCreated();
                string encodingLabel;
                string text = DecodeTextSmart(buffer, mcpArg, out encodingLabel);
                _textBox.WordWrap = true;
                _textBox.Text = text;
                _textBox.SelectionStart = 0;
                _textBox.SelectionLength = 0;

                if (fileLen > MaxTextBytes)
                {
                    _lblBanner.Text = $"檔案超過 512 KB，僅預覽前 512 KB（{encodingLabel}）。";
                    _lblBanner.Visible = true;
                }
                else
                {
                    _lblBanner.Visible = false;
                }

                _cardScrollHost.Visible = false;
                if (_imageContainer != null) _imageContainer.Visible = false;
                _textBox.Visible = true;
                _lblFooter.Text = $"{BuildFooter(entry)}  •  {encodingLabel}";
                CurrentMode = "text";
                if (_btnCopyText != null) _btnCopyText.Visible = true;
            }
            else
            {
                EnsureTextBoxCreated();
                string ratio = entry.Size > 0 ? $"{((double)entry.PackedSize / entry.Size * 100.0):0.#}%" : "-";
                var sb = new StringBuilder();
                sb.AppendLine($"檔案：{entry.Name}");
                sb.AppendLine($"大小：{SevenZipService.FormatBytes(entry.Size)} ({entry.Size:N0} bytes)");
                sb.AppendLine($"壓縮：{SevenZipService.FormatBytes(entry.PackedSize)} ({ratio})");
                sb.AppendLine($"修改：{entry.Modified}");
                sb.AppendLine($"CRC：{entry.Crc}");
                sb.AppendLine(new string('─', 44));
                sb.Append(FormatHexDump(buffer, Math.Min(buffer.Length, MaxHexBytes)));

                _textBox.WordWrap = false;
                _textBox.Text = sb.ToString();
                _textBox.SelectionStart = 0;
                _textBox.SelectionLength = 0;

                _lblBanner.Text = "二進位檔案：顯示摘要與前 2 KB 十六進位內容。";
                _lblBanner.Visible = true;
                _cardScrollHost.Visible = false;
                if (_imageContainer != null) _imageContainer.Visible = false;
                _textBox.Visible = true;
                _lblFooter.Text = BuildFooter(entry);
                CurrentMode = "binary";
                if (_btnCopyText != null) _btnCopyText.Visible = true;
            }
        }

        private void ShowLargeFileGuard(ArchiveEntry entry, string reason)
        {
            CurrentMode = "large";
            ClearImage();
            SetHeader(entry.Name, entry, true);
            _lblBanner.Visible = false;
            HideRichPreviews();
            _cardScrollHost.Visible = true;
            _lblCardTitle.Text = "檔案較大";
            _lblCardDetails.Text = $"{reason}\n原始大小：{SevenZipService.FormatBytes(entry.Size)}";
            _btnCardAction.Text = "仍要載入預覽";
            _btnCardAction.Visible = true;
            _cardActionCallback = async () =>
            {
                await ShowEntryAsync(_lastInfo, _lastArchivePath, _lastEntry, _lastTempRoot, _lastMcpArg, _lastPassword, CancellationToken.None, forceLargeLoad: true);
            };
            _lblFooter.Text = BuildFooter(entry);
            UpdateCardTextWrapWidth();
        }

        private void SetHeader(string title, ArchiveEntry entry, bool canOpenExternal)
        {
            _lblTitle.Text = title ?? "預覽";
            _btnExternalOpen.Enabled = canOpenExternal;
            if (_btnCopyText != null) _btnCopyText.Visible = false;
            var old = _headerIcon.Image;
            _headerIcon.Image = FileIconProvider.GetEntryIconBitmap(entry.Name, entry.IsDirectory, entry.IsEncrypted, 18);
            old?.Dispose();
        }

        private void SetHeader(string title, string iconKey, bool canOpenExternal)
        {
            _lblTitle.Text = title ?? "預覽";
            _btnExternalOpen.Enabled = canOpenExternal;
            if (_btnCopyText != null) _btnCopyText.Visible = false;
            var old = _headerIcon.Image;
            _headerIcon.Image = ModernTheme.CreateFileTypeIcon(iconKey, 18);
            old?.Dispose();
        }

        private void ClearImage()
        {
            if (_pictureBox != null)
                _pictureBox.Image = null;
            if (_currentImage != null)
            {
                _currentImage.Dispose();
                _currentImage = null;
            }
        }

        private static string GetIconKeyForEntry(ArchiveEntry entry)
        {
            if (entry.IsDirectory) return "folder";
            if (entry.IsEncrypted) return "locked";
            string ext = Path.GetExtension(entry.Name);
            if (ImageExtensions.Contains(ext)) return "image";
            if (TextExtensions.Contains(ext)) return "text";
            return "file";
        }

        private static string BuildFooter(ArchiveEntry entry)
        {
            var parts = new List<string>();
            parts.Add(SevenZipService.FormatBytes(entry.Size));
            if (!string.IsNullOrEmpty(entry.Modified))
                parts.Add(entry.Modified);
            if (!string.IsNullOrEmpty(entry.Crc))
                parts.Add("CRC " + entry.Crc);
            return string.Join("  •  ", parts);
        }

        private static bool ContainsBinaryNullByte(byte[] data)
        {
            int checkLen = Math.Min(data.Length, 8192);
            for (int i = 0; i < checkLen; i++)
            {
                if (data[i] == 0)
                    return true;
            }
            return false;
        }

        private static string DecodeTextSmart(byte[] data, string mcpArg, out string label)
        {
            if (data.Length >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
            {
                label = "UTF-8 (BOM)";
                return Encoding.UTF8.GetString(data, 3, data.Length - 3);
            }
            if (data.Length >= 2 && data[0] == 0xFF && data[1] == 0xFE)
            {
                label = "UTF-16 LE";
                return Encoding.Unicode.GetString(data, 2, data.Length - 2);
            }
            if (data.Length >= 2 && data[0] == 0xFE && data[1] == 0xFF)
            {
                label = "UTF-16 BE";
                return Encoding.BigEndianUnicode.GetString(data, 2, data.Length - 2);
            }

            try
            {
                string utf8 = StrictUtf8.GetString(data);
                label = "UTF-8";
                return utf8;
            }
            catch (DecoderFallbackException)
            {
            }

            if (!string.IsNullOrEmpty(mcpArg) && mcpArg.StartsWith("-mcp=", StringComparison.OrdinalIgnoreCase))
            {
                int cp;
                if (int.TryParse(mcpArg.Substring(5), out cp))
                {
                    try
                    {
                        var enc = Encoding.GetEncoding(cp);
                        label = $"CP{cp}";
                        return enc.GetString(data);
                    }
                    catch
                    {
                    }
                }
            }

            label = "ANSI";
            return Encoding.Default.GetString(data);
        }

        private static string FormatHexDump(byte[] data, int length)
        {
            var sb = new StringBuilder();
            for (int i = 0; i < length; i += 16)
            {
                sb.Append(i.ToString("X8")).Append(": ");
                int lineLen = Math.Min(16, length - i);

                for (int j = 0; j < 16; j++)
                {
                    if (j < lineLen)
                        sb.Append(data[i + j].ToString("X2")).Append(' ');
                    else
                        sb.Append("   ");
                    if (j == 7)
                        sb.Append(' ');
                }

                sb.Append(" | ");
                for (int j = 0; j < lineLen; j++)
                {
                    byte b = data[i + j];
                    sb.Append(b >= 32 && b <= 126 ? (char)b : '.');
                }
                sb.AppendLine();
            }
            return sb.ToString();
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                ClearImage();
                _headerIcon?.Image?.Dispose();
                _btnCopyText?.Image?.Dispose();
                _btnExternalOpen?.Image?.Dispose();
                _toolTip?.Dispose();
            }
            base.Dispose(disposing);
        }
    }
}
