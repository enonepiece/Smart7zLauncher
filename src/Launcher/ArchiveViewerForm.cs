using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Smart7zLauncher
{
    public sealed class ArchiveViewerForm : Form
    {
        private sealed class EncodingOption
        {
            public string Label { get; set; }
            public string ShortLabel { get; set; }
            public string McpArg { get; set; }
            public bool IsAuto { get; set; }
            public override string ToString() => Label;
        }

        private sealed class ListViewEntrySorter : IComparer
        {
            public int ColumnIndex { get; set; }
            public SortOrder Order { get; set; } = SortOrder.Ascending;

            public int Compare(object x, object y)
            {
                var itemX = x as ListViewItem;
                var itemY = y as ListViewItem;
                var entryX = itemX?.Tag as ArchiveEntry;
                var entryY = itemY?.Tag as ArchiveEntry;

                if (entryX == null || entryY == null)
                    return 0;

                if (entryX.IsDirectory != entryY.IsDirectory)
                    return entryX.IsDirectory ? -1 : 1;

                int result;
                switch (ColumnIndex)
                {
                    case 1:
                        result = entryX.Size.CompareTo(entryY.Size);
                        break;
                    case 2:
                        result = entryX.PackedSize.CompareTo(entryY.PackedSize);
                        break;
                    case 3:
                        result = string.Compare(entryX.Modified, entryY.Modified, StringComparison.OrdinalIgnoreCase);
                        break;
                    case 4:
                        result = string.Compare(entryX.Attributes, entryY.Attributes, StringComparison.OrdinalIgnoreCase);
                        break;
                    case 5:
                        result = string.Compare(entryX.Crc, entryY.Crc, StringComparison.OrdinalIgnoreCase);
                        break;
                    default:
                        result = string.Compare(entryX.Name, entryY.Name, StringComparison.OrdinalIgnoreCase);
                        break;
                }

                return Order == SortOrder.Descending ? -result : result;
            }
        }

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

        private static readonly EncodingOption[] EncodingOptions =
        {
            new EncodingOption { Label = "自動偵測", ShortLabel = "自動", IsAuto = true },
            new EncodingOption { Label = "UTF-8", ShortLabel = "UTF-8", McpArg = null },
            new EncodingOption { Label = "CP950 (繁體 Big5)", ShortLabel = "950", McpArg = "-mcp=950" },
            new EncodingOption { Label = "CP936 (簡體 GBK)", ShortLabel = "936", McpArg = "-mcp=936" },
            new EncodingOption { Label = "CP932 (日文 Shift-JIS)", ShortLabel = "932", McpArg = "-mcp=932" },
            new EncodingOption { Label = "CP949 (韓文 EUC-KR)", ShortLabel = "949", McpArg = "-mcp=949" }
        };

        [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)]
        private static extern int SetWindowTheme(IntPtr hWnd, string pszSubAppName, string pszSubIdList);

        private const int WM_DPICHANGED = 0x02E0;
        private const uint SWP_NOZORDER = 0x0004;
        private const uint SWP_NOACTIVATE = 0x0010;

        [StructLayout(LayoutKind.Sequential)]
        private struct RECT
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;
        }

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool SetWindowPos(IntPtr hWnd, IntPtr hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);

        private readonly SevenZipInfo _sevenZip;
        private readonly string _previewTempRoot;
        private readonly List<string> _dragTempDirs = new List<string>();
        private readonly UiSettings _uiSettings;
        private readonly ListViewEntrySorter _sorter = new ListViewEntrySorter();
        private readonly ImageList _imageList = new ImageList();
        private readonly System.Windows.Forms.Timer _previewDebounceTimer;
        private readonly ToolTip _toolTip = new ToolTip();
        private CancellationTokenSource _previewCts;
        private CancellationTokenSource _iconLoadCts;
        private Task<Tuple<string, ArchiveListResult>> _preloadTask;
        private string _preloadArchivePath;
        private float _dpiScale = 1.0f;

        private int S(int px96) => ModernTheme.Scale(px96, _dpiScale);

        private string _currentArchivePath;
        private string _currentFolder = string.Empty;
        private string _currentPassword;
        private string _lastCancelledEncryptedEntry;
        private string _activeMcpArg;
        private int _selectedEncodingIndex;
        private bool _isLoading;
        private bool _isDraggingOut;
        private bool _suppressTreeSelection;
        private bool _previewVisible = true;
        private List<ArchiveEntry> _allEntries = new List<ArchiveEntry>();
        private Dictionary<string, List<ArchiveEntry>> _entriesByParent = new Dictionary<string, List<ArchiveEntry>>(StringComparer.OrdinalIgnoreCase);

        // Simplified Top Toolbar (5 clean controls)
        private ToolStrip _toolStrip;
        private ToolStripButton _btnOpen;
        private ToolStripButton _btnCompress;
        private ToolStripButton _btnSmartExtract;
        private ToolStripDropDownButton _ddExtract;
        private ToolStripMenuItem _miSmartExtract;
        private ToolStripMenuItem _miExtractHere;
        private ToolStripMenuItem _miExtractNamedFolder;
        private ToolStripMenuItem _miExtractAll;
        private ToolStripMenuItem _miExtractSelected;
        private ToolStripMenuItem _miTestArchive;
        private ToolStripDropDownButton _ddEncoding;
        private readonly List<ToolStripMenuItem> _encodingMenuItems = new List<ToolStripMenuItem>();
        private ToolStripDropDownButton _ddOptions;
        private ToolStripMenuItem _miTogglePreview;
        private ToolStripMenuItem _miOpenFolderAfter;
        private ToolStripMenuItem _miViewComment;

        // Navigation Bar
        private Panel _navPanel;
        private TableLayoutPanel _navTable;
        private Button _btnUp;
        private TextBox _txtPath;
        private TextBox _txtSearch;
        private Button _btnClearSearch;

        // Clean Layout: Left (Top: TreeView, Bottom: PreviewPane) | Right (Full-height ListView)
        private SplitContainer _outerSplit;
        private SplitContainer _leftSplit;
        private TreeView _treeView;
        private ListView _listView;
        private PreviewPaneControl _previewPane;
        private ContextMenuStrip _listContextMenu;

        // Status Bar
        private StatusStrip _statusStrip;
        private ToolStripStatusLabel _lblCount;
        private ToolStripStatusLabel _lblSelection;
        private ToolStripStatusLabel _lblRatio;
        private ToolStripStatusLabel _lblEncoding;

        public PreviewPaneControl PreviewPane => _previewPane;
        public int NavPanelHeight => _navPanel.Height;
        public ListView ArchiveListView => _listView;

        public ArchiveViewerForm(SevenZipInfo sevenZip, string initialArchivePath = null)
        {
            _sevenZip = sevenZip;
            _previewTempRoot = Path.Combine(Path.GetTempPath(), $"Smart7zPreview_{Guid.NewGuid():N}");
            _uiSettings = UiSettings.Load();
            _previewVisible = _uiSettings.PreviewVisible;

            // Start scanning & listing the initial archive on a background thread
            // IN PARALLEL with WinForms UI construction for instant cold-open feel!
            if (!string.IsNullOrWhiteSpace(initialArchivePath) && File.Exists(initialArchivePath))
            {
                string fullInit = Path.GetFullPath(initialArchivePath);
                _preloadArchivePath = fullInit;
                _preloadTask = Task.Run(() =>
                {
                    string mcp;
                    ArchiveListResult fastRes;
                    if (ZipEncodingDetector.TryFastListZipEntries(fullInit, autoDetectEncoding: true, forcedMcpArg: null, out mcp, out fastRes))
                    {
                        return Tuple.Create(mcp, fastRes);
                    }

                    mcp = _sevenZip.SupportsMcp ? ZipEncodingDetector.DetectMcpArgument(fullInit) : null;
                    ArchiveListResult listRes = SevenZipService.ListArchiveEntries(_sevenZip, fullInit, mcp, null);
                    return Tuple.Create(mcp, listRes);
                });
            }

            _previewDebounceTimer = new System.Windows.Forms.Timer { Interval = 80 };
            _previewDebounceTimer.Tick += async (s, e) =>
            {
                _previewDebounceTimer.Stop();
                await UpdatePreviewForCurrentSelectionAsync(autoPromptPassword: false);
            };

            SuspendLayout();
            _dpiScale = ModernTheme.GetDpiScale(this);
            InitializeImageList();
            InitializeComponents();
            ResumeLayout(false);

            DpiChanged += OnFormDpiChanged;

            Load += (s, e) => ModernTheme.ClampFormToWorkingArea(this);

            Shown += async (s, e) =>
            {
                float actualDpi = ModernTheme.GetDpiScale(this);
                if (Math.Abs(actualDpi - _dpiScale) >= 0.01f)
                {
                    ApplyDpiScale(actualDpi, rescaleWindowSize: true);
                }
                ModernTheme.ClampFormToWorkingArea(this);
                ApplySavedSplitters();
                _ = SevenZipUpdateChecker.CheckForUpdateAsync(this, _sevenZip.CliPath, isManual: false);
                if (!string.IsNullOrWhiteSpace(initialArchivePath) && File.Exists(initialArchivePath))
                {
                    await LoadArchiveAsync(initialArchivePath, resetEncodingToAuto: true);
                }
            };

            if (string.IsNullOrWhiteSpace(initialArchivePath) || !File.Exists(initialArchivePath))
            {
                UpdateToolbarState();
                UpdateStatusBar();
            }
        }

        private void InitializeImageList()
        {
            int iconPx = S(18);
            _imageList.Images.Clear();
            _imageList.ImageSize = new Size(iconPx, iconPx);
            _imageList.ColorDepth = ColorDepth.Depth32Bit;
            _imageList.Images.Add("archive", ModernTheme.CreateFileTypeIcon("archive", iconPx));
            _imageList.Images.Add("folder", ModernTheme.CreateFileTypeIcon("folder", iconPx));
            _imageList.Images.Add("image", ModernTheme.CreateFileTypeIcon("image", iconPx));
            _imageList.Images.Add("text", ModernTheme.CreateFileTypeIcon("text", iconPx));
            _imageList.Images.Add("locked", ModernTheme.CreateFileTypeIcon("locked", iconPx));
            _imageList.Images.Add("file", ModernTheme.CreateFileTypeIcon("file", iconPx));
        }

        protected override void WndProc(ref Message m)
        {
            if (m.Msg == WM_DPICHANGED && IsHandleCreated)
            {
                int newDpi = (int)(m.WParam.ToInt64() & 0xFFFF);
                if (newDpi >= 72 && newDpi <= 480)
                {
                    float oldScale = _dpiScale;
                    float newScale = Math.Max(1.0f, Math.Min(3.0f, newDpi / 96f));
                    float ratio = oldScale > 0.01f ? (newScale / oldScale) : 1.0f;
                    int targetOuter = (int)Math.Round(_outerSplit.SplitterDistance * ratio);
                    int targetLeft = (int)Math.Round(_leftSplit.SplitterDistance * ratio);
                    RECT suggested = (RECT)Marshal.PtrToStructure(m.LParam, typeof(RECT));

                    ApplyDpiScale(newScale, rescaleWindowSize: false);

                    int w = Math.Max(MinimumSize.Width, suggested.Right - suggested.Left);
                    int h = Math.Max(MinimumSize.Height, suggested.Bottom - suggested.Top);
                    SetWindowPos(Handle, IntPtr.Zero, suggested.Left, suggested.Top, w, h, SWP_NOZORDER | SWP_NOACTIVATE);

                    ApplySplitterTargets(targetOuter, targetLeft);
                }
                m.Result = IntPtr.Zero;
                return;
            }

            base.WndProc(ref m);
        }

        private void ApplySplitterTargets(int targetOuter, int targetLeft)
        {
            try
            {
                int minL = Math.Min(S(160), Math.Max(80, _outerSplit.Width / 4));
                int minR = Math.Min(S(260), Math.Max(120, _outerSplit.Width / 2));
                _outerSplit.Panel1MinSize = minL;
                _outerSplit.Panel2MinSize = minR;
                int maxO = Math.Max(minL, _outerSplit.Width - minR - _outerSplit.SplitterWidth);
                _outerSplit.SplitterDistance = Clamp(targetOuter, minL, maxO);
            }
            catch { }

            try
            {
                if (!_leftSplit.Panel2Collapsed)
                {
                    int minT = Math.Min(S(80), Math.Max(50, _leftSplit.Height / 4));
                    int minB = Math.Min(S(100), Math.Max(60, _leftSplit.Height / 3));
                    _leftSplit.Panel1MinSize = minT;
                    _leftSplit.Panel2MinSize = minB;
                    int maxL = Math.Max(minT, _leftSplit.Height - minB - _leftSplit.SplitterWidth);
                    _leftSplit.SplitterDistance = Clamp(targetLeft, minT, maxL);
                }
            }
            catch { }
        }

        private void OnFormDpiChanged(object sender, DpiChangedEventArgs e)
        {
            float newScale = Math.Max(1.0f, Math.Min(3.0f, e.DeviceDpiNew / 96f));
            ApplyDpiScale(newScale, rescaleWindowSize: false);
        }

        private void ApplyDpiScale(float newScale, bool rescaleWindowSize)
        {
            float oldScale = _dpiScale;
            if (Math.Abs(newScale - oldScale) < 0.01f)
                return;

            float ratio = newScale / oldScale;
            _dpiScale = newScale;

            SuspendLayout();
            try
            {
                // Rescale all control & ToolStrip/StatusStrip fonts so text physically scales to the target monitor's DPI
                ModernTheme.RescaleControlFonts(this, oldScale, newScale);
                if (_listContextMenu != null)
                    _listContextMenu.Font = Font;

                if (rescaleWindowSize && WindowState == FormWindowState.Normal)
                {
                    MinimumSize = new Size(S(680), S(420));
                    Size = new Size(S(_uiSettings.WindowWidth), S(_uiSettings.WindowHeight));
                }
                else
                {
                    MinimumSize = new Size(S(680), S(420));
                }

                int tbIconPx = S(20);
                _toolStrip.ImageScalingSize = new Size(tbIconPx, tbIconPx);
                _toolStrip.Padding = ModernTheme.ScalePadding(10, 6, 10, 6, _dpiScale);

                ReplaceToolbarImage(_btnOpen, ModernTheme.CreateToolbarIcon("open", ModernTheme.TextPrimary, tbIconPx));
                ReplaceToolbarImage(_btnCompress, ModernTheme.CreateToolbarIcon("compress", ModernTheme.TextPrimary, tbIconPx));
                ReplaceToolbarImage(_btnSmartExtract, ModernTheme.CreateToolbarIcon("smart", Color.White, tbIconPx));
                ReplaceToolbarImage(_ddExtract, ModernTheme.CreateToolbarIcon("extract", ModernTheme.TextPrimary, tbIconPx));
                ReplaceToolbarImage(_ddEncoding, ModernTheme.CreateToolbarIcon("encoding", ModernTheme.TextPrimary, tbIconPx));
                ReplaceToolbarImage(_ddOptions, ModernTheme.CreateToolbarIcon("options", ModernTheme.TextPrimary, tbIconPx));

                _navPanel.Padding = ModernTheme.ScalePadding(10, 6, 10, 6, _dpiScale);
                if (_navTable != null && _navTable.ColumnStyles.Count >= 3)
                    _navTable.ColumnStyles[2] = new ColumnStyle(SizeType.Absolute, S(220));

                var oldUpImg = _btnUp.Image;
                _btnUp.Image = ModernTheme.CreateToolbarIcon("up", ModernTheme.TextPrimary, S(16));
                oldUpImg?.Dispose();
                _btnUp.Size = new Size(S(32), S(28));
                _btnClearSearch.Width = S(24);

                _outerSplit.SplitterWidth = S(4);
                _leftSplit.SplitterWidth = S(4);
                try
                {
                    int newOuter = (int)Math.Round(_outerSplit.SplitterDistance * ratio);
                    int minL = Math.Min(S(160), Math.Max(80, _outerSplit.Width / 4));
                    int minR = Math.Min(S(260), Math.Max(120, _outerSplit.Width / 2));
                    _outerSplit.Panel1MinSize = minL;
                    _outerSplit.Panel2MinSize = minR;
                    int maxO = Math.Max(minL, _outerSplit.Width - minR - _outerSplit.SplitterWidth);
                    _outerSplit.SplitterDistance = Clamp(newOuter, minL, maxO);
                }
                catch { }
                try
                {
                    if (!_leftSplit.Panel2Collapsed)
                    {
                        int newLeft = (int)Math.Round(_leftSplit.SplitterDistance * ratio);
                        int minT = Math.Min(S(80), Math.Max(50, _leftSplit.Height / 4));
                        int minB = Math.Min(S(100), Math.Max(60, _leftSplit.Height / 3));
                        _leftSplit.Panel1MinSize = minT;
                        _leftSplit.Panel2MinSize = minB;
                        int maxL = Math.Max(minT, _leftSplit.Height - minB - _leftSplit.SplitterWidth);
                        _leftSplit.SplitterDistance = Clamp(newLeft, minT, maxL);
                    }
                }
                catch { }

                _treeView.ItemHeight = Math.Max(S(26), _treeView.Font.Height + S(8));
                _treeView.Indent = S(18);

                foreach (ColumnHeader col in _listView.Columns)
                {
                    col.Width = Math.Max(S(48), (int)Math.Round(col.Width * ratio));
                }

                _previewPane?.ApplyDpiScale(_dpiScale);
                InitializeImageList();
                PopulateListView();
            }
            finally
            {
                ResumeLayout(true);
            }
        }

        private static void ReplaceToolbarImage(ToolStripItem item, Image newImage)
        {
            if (item == null) return;
            var old = item.Image;
            item.Image = newImage;
            old?.Dispose();
        }

        private void InitializeComponents()
        {
            Text = "Smart7zLauncher";
            AutoScaleMode = AutoScaleMode.Dpi;
            Icon = ModernTheme.GetAppIcon();

            Size = new Size(S(_uiSettings.WindowWidth), S(_uiSettings.WindowHeight));
            if (_uiSettings.WindowMaximized)
                WindowState = FormWindowState.Maximized;
            MinimumSize = new Size(S(680), S(420));
            StartPosition = FormStartPosition.CenterScreen;
            Font = ModernTheme.CreateScaledFont(9.25f, _dpiScale);
            BackColor = ModernTheme.SurfaceAlt;
            ForeColor = ModernTheme.TextPrimary;
            AllowDrop = true;
            KeyPreview = true;

            DragEnter += OnArchiveDragEnter;
            DragDrop += OnArchiveDragDrop;
            KeyDown += OnFormKeyDown;
            FormClosing += OnFormClosingCleanup;
            HandleCreated += (s, e) =>
            {
                ModernTheme.ApplyModernTitleBar(Handle);
                ModernTheme.SetPlaceholderText(_txtSearch, "搜尋檔案...");
            };

            // --- Simplified Top Fluent Toolbar ---
            int tbIconPx = S(20);
            _toolStrip = new ToolStrip
            {
                Dock = DockStyle.Top,
                AutoSize = true,
                GripStyle = ToolStripGripStyle.Hidden,
                Renderer = new FluentToolStripRenderer(),
                BackColor = ModernTheme.Surface,
                Font = Font,
                Padding = ModernTheme.ScalePadding(10, 6, 10, 6, _dpiScale),
                ImageScalingSize = new Size(tbIconPx, tbIconPx),
                CanOverflow = false
            };

            _btnOpen = CreateToolbarButton("開啟", "開啟壓縮檔 (Ctrl+O)", "open", ModernTheme.TextPrimary, false, ToolStripItemDisplayStyle.Image, tbIconPx);
            _btnOpen.Click += (s, e) => PromptOpenArchive();

            _btnCompress = CreateToolbarButton("建立壓縮檔", "建立新壓縮檔 (Ctrl+N)", "compress", ModernTheme.TextPrimary, false, ToolStripItemDisplayStyle.Image, tbIconPx);
            _btnCompress.Click += async (s, e) => await OpenCreateArchiveDialogAsync();

            _btnSmartExtract = CreateToolbarButton("智慧解壓", "自動判斷單一資料夾並修正編碼後解壓", "smart", Color.White, true, ToolStripItemDisplayStyle.ImageAndText, tbIconPx);
            _btnSmartExtract.Font = ModernTheme.CreateScaledFont(9.25f, _dpiScale, FontStyle.Bold);
            _btnSmartExtract.Click += async (s, e) => await RunSmartExtractAsync();

            // Extract Dropdown (Icon-only)
            _ddExtract = new ToolStripDropDownButton()
            {
                ToolTipText = "解壓縮與測試選項",
                Image = ModernTheme.CreateToolbarIcon("extract", ModernTheme.TextPrimary, tbIconPx),
                DisplayStyle = ToolStripItemDisplayStyle.Image,
                Padding = ModernTheme.ScalePadding(6, 4, 6, 4, _dpiScale),
                Margin = ModernTheme.ScalePadding(2, 0, 2, 0, _dpiScale)
            };
            _miSmartExtract = new ToolStripMenuItem("智慧解壓縮（自動判斷資料夾）");
            _miSmartExtract.Click += async (s, e) => await RunSmartExtractAsync();

            _miExtractHere = new ToolStripMenuItem("解壓縮至此處");
            _miExtractHere.Click += (s, e) => RunExtractHere();

            _miExtractNamedFolder = new ToolStripMenuItem("解壓縮至同名資料夾");
            _miExtractNamedFolder.Click += (s, e) => RunExtractToNamedFolder();

            _miExtractAll = new ToolStripMenuItem("解壓縮全部至...");
            _miExtractAll.Click += async (s, e) => await RunExtractToAsync(selectedOnly: false);

            _miExtractSelected = new ToolStripMenuItem("解壓縮選取項目至...");
            _miExtractSelected.Click += async (s, e) => await RunExtractToAsync(selectedOnly: true);

            _miTestArchive = new ToolStripMenuItem("測試壓縮檔完整性");
            _miTestArchive.Click += async (s, e) => await RunTestArchiveAsync();

            _ddExtract.DropDownItems.AddRange(new ToolStripItem[]
            {
                _miSmartExtract,
                _miExtractHere,
                _miExtractNamedFolder,
                new ToolStripSeparator(),
                _miExtractAll,
                _miExtractSelected,
                new ToolStripSeparator(),
                _miTestArchive
            });

            // Encoding Dropdown (Globe icon + ultra-short label)
            _ddEncoding = new ToolStripDropDownButton("自動")
            {
                ToolTipText = "切換檔名編碼",
                Image = ModernTheme.CreateToolbarIcon("encoding", ModernTheme.TextPrimary, tbIconPx),
                DisplayStyle = ToolStripItemDisplayStyle.ImageAndText,
                TextImageRelation = TextImageRelation.ImageBeforeText,
                Padding = ModernTheme.ScalePadding(6, 4, 6, 4, _dpiScale),
                Margin = ModernTheme.ScalePadding(2, 0, 2, 0, _dpiScale)
            };

            for (int i = 0; i < EncodingOptions.Length; i++)
            {
                int idx = i;
                var opt = EncodingOptions[i];
                var item = new ToolStripMenuItem(opt.Label) { Checked = (i == 0) };
                item.Click += async (s, e) =>
                {
                    SelectEncodingOption(idx);
                    if (!_isLoading && !string.IsNullOrEmpty(_currentArchivePath))
                        await LoadArchiveAsync(_currentArchivePath, resetEncodingToAuto: false);
                };
                _encodingMenuItems.Add(item);
                _ddEncoding.DropDownItems.Add(item);
            }

            // Options Dropdown (Icon-only, Right-aligned)
            _ddOptions = new ToolStripDropDownButton()
            {
                ToolTipText = "選項與設定",
                Image = ModernTheme.CreateToolbarIcon("options", ModernTheme.TextPrimary, tbIconPx),
                DisplayStyle = ToolStripItemDisplayStyle.Image,
                Padding = ModernTheme.ScalePadding(6, 4, 6, 4, _dpiScale),
                Margin = ModernTheme.ScalePadding(2, 0, 2, 0, _dpiScale),
                Alignment = ToolStripItemAlignment.Right
            };

            var miCreateArchive = new ToolStripMenuItem("建立新壓縮檔... (Ctrl+N)");
            miCreateArchive.Click += async (s, e) => await OpenCreateArchiveDialogAsync();

            var miPassword = new ToolStripMenuItem("設定壓縮檔密碼...");
            miPassword.Click += async (s, e) => await PromptAndSetPasswordAsync();

            var miPasswordMgr = new ToolStripMenuItem("常用密碼管理...");
            miPasswordMgr.Click += (s, e) =>
            {
                using (var dlg = new PasswordManagerDialog())
                    dlg.ShowDialog(this);
            };

            var miTheme = new ToolStripMenuItem("介面主題");
            foreach (var pair in new[] { Tuple.Create("自動跟隨系統", "Auto"), Tuple.Create("淺色模式", "Light"), Tuple.Create("深色模式", "Dark") })
            {
                string mode = pair.Item2;
                var tItem = new ToolStripMenuItem(pair.Item1) { Checked = string.Equals(_uiSettings.ThemeMode, mode, StringComparison.OrdinalIgnoreCase) };
                tItem.Click += (s, e) => SwitchThemeMode(mode);
                miTheme.DropDownItems.Add(tItem);
            }

            _miViewComment = new ToolStripMenuItem("檢視壓縮檔註解...");
            _miViewComment.Click += (s, e) => ShowArchiveCommentDialog();

            _miTogglePreview = new ToolStripMenuItem("顯示左下預覽窗格 (Ctrl+P)")
            {
                Checked = _previewVisible,
                CheckOnClick = true
            };
            _miTogglePreview.Click += (s, e) => TogglePreviewPane(_miTogglePreview.Checked);

            _miOpenFolderAfter = new ToolStripMenuItem("解壓後自動開啟資料夾")
            {
                Checked = _uiSettings.OpenFolderAfterExtract,
                CheckOnClick = true
            };
            _miOpenFolderAfter.Click += (s, e) =>
            {
                _uiSettings.OpenFolderAfterExtract = _miOpenFolderAfter.Checked;
                _uiSettings.Save();
            };

            var miAssoc = new ToolStripMenuItem("檔案關聯與 Win11 右鍵選單...");
            miAssoc.Click += (s, e) =>
            {
                using (var dlg = new FileAssociationDialog())
                    dlg.ShowDialog(this);
            };

            var miCheck7zUpdate = new ToolStripMenuItem("檢查 7-Zip 更新...");
            miCheck7zUpdate.Click += async (s, e) => await SevenZipUpdateChecker.CheckForUpdateAsync(this, _sevenZip.CliPath, isManual: true);

            _ddOptions.DropDownItems.AddRange(new ToolStripItem[]
            {
                miCreateArchive,
                new ToolStripSeparator(),
                miPassword,
                miPasswordMgr,
                _miViewComment,
                new ToolStripSeparator(),
                miTheme,
                _miTogglePreview,
                _miOpenFolderAfter,
                new ToolStripSeparator(),
                miAssoc,
                miCheck7zUpdate
            });

            _toolStrip.Items.AddRange(new ToolStripItem[]
            {
                _btnOpen,
                _btnCompress,
                new ToolStripSeparator(),
                _btnSmartExtract,
                _ddExtract,
                new ToolStripSeparator(),
                _ddEncoding,
                _ddOptions
            });

            // --- Compact Single-Line Navigation & Search Bar ---
            _navPanel = new Panel
            {
                Dock = DockStyle.Top,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                BackColor = ModernTheme.SurfaceAlt,
                Padding = ModernTheme.ScalePadding(10, 6, 10, 6, _dpiScale)
            };
            _navPanel.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawLine(pen, 0, _navPanel.Height - 1, _navPanel.Width, _navPanel.Height - 1);
            };

            _navTable = new TableLayoutPanel
            {
                Dock = DockStyle.Fill,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                ColumnCount = 3,
                RowCount = 1,
                Margin = new Padding(0),
                Padding = new Padding(0)
            };
            _navTable.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            _navTable.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f));
            _navTable.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, S(220)));
            _navTable.RowStyles.Add(new RowStyle(SizeType.AutoSize));

            _btnUp = new Button
            {
                Text = string.Empty,
                Image = ModernTheme.CreateToolbarIcon("up", ModernTheme.TextPrimary, S(16)),
                ImageAlign = ContentAlignment.MiddleCenter,
                Size = new Size(S(32), S(28)),
                Padding = new Padding(0),
                Margin = ModernTheme.ScalePadding(0, 1, 8, 1, _dpiScale),
                FlatStyle = FlatStyle.Flat,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.TextPrimary,
                Cursor = Cursors.Hand,
                TabStop = false,
                Anchor = AnchorStyles.Left | AnchorStyles.Top | AnchorStyles.Bottom
            };
            _btnUp.FlatAppearance.BorderColor = ModernTheme.Border;
            _btnUp.FlatAppearance.MouseOverBackColor = ModernTheme.AccentSoft;
            _btnUp.Click += (s, e) => NavigateUp();
            _toolTip.SetToolTip(_btnUp, "回上一層 (Backspace)");

            var pathBorder = new Panel
            {
                Dock = DockStyle.Fill,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = new Size(0, S(28)),
                BackColor = ModernTheme.Surface,
                Padding = ModernTheme.ScalePadding(8, 5, 8, 4, _dpiScale),
                Margin = ModernTheme.ScalePadding(0, 1, 8, 1, _dpiScale)
            };
            pathBorder.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawRectangle(pen, 0, 0, pathBorder.Width - 1, pathBorder.Height - 1);
            };
            _txtPath = new TextBox
            {
                Dock = DockStyle.Fill,
                ReadOnly = true,
                BorderStyle = BorderStyle.None,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.TextPrimary
            };
            pathBorder.Controls.Add(_txtPath);

            var searchBorder = new Panel
            {
                Dock = DockStyle.Fill,
                AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink,
                MinimumSize = new Size(0, S(28)),
                BackColor = ModernTheme.Surface,
                Padding = ModernTheme.ScalePadding(8, 5, 4, 4, _dpiScale),
                Margin = ModernTheme.ScalePadding(0, 1, 0, 1, _dpiScale)
            };
            searchBorder.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawRectangle(pen, 0, 0, searchBorder.Width - 1, searchBorder.Height - 1);
            };

            _btnClearSearch = new Button
            {
                Text = "×",
                Dock = DockStyle.Right,
                Width = S(24),
                FlatStyle = FlatStyle.Flat,
                ForeColor = ModernTheme.TextSecondary,
                BackColor = ModernTheme.Surface,
                Cursor = Cursors.Hand,
                Visible = false,
                TabStop = false
            };
            _btnClearSearch.FlatAppearance.BorderSize = 0;
            _btnClearSearch.Click += (s, e) => _txtSearch.Text = string.Empty;

            _txtSearch = new TextBox
            {
                Dock = DockStyle.Fill,
                BorderStyle = BorderStyle.None,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.TextPrimary
            };
            _txtSearch.HandleCreated += (s, e) => ModernTheme.SetPlaceholderText(_txtSearch, "搜尋檔案...");
            _txtSearch.TextChanged += (s, e) =>
            {
                _btnClearSearch.Visible = !string.IsNullOrEmpty(_txtSearch.Text);
                PopulateListView();
            };

            searchBorder.Controls.Add(_txtSearch);
            searchBorder.Controls.Add(_btnClearSearch);

            _navTable.Controls.Add(_btnUp, 0, 0);
            _navTable.Controls.Add(pathBorder, 1, 0);
            _navTable.Controls.Add(searchBorder, 2, 0);
            _navPanel.Controls.Add(_navTable);

            // --- Clean Layout: Left (Top: TreeView, Bottom: PreviewPane) | Right (Full-height ListView) ---
            _outerSplit = new SplitContainer
            {
                Dock = DockStyle.Fill,
                Orientation = Orientation.Vertical,
                SplitterWidth = S(4),
                BackColor = ModernTheme.Border
            };

            _leftSplit = new SplitContainer
            {
                Dock = DockStyle.Fill,
                Orientation = Orientation.Horizontal,
                SplitterWidth = S(4),
                BackColor = ModernTheme.Border
            };
            _leftSplit.Panel2Collapsed = !_previewVisible;

            _treeView = new TreeView
            {
                Dock = DockStyle.Fill,
                BorderStyle = BorderStyle.None,
                HideSelection = false,
                FullRowSelect = true,
                ShowLines = false,
                ItemHeight = Math.Max(S(26), Font.Height + S(8)),
                Indent = S(18),
                ImageList = _imageList,
                BackColor = ModernTheme.SidebarBg,
                ForeColor = ModernTheme.TextPrimary
            };
            _treeView.HandleCreated += (s, e) => ModernTheme.ApplyControlExplorerTheme(_treeView.Handle);
            _treeView.AfterSelect += OnTreeAfterSelect;
            _treeView.ItemDrag += OnTreeViewItemDrag;

            _previewPane = new PreviewPaneControl { Dock = DockStyle.Fill };
            _previewPane.ApplyDpiScale(_dpiScale);
            _previewPane.RequestExternalOpen += async (s, e) => await ActivateSelectedItemAsync();
            _previewPane.RequestPasswordPrompt += async (s, e) => await PromptAndSetPasswordAsync(retryPreviewAfter: true);

            _leftSplit.Panel1.Controls.Add(_treeView);
            _leftSplit.Panel2.Controls.Add(_previewPane);
            _outerSplit.Panel1.Controls.Add(_leftSplit);

            _listView = new ListView
            {
                Dock = DockStyle.Fill,
                View = View.Details,
                FullRowSelect = true,
                MultiSelect = true,
                HideSelection = false,
                AllowDrop = true,
                BorderStyle = BorderStyle.None,
                SmallImageList = _imageList,
                BackColor = ModernTheme.Surface,
                ForeColor = ModernTheme.TextPrimary
            };
            EnableDoubleBuffering(_listView);
            _listView.HandleCreated += (s, e) => ModernTheme.ApplyControlExplorerTheme(_listView.Handle);
            _listView.DragEnter += OnArchiveDragEnter;
            _listView.DragDrop += OnArchiveDragDrop;
            _listView.ItemDrag += OnListViewItemDrag;

            _listView.Columns.Add("名稱", S(320), HorizontalAlignment.Left);
            _listView.Columns.Add("大小", S(96), HorizontalAlignment.Right);
            _listView.Columns.Add("壓縮大小", S(96), HorizontalAlignment.Right);
            _listView.Columns.Add("修改日期", S(148), HorizontalAlignment.Left);
            _listView.Columns.Add("屬性", S(76), HorizontalAlignment.Center);
            _listView.Columns.Add("CRC", S(90), HorizontalAlignment.Center);

            _listView.ColumnClick += OnListColumnClick;
            _listView.ItemActivate += async (s, e) => await ActivateSelectedItemAsync();
            _listView.SelectedIndexChanged += (s, e) =>
            {
                UpdateToolbarState();
                UpdateStatusBar();
                SchedulePreviewUpdate();
            };

            BuildListContextMenu();
            _listView.ContextMenuStrip = _listContextMenu;
            _outerSplit.Panel2.Controls.Add(_listView);

            // --- Status Bar ---
            _statusStrip = new StatusStrip
            {
                Dock = DockStyle.Bottom,
                SizingGrip = true,
                BackColor = ModernTheme.SurfaceAlt,
                Font = Font,
                Padding = ModernTheme.ScalePadding(8, 2, 8, 2, _dpiScale)
            };
            _statusStrip.Paint += (s, e) =>
            {
                using (var pen = new Pen(ModernTheme.Border))
                    e.Graphics.DrawLine(pen, 0, 0, _statusStrip.Width, 0);
            };

            _lblCount = new ToolStripStatusLabel("請點擊「開啟」或直接拖曳壓縮檔至此視窗")
            {
                Spring = true,
                TextAlign = ContentAlignment.MiddleLeft,
                ForeColor = ModernTheme.TextSecondary
            };
            _lblSelection = new ToolStripStatusLabel(string.Empty) { AutoSize = true, ForeColor = ModernTheme.TextSecondary };
            _lblRatio = new ToolStripStatusLabel(string.Empty) { AutoSize = true, ForeColor = ModernTheme.TextSecondary };
            _lblEncoding = new ToolStripStatusLabel("編碼: 自動") { AutoSize = true, ForeColor = ModernTheme.Accent };

            _statusStrip.Items.AddRange(new ToolStripItem[]
            {
                _lblCount,
                new ToolStripStatusLabel("|") { ForeColor = ModernTheme.Border },
                _lblSelection,
                new ToolStripStatusLabel("|") { ForeColor = ModernTheme.Border },
                _lblRatio,
                new ToolStripStatusLabel("|") { ForeColor = ModernTheme.Border },
                _lblEncoding
            });

            Controls.Add(_outerSplit);
            Controls.Add(_navPanel);
            Controls.Add(_toolStrip);
            Controls.Add(_statusStrip);
        }

        private void SelectEncodingOption(int index)
        {
            if (index < 0 || index >= EncodingOptions.Length)
                index = 0;

            _selectedEncodingIndex = index;
            for (int i = 0; i < _encodingMenuItems.Count; i++)
                _encodingMenuItems[i].Checked = (i == index);

            _ddEncoding.Text = EncodingOptions[index].ShortLabel;
        }

        private ToolStripButton CreateToolbarButton(
            string text,
            string tooltip,
            string iconKey,
            Color iconColor,
            bool isPrimary,
            ToolStripItemDisplayStyle displayStyle,
            int iconPx)
        {
            return new ToolStripButton(displayStyle == ToolStripItemDisplayStyle.Image ? string.Empty : text)
            {
                ToolTipText = tooltip,
                Image = ModernTheme.CreateToolbarIcon(iconKey, iconColor, iconPx),
                DisplayStyle = displayStyle,
                TextImageRelation = TextImageRelation.ImageBeforeText,
                Padding = displayStyle == ToolStripItemDisplayStyle.Image
                    ? ModernTheme.ScalePadding(6, 4, 6, 4, _dpiScale)
                    : ModernTheme.ScalePadding(8, 4, 10, 4, _dpiScale),
                Margin = ModernTheme.ScalePadding(2, 0, 2, 0, _dpiScale),
                Tag = isPrimary ? "primary" : null
            };
        }

        private void BuildListContextMenu()
        {
            _listContextMenu = new ContextMenuStrip { Font = Font };

            var miOpen = new ToolStripMenuItem("開啟預覽 / 外部開啟");
            miOpen.Click += async (s, e) => await ActivateSelectedItemAsync();

            var miExtractSelected = new ToolStripMenuItem("解壓選取項目至...");
            miExtractSelected.Click += async (s, e) => await RunExtractToAsync(selectedOnly: true);

            var miRename = new ToolStripMenuItem("重新命名 (F2)");
            miRename.Click += async (s, e) => await RenameSelectedEntryAsync();

            var miDelete = new ToolStripMenuItem("從壓縮檔刪除 (Delete)");
            miDelete.Click += async (s, e) => await DeleteSelectedEntriesAsync();

            var miCopyPath = new ToolStripMenuItem("複製內部路徑");
            miCopyPath.Click += (s, e) =>
            {
                var paths = GetSelectedEntries().Select(x => x.FullPath).ToList();
                if (paths.Count > 0)
                {
                    try { Clipboard.SetText(string.Join(Environment.NewLine, paths)); } catch { }
                }
            };

            var miSelectAll = new ToolStripMenuItem("全選");
            miSelectAll.Click += (s, e) =>
            {
                foreach (ListViewItem item in _listView.Items)
                    item.Selected = true;
            };

            _listContextMenu.Items.AddRange(new ToolStripItem[]
            {
                miOpen,
                miExtractSelected,
                new ToolStripSeparator(),
                miRename,
                miDelete,
                new ToolStripSeparator(),
                miCopyPath,
                miSelectAll
            });

            _listContextMenu.Opening += (s, e) =>
            {
                bool hasArchive = !string.IsNullOrEmpty(_currentArchivePath);
                bool hasSelection = _listView.SelectedItems.Count > 0;
                miOpen.Enabled = hasSelection;
                miExtractSelected.Enabled = hasSelection && hasArchive;
                miRename.Enabled = hasArchive && _listView.SelectedItems.Count == 1;
                miDelete.Enabled = hasSelection && hasArchive;
                miCopyPath.Enabled = hasSelection;
                miSelectAll.Enabled = _listView.Items.Count > 0;
            };
        }

        private void ApplyExplorerTheme()
        {
            ModernTheme.ApplyControlExplorerTheme(_treeView.Handle);
            ModernTheme.ApplyControlExplorerTheme(_listView.Handle);
        }

        private void SwitchThemeMode(string mode)
        {
            _uiSettings.ThemeMode = mode;
            _uiSettings.Save();

            DialogResult reply = MessageBox.Show(
                this,
                "介面主題設定已儲存，是否立即重新啟動 Smart7zLauncher 以套用新主題？",
                "切換介面主題",
                MessageBoxButtons.YesNo,
                MessageBoxIcon.Information);

            if (reply == DialogResult.Yes)
            {
                string args = string.IsNullOrEmpty(_currentArchivePath)
                    ? string.Empty
                    : $"--view \"{_currentArchivePath}\"";
                Process.Start(new ProcessStartInfo
                {
                    FileName = Application.ExecutablePath,
                    Arguments = args,
                    UseShellExecute = true
                });
                Close();
            }
        }

        private static void EnableDoubleBuffering(Control control)
        {
            try
            {
                PropertyInfo pi = control.GetType().GetProperty("DoubleBuffered", BindingFlags.Instance | BindingFlags.NonPublic);
                pi?.SetValue(control, true, null);
            }
            catch
            {
            }
        }

        private void TogglePreviewPane(bool visible)
        {
            _previewVisible = visible;
            _miTogglePreview.Checked = visible;
            _leftSplit.Panel2Collapsed = !visible;
            if (visible)
            {
                var _ = UpdatePreviewForCurrentSelectionAsync(autoPromptPassword: false);
            }
        }

        private void SchedulePreviewUpdate()
        {
            if (!_previewVisible)
                return;

            _previewDebounceTimer.Stop();
            _previewDebounceTimer.Start();
        }

        public async Task UpdatePreviewForCurrentSelectionAsync(bool autoPromptPassword = false)
        {
            if (!_previewVisible)
                return;

            _previewCts?.Cancel();
            _previewCts?.Dispose();
            _previewCts = new CancellationTokenSource();
            var token = _previewCts.Token;

            var selected = GetSelectedEntries();
            if (string.IsNullOrEmpty(_currentArchivePath) || selected.Count == 0)
            {
                _previewPane.ShowEmpty("選取檔案以即時預覽內容");
                return;
            }

            if (selected.Count > 1)
            {
                long totalSize = selected.Where(e => !e.IsDirectory).Sum(e => e.Size);
                _previewPane.ShowEmpty($"已選取 {selected.Count} 個項目\n總大小：{SevenZipService.FormatBytes(totalSize)}");
                return;
            }

            var entry = selected[0];
            if (entry.IsDirectory)
            {
                _previewPane.ShowFolderSummary(entry, _allEntries);
                return;
            }

            // Auto-prompt for password when clicking an encrypted file
            if (autoPromptPassword && entry.IsEncrypted && string.IsNullOrEmpty(_currentPassword) &&
                !string.Equals(_lastCancelledEncryptedEntry, entry.FullPath, StringComparison.OrdinalIgnoreCase))
            {
                string input = ShowPasswordDialog("輸入壓縮檔密碼", $"請輸入密碼以預覽或開啟：");
                if (!string.IsNullOrEmpty(input))
                {
                    _currentPassword = input;
                    _lastCancelledEncryptedEntry = null;
                }
                else
                {
                    _lastCancelledEncryptedEntry = entry.FullPath;
                }
            }

            await _previewPane.ShowEntryAsync(
                _sevenZip,
                _currentArchivePath,
                entry,
                _previewTempRoot,
                _activeMcpArg,
                _currentPassword,
                token);

            if (entry.IsEncrypted && _previewPane.LastExtractionFailed && !string.IsNullOrEmpty(_currentPassword))
            {
                _currentPassword = null;
            }
        }

        public async Task LoadArchiveAsync(string archivePath, bool resetEncodingToAuto)
        {
            if (string.IsNullOrWhiteSpace(archivePath) || !File.Exists(archivePath))
                return;

            if (_currentArchivePath != null && !string.Equals(_currentArchivePath, archivePath, StringComparison.OrdinalIgnoreCase))
            {
                _currentPassword = null;
                _lastCancelledEncryptedEntry = null;
                _currentFolder = string.Empty;
                _txtSearch.Text = string.Empty;
            }

            _currentArchivePath = Path.GetFullPath(archivePath);

            if (resetEncodingToAuto)
            {
                SelectEncodingOption(0);
            }

            var selectedOption = EncodingOptions[_selectedEncodingIndex];
            _lblCount.Text = "正在讀取壓縮檔內容...";
            _isLoading = true;
            Cursor = Cursors.WaitCursor;
            UpdateToolbarState();

            string mcpArg;
            ArchiveListResult result;
            try
            {
                string pathCopy = _currentArchivePath;
                string pwdCopy = _currentPassword;

                // Reuse in-flight speculative preload task if it matches this archive
                Task<Tuple<string, ArchiveListResult>> pendingPreload = null;
                if (selectedOption.IsAuto && string.IsNullOrEmpty(pwdCopy) && _preloadTask != null &&
                    string.Equals(_preloadArchivePath, pathCopy, StringComparison.OrdinalIgnoreCase))
                {
                    pendingPreload = _preloadTask;
                    _preloadTask = null;
                    _preloadArchivePath = null;
                }

                if (pendingPreload != null)
                {
                    var preloaded = await pendingPreload;
                    mcpArg = preloaded.Item1;
                    result = preloaded.Item2;
                }
                else
                {
                    var fetched = await Task.Run(() =>
                    {
                        string resolvedMcp;
                        ArchiveListResult fastRes;
                        if (ZipEncodingDetector.TryFastListZipEntries(pathCopy, selectedOption.IsAuto, selectedOption.McpArg, out resolvedMcp, out fastRes))
                        {
                            return Tuple.Create(resolvedMcp, fastRes);
                        }

                        resolvedMcp = selectedOption.IsAuto
                            ? (_sevenZip.SupportsMcp ? ZipEncodingDetector.DetectMcpArgument(pathCopy) : null)
                            : selectedOption.McpArg;
                        var listRes = SevenZipService.ListArchiveEntries(_sevenZip, pathCopy, resolvedMcp, pwdCopy);
                        return Tuple.Create(resolvedMcp, listRes);
                    });
                    mcpArg = fetched.Item1;
                    result = fetched.Item2;
                }
            }
            finally
            {
                _isLoading = false;
                Cursor = Cursors.Default;
            }

            _activeMcpArg = mcpArg;
            _lblEncoding.Text = selectedOption.IsAuto
                ? (string.IsNullOrEmpty(mcpArg) ? "UTF-8" : $"自動 {mcpArg.Replace("-mcp=", "CP")}")
                : selectedOption.ShortLabel;

            if (result.RequiresPassword)
            {
                if (string.IsNullOrEmpty(_currentPassword))
                {
                    string savedMatch = await Task.Run(() => PasswordManager.TryFindWorkingPassword(_sevenZip, _currentArchivePath, _activeMcpArg));
                    if (!string.IsNullOrEmpty(savedMatch))
                    {
                        _currentPassword = savedMatch;
                        await LoadArchiveAsync(_currentArchivePath, resetEncodingToAuto: false);
                        return;
                    }
                }

                _lblCount.Text = result.ErrorMessage;
                string input = ShowPasswordDialog("輸入壓縮檔密碼", result.ErrorMessage);
                if (input != null)
                {
                    _currentPassword = input;
                    await LoadArchiveAsync(_currentArchivePath, resetEncodingToAuto: false);
                    return;
                }

                _allEntries.Clear();
                _entriesByParent.Clear();
                PopulateTreeView();
                PopulateListView();
                _previewPane.ShowEmpty(result.ErrorMessage);
                UpdateToolbarState();
                UpdateStatusBar();
                return;
            }

            if (!result.Success)
            {
                _allEntries.Clear();
                _entriesByParent.Clear();
                PopulateTreeView();
                PopulateListView();
                _previewPane.ShowEmpty("無法讀取壓縮檔內容");
                _lblCount.Text = result.ErrorMessage;
                MessageBox.Show(this, result.ErrorMessage, "無法讀取壓縮檔", MessageBoxButtons.OK, MessageBoxIcon.Error);
                UpdateToolbarState();
                return;
            }

            _allEntries = result.Entries;
            _entriesByParent = result.EntriesByParent ?? new Dictionary<string, List<ArchiveEntry>>(StringComparer.OrdinalIgnoreCase);
            Text = $"{Path.GetFileName(_currentArchivePath)} - Smart7zLauncher";

            if (!string.IsNullOrEmpty(_currentFolder) &&
                !_allEntries.Any(e => e.IsDirectory && string.Equals(e.FullPath, _currentFolder, StringComparison.OrdinalIgnoreCase)))
            {
                _currentFolder = string.Empty;
            }

            PopulateTreeView();
            PopulateListView();
            _previewPane.ShowEmpty("選取檔案以即時預覽內容");
            UpdateToolbarState();
            UpdateStatusBar();
        }

        private void PopulateTreeView()
        {
            _suppressTreeSelection = true;
            _treeView.BeginUpdate();
            _treeView.Nodes.Clear();

            if (!string.IsNullOrEmpty(_currentArchivePath))
            {
                var root = new TreeNode(Path.GetFileName(_currentArchivePath))
                {
                    Tag = string.Empty,
                    ImageKey = "archive",
                    SelectedImageKey = "archive"
                };

                var nodeMap = new Dictionary<string, TreeNode>(StringComparer.OrdinalIgnoreCase)
                {
                    [string.Empty] = root
                };

                var dirs = _allEntries
                    .Where(e => e.IsDirectory)
                    .OrderBy(e => e.FullPath, StringComparer.OrdinalIgnoreCase)
                    .ToList();

                foreach (var dir in dirs)
                {
                    TreeNode parentNode;
                    if (!nodeMap.TryGetValue(dir.ParentPath ?? string.Empty, out parentNode))
                        parentNode = root;

                    var node = new TreeNode(dir.Name)
                    {
                        Tag = dir.FullPath,
                        ImageKey = "folder",
                        SelectedImageKey = "folder"
                    };
                    parentNode.Nodes.Add(node);
                    nodeMap[dir.FullPath] = node;
                }

                _treeView.Nodes.Add(root);
                root.Expand();

                TreeNode selectedNode;
                if (nodeMap.TryGetValue(_currentFolder ?? string.Empty, out selectedNode))
                {
                    _treeView.SelectedNode = selectedNode;
                }
            }

            _treeView.EndUpdate();
            _suppressTreeSelection = false;
        }

        private void PopulateListView()
        {
            _listView.BeginUpdate();
            _listView.Items.Clear();

            if (string.IsNullOrEmpty(_currentArchivePath))
            {
                _txtPath.Text = string.Empty;
                _listView.EndUpdate();
                return;
            }

            string query = _txtSearch.Text.Trim();
            IEnumerable<ArchiveEntry> items;

            if (!string.IsNullOrEmpty(query))
            {
                _txtPath.Text = $"{Path.GetFileName(_currentArchivePath)}  [搜尋: {query}]";
                items = _allEntries.Where(e =>
                    e.Name.IndexOf(query, StringComparison.OrdinalIgnoreCase) >= 0 ||
                    e.FullPath.IndexOf(query, StringComparison.OrdinalIgnoreCase) >= 0);
            }
            else
            {
                _txtPath.Text = string.IsNullOrEmpty(_currentFolder)
                    ? Path.GetFileName(_currentArchivePath)
                    : $"{Path.GetFileName(_currentArchivePath)} \\ {_currentFolder}";

                List<ArchiveEntry> bucket;
                if (_entriesByParent.TryGetValue(_currentFolder ?? string.Empty, out bucket))
                    items = bucket;
                else
                    items = Enumerable.Empty<ArchiveEntry>();
            }

            var sortedItems = items.ToList();
            sortedItems.Sort(CompareEntries);

            bool needsAsyncIcons = false;
            var batch = new ListViewItem[sortedItems.Count];
            for (int i = 0; i < sortedItems.Count; i++)
            {
                var entry = sortedItems[i];
                string displayName = string.IsNullOrEmpty(query) ? entry.Name : entry.FullPath;
                if (!entry.IsDirectory && entry.IsEncrypted)
                    displayName += " *";

                string imgKey;
                if (!FileIconProvider.TryGetCachedImageKey(_imageList, entry, out imgKey))
                    needsAsyncIcons = true;

                var lvi = new ListViewItem(displayName)
                {
                    Tag = entry,
                    ImageKey = imgKey
                };

                lvi.SubItems.Add(entry.IsDirectory ? string.Empty : SevenZipService.FormatBytes(entry.Size));
                lvi.SubItems.Add(entry.IsDirectory ? string.Empty : SevenZipService.FormatBytes(entry.PackedSize));
                lvi.SubItems.Add(entry.Modified ?? string.Empty);
                lvi.SubItems.Add(entry.IsDirectory ? "資料夾" : (entry.IsEncrypted ? $"{entry.Attributes} *" : entry.Attributes));
                lvi.SubItems.Add(entry.IsDirectory ? string.Empty : (entry.Crc ?? string.Empty));

                batch[i] = lvi;
            }

            if (batch.Length > 0)
                _listView.Items.AddRange(batch);

            _listView.EndUpdate();
            UpdateToolbarState();
            UpdateStatusBar();

            if (needsAsyncIcons)
            {
                HydrateVisibleIconsAsync(sortedItems);
            }
        }

        private async void HydrateVisibleIconsAsync(List<ArchiveEntry> visibleEntries)
        {
            _iconLoadCts?.Cancel();
            _iconLoadCts?.Dispose();
            _iconLoadCts = new CancellationTokenSource();
            var token = _iconLoadCts.Token;

            bool loaded;
            try
            {
                loaded = await FileIconProvider.PreloadExtensionIconsAsync(visibleEntries, _imageList.ImageSize.Width, token);
            }
            catch
            {
                return;
            }

            if (!loaded || token.IsCancellationRequested || IsDisposed || !IsHandleCreated)
                return;

            _listView.BeginUpdate();
            try
            {
                foreach (ListViewItem item in _listView.Items)
                {
                    var entry = item.Tag as ArchiveEntry;
                    if (entry == null || entry.IsDirectory)
                        continue;

                    string key;
                    if (FileIconProvider.TryGetCachedImageKey(_imageList, entry, out key))
                    {
                        item.ImageKey = key;
                        int idx = _imageList.Images.IndexOfKey(key);
                        if (idx >= 0)
                            item.ImageIndex = idx;
                    }
                }
            }
            finally
            {
                _listView.EndUpdate();
                _listView.Invalidate();
            }
        }

        private int CompareEntries(ArchiveEntry x, ArchiveEntry y)
        {
            if (x.IsDirectory != y.IsDirectory)
                return x.IsDirectory ? -1 : 1;

            int result;
            switch (_sorter.ColumnIndex)
            {
                case 1: result = x.Size.CompareTo(y.Size); break;
                case 2: result = x.PackedSize.CompareTo(y.PackedSize); break;
                case 3: result = string.Compare(x.Modified, y.Modified, StringComparison.OrdinalIgnoreCase); break;
                case 4: result = string.Compare(x.Attributes, y.Attributes, StringComparison.OrdinalIgnoreCase); break;
                case 5: result = string.Compare(x.Crc, y.Crc, StringComparison.OrdinalIgnoreCase); break;
                default: result = string.Compare(x.Name, y.Name, StringComparison.OrdinalIgnoreCase); break;
            }
            return _sorter.Order == SortOrder.Descending ? -result : result;
        }

        private static string GetEntryIconKey(ArchiveEntry entry)
        {
            if (entry.IsDirectory) return "folder";
            if (entry.IsEncrypted) return "locked";
            string ext = Path.GetExtension(entry.Name);
            if (ImageExtensions.Contains(ext)) return "image";
            if (TextExtensions.Contains(ext)) return "text";
            return "file";
        }

        private void OnTreeAfterSelect(object sender, TreeViewEventArgs e)
        {
            if (_suppressTreeSelection || e.Node == null)
                return;

            string folderPath = e.Node.Tag as string ?? string.Empty;
            if (!string.Equals(_currentFolder, folderPath, StringComparison.OrdinalIgnoreCase))
            {
                _currentFolder = folderPath;
                if (!string.IsNullOrEmpty(_txtSearch.Text))
                    _txtSearch.Text = string.Empty;
                else
                    PopulateListView();

                if (string.IsNullOrEmpty(_currentFolder))
                {
                    _previewPane.ShowEmpty("選取檔案以即時預覽內容");
                }
                else
                {
                    var dirEntry = _allEntries.FirstOrDefault(x => x.IsDirectory && string.Equals(x.FullPath, _currentFolder, StringComparison.OrdinalIgnoreCase));
                    if (dirEntry != null)
                        _previewPane.ShowFolderSummary(dirEntry, _allEntries);
                }
            }
        }

        private void OnListColumnClick(object sender, ColumnClickEventArgs e)
        {
            if (_sorter.ColumnIndex == e.Column)
            {
                _sorter.Order = _sorter.Order == SortOrder.Ascending ? SortOrder.Descending : SortOrder.Ascending;
            }
            else
            {
                _sorter.ColumnIndex = e.Column;
                _sorter.Order = SortOrder.Ascending;
            }

            PopulateListView();
        }

        private async Task ActivateSelectedItemAsync()
        {
            var entry = GetSelectedEntries().FirstOrDefault();
            if (entry == null)
                return;

            if (entry.IsDirectory)
            {
                _currentFolder = entry.FullPath;
                if (!string.IsNullOrEmpty(_txtSearch.Text))
                    _txtSearch.Text = string.Empty;
                else
                    PopulateListView();

                SelectTreeNodeByPath(_currentFolder);
                return;
            }

            if (string.IsNullOrEmpty(_currentArchivePath))
                return;

            if (entry.IsEncrypted && string.IsNullOrEmpty(_currentPassword))
            {
                string savedMatch = await Task.Run(() => PasswordManager.TryFindWorkingPassword(_sevenZip, _currentArchivePath, _activeMcpArg, entry.FullPath));
                if (!string.IsNullOrEmpty(savedMatch))
                {
                    _currentPassword = savedMatch;
                    _lastCancelledEncryptedEntry = null;
                }
                else
                {
                    string input = ShowPasswordDialog("輸入壓縮檔密碼", "請輸入密碼以開啟：");
                    if (string.IsNullOrEmpty(input))
                        return;

                    _currentPassword = input;
                    _lastCancelledEncryptedEntry = null;
                }
            }

            _lblCount.Text = $"正在準備外部開啟: {entry.Name} ...";
            Cursor = Cursors.WaitCursor;
            string extractedPath;
            try
            {
                string archiveCopy = _currentArchivePath;
                string entryCopy = entry.FullPath;
                string tempCopy = _previewTempRoot;
                string mcpCopy = _activeMcpArg;
                string pwdCopy = _currentPassword;

                extractedPath = await Task.Run(() =>
                    SevenZipService.ExtractSingleToTemp(_sevenZip, archiveCopy, entryCopy, tempCopy, mcpCopy, pwdCopy, entry.Size));
            }
            finally
            {
                Cursor = Cursors.Default;
                UpdateStatusBar();
            }

            if (string.IsNullOrEmpty(extractedPath) || !File.Exists(extractedPath))
            {
                if (entry.IsEncrypted)
                {
                    _currentPassword = null;
                    string retry = ShowPasswordDialog("密碼錯誤", $"無法解密「{entry.Name}」，請重新輸入密碼：");
                    if (!string.IsNullOrEmpty(retry))
                    {
                        _currentPassword = retry;
                        await ActivateSelectedItemAsync();
                    }
                    return;
                }

                MessageBox.Show(this, $"無法開啟檔案：{entry.Name}", "開啟失敗", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            if (entry.IsEncrypted && !string.IsNullOrEmpty(_currentPassword) && _previewVisible)
            {
                var _ = UpdatePreviewForCurrentSelectionAsync(autoPromptPassword: false);
            }

            // Nested archive (ZIP inside ZIP, etc.) -> open directly in a new Smart7zLauncher viewer window
            string ext = Path.GetExtension(extractedPath);
            if (!string.IsNullOrEmpty(ext) &&
                FileAssociationManager.SupportedExtensions.Contains(ext, StringComparer.OrdinalIgnoreCase))
            {
                try
                {
                    Process.Start(new ProcessStartInfo
                    {
                        FileName = Application.ExecutablePath,
                        Arguments = $"--view \"{extractedPath}\"",
                        UseShellExecute = true
                    });
                    return;
                }
                catch
                {
                }
            }

            try
            {
                Process.Start(new ProcessStartInfo
                {
                    FileName = extractedPath,
                    UseShellExecute = true
                });
            }
            catch (Exception ex)
            {
                MessageBox.Show(this, $"無法開啟檔案：\n{ex.Message}", "開啟失敗", MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        private void NavigateUp()
        {
            if (string.IsNullOrEmpty(_currentArchivePath) || string.IsNullOrEmpty(_currentFolder))
                return;

            int idx = _currentFolder.LastIndexOf('\\');
            _currentFolder = idx > 0 ? _currentFolder.Substring(0, idx) : string.Empty;
            PopulateListView();
            SelectTreeNodeByPath(_currentFolder);
        }

        private void SelectTreeNodeByPath(string path)
        {
            if (_treeView.Nodes.Count == 0)
                return;

            TreeNode found = FindNodeByTag(_treeView.Nodes[0], path ?? string.Empty);
            if (found != null)
            {
                _suppressTreeSelection = true;
                _treeView.SelectedNode = found;
                found.EnsureVisible();
                _suppressTreeSelection = false;
            }
        }

        private static TreeNode FindNodeByTag(TreeNode node, string targetPath)
        {
            string tag = node.Tag as string ?? string.Empty;
            if (string.Equals(tag, targetPath, StringComparison.OrdinalIgnoreCase))
                return node;

            foreach (TreeNode child in node.Nodes)
            {
                TreeNode found = FindNodeByTag(child, targetPath);
                if (found != null)
                    return found;
            }

            return null;
        }

        private void PromptOpenArchive()
        {
            using (var ofd = new OpenFileDialog())
            {
                ofd.Title = "開啟壓縮檔";
                ofd.Filter = "壓縮檔|*.zip;*.7z;*.rar;*.tar;*.gz;*.xz;*.bz2;*.iso|所有檔案|*.*";
                if (ofd.ShowDialog(this) == DialogResult.OK)
                {
                    var _ = LoadArchiveAsync(ofd.FileName, resetEncodingToAuto: true);
                }
            }
        }

        private void RunExtractHere()
        {
            if (string.IsNullOrEmpty(_currentArchivePath)) return;
            long totalSize = _allEntries.Where(e => !e.IsDirectory).Sum(e => e.Size);
            SevenZipService.ExtractHere(_sevenZip, _currentArchivePath, _activeMcpArg, _currentPassword, this, totalSize);
            UpdateStatusBar();
        }

        private void RunExtractToNamedFolder()
        {
            if (string.IsNullOrEmpty(_currentArchivePath)) return;
            long totalSize = _allEntries.Where(e => !e.IsDirectory).Sum(e => e.Size);
            SevenZipService.ExtractToNamedFolder(_sevenZip, _currentArchivePath, _activeMcpArg, _currentPassword, this, totalSize);
            UpdateStatusBar();
        }

        private async Task RenameSelectedEntryAsync()
        {
            if (string.IsNullOrEmpty(_currentArchivePath)) return;
            var entry = GetSelectedEntries().FirstOrDefault();
            if (entry == null) return;

            string newName = ShowTextInputDialog("重新命名", "請輸入新的名稱：", entry.Name);
            if (string.IsNullOrWhiteSpace(newName) || string.Equals(newName, entry.Name, StringComparison.Ordinal))
                return;

            string newPath = string.IsNullOrEmpty(entry.ParentPath)
                ? newName.Trim()
                : entry.ParentPath + "\\" + newName.Trim();

            string err;
            int rc = SevenZipService.RenameEntryInArchive(_sevenZip, _currentArchivePath, entry.FullPath, newPath, _activeMcpArg, _currentPassword, out err, this);
            if (rc != 0 && !string.IsNullOrEmpty(err))
            {
                MessageBox.Show(this, err, "重新命名失敗", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            await LoadArchiveAsync(_currentArchivePath, resetEncodingToAuto: false);
        }

        private async Task DeleteSelectedEntriesAsync()
        {
            if (string.IsNullOrEmpty(_currentArchivePath)) return;
            var selected = GetSelectedEntries();
            if (selected.Count == 0) return;

            string prompt = selected.Count == 1
                ? $"確定要從壓縮檔中刪除「{selected[0].Name}」嗎？"
                : $"確定要從壓縮檔中刪除這 {selected.Count} 個項目嗎？";

            if (MessageBox.Show(this, prompt, "確認刪除", MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.Yes)
                return;

            string err;
            int rc = SevenZipService.DeleteEntriesFromArchive(
                _sevenZip,
                _currentArchivePath,
                selected.Select(x => x.FullPath),
                _activeMcpArg,
                _currentPassword,
                out err,
                this);

            if (rc != 0 && !string.IsNullOrEmpty(err))
            {
                MessageBox.Show(this, err, "刪除失敗", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            await LoadArchiveAsync(_currentArchivePath, resetEncodingToAuto: false);
        }

        private void ShowArchiveCommentDialog()
        {
            if (string.IsNullOrEmpty(_currentArchivePath)) return;
            string comment = SevenZipService.ReadArchiveComment(_sevenZip, _currentArchivePath, _activeMcpArg, _currentPassword);

            using (var dlg = new Form())
            {
                dlg.Text = "壓縮檔註解 - " + Path.GetFileName(_currentArchivePath);
                dlg.AutoScaleMode = AutoScaleMode.Dpi;
                dlg.Size = new Size(S(480), S(320));
                dlg.MinimumSize = new Size(S(340), S(220));
                dlg.StartPosition = FormStartPosition.CenterParent;
                dlg.Font = Font;
                dlg.BackColor = ModernTheme.Surface;
                dlg.ForeColor = ModernTheme.TextPrimary;
                dlg.Padding = ModernTheme.ScalePadding(12, _dpiScale);
                dlg.HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(dlg.Handle);
                dlg.Shown += (s, e) => ModernTheme.ClampFormToWorkingArea(dlg);

                var txt = new TextBox
                {
                    Dock = DockStyle.Fill,
                    Multiline = true,
                    ReadOnly = true,
                    ScrollBars = ScrollBars.Vertical,
                    BackColor = ModernTheme.SidebarBg,
                    ForeColor = ModernTheme.TextPrimary,
                    Text = string.IsNullOrWhiteSpace(comment) ? "（此壓縮檔沒有註解）" : comment
                };
                dlg.Controls.Add(txt);
                dlg.ShowDialog(this);
            }
        }

        private async Task OpenCreateArchiveDialogAsync()
        {
            using (var dlg = new CreateArchiveDialog(_sevenZip))
            {
                if (dlg.ShowDialog(this) == DialogResult.OK &&
                    !string.IsNullOrEmpty(dlg.CreatedArchivePath) &&
                    File.Exists(dlg.CreatedArchivePath))
                {
                    await LoadArchiveAsync(dlg.CreatedArchivePath, resetEncodingToAuto: true);
                }
            }
        }

        private string ShowTextInputDialog(string title, string prompt, string initialValue)
        {
            using (var dlg = new Form())
            {
                dlg.Text = title;
                dlg.AutoScaleMode = AutoScaleMode.Dpi;
                dlg.AutoSize = true;
                dlg.AutoSizeMode = AutoSizeMode.GrowAndShrink;
                dlg.MinimumSize = new Size(S(380), 0);
                dlg.FormBorderStyle = FormBorderStyle.FixedDialog;
                dlg.StartPosition = FormStartPosition.CenterParent;
                dlg.MaximizeBox = false;
                dlg.MinimizeBox = false;
                dlg.Font = Font;
                dlg.BackColor = ModernTheme.Surface;
                dlg.ForeColor = ModernTheme.TextPrimary;
                dlg.Padding = ModernTheme.ScalePadding(18, _dpiScale);
                dlg.HandleCreated += (s, e) => ModernTheme.ApplyModernTitleBar(dlg.Handle);
                dlg.Shown += (s, e) => ModernTheme.ClampFormToWorkingArea(dlg);

                var panel = new TableLayoutPanel { ColumnCount = 1, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, Dock = DockStyle.Fill };
                var lbl = new Label { Text = prompt, AutoSize = true, MaximumSize = new Size(S(360), 0), Margin = ModernTheme.ScalePadding(0, 0, 0, 8, _dpiScale) };
                var txt = new TextBox { Width = S(350), Text = initialValue ?? string.Empty, Margin = ModernTheme.ScalePadding(0, 0, 0, 12, _dpiScale) };
                var row = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, AutoSize = true, Dock = DockStyle.Fill };
                var btnCancel = new Button { Text = "取消", DialogResult = DialogResult.Cancel, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, MinimumSize = new Size(S(76), S(30)), Padding = ModernTheme.ScalePadding(10, 2, 10, 2, _dpiScale), FlatStyle = FlatStyle.Flat, BackColor = ModernTheme.SurfaceAlt, ForeColor = ModernTheme.TextPrimary };
                btnCancel.FlatAppearance.BorderColor = ModernTheme.Border;
                var btnOk = new Button { Text = "確定", DialogResult = DialogResult.OK, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, MinimumSize = new Size(S(76), S(30)), Padding = ModernTheme.ScalePadding(10, 2, 10, 2, _dpiScale), BackColor = ModernTheme.Accent, ForeColor = Color.White, FlatStyle = FlatStyle.Flat, Margin = ModernTheme.ScalePadding(0, 0, 8, 0, _dpiScale) };
                btnOk.FlatAppearance.BorderSize = 0;
                row.Controls.Add(btnCancel); row.Controls.Add(btnOk);
                panel.Controls.Add(lbl); panel.Controls.Add(txt); panel.Controls.Add(row);
                dlg.Controls.Add(panel);
                dlg.AcceptButton = btnOk; dlg.CancelButton = btnCancel;
                return dlg.ShowDialog(this) == DialogResult.OK ? txt.Text : null;
            }
        }

        private Task RunSmartExtractAsync()
        {
            if (string.IsNullOrEmpty(_currentArchivePath))
                return Task.CompletedTask;

            _lblCount.Text = "正在執行智慧解壓縮...";
            SevenZipService.SmartExtract(_sevenZip, _currentArchivePath, _activeMcpArg, deleteAfter: false, password: _currentPassword, owner: this);
            UpdateStatusBar();
            return Task.CompletedTask;
        }

        private Task RunExtractToAsync(bool selectedOnly)
        {
            if (string.IsNullOrEmpty(_currentArchivePath))
                return Task.CompletedTask;

            List<string> selectedPaths = null;
            if (selectedOnly)
            {
                selectedPaths = GetSelectedEntries().Select(e => e.FullPath).ToList();
                if (selectedPaths.Count == 0)
                {
                    MessageBox.Show(this, "請先選取要解壓縮的檔案或資料夾。", "提示", MessageBoxButtons.OK, MessageBoxIcon.Information);
                    return Task.CompletedTask;
                }
            }

            using (var fbd = new FolderBrowserDialog())
            {
                fbd.Description = selectedOnly ? "選擇選取項目的解壓目標資料夾" : "選擇解壓目標資料夾";
                fbd.SelectedPath = Path.GetDirectoryName(_currentArchivePath) ?? string.Empty;
                if (fbd.ShowDialog(this) != DialogResult.OK)
                    return Task.CompletedTask;

                _lblCount.Text = "正在解壓縮...";
                SevenZipService.ExtractTo(_sevenZip, _currentArchivePath, fbd.SelectedPath, _activeMcpArg, selectedPaths, _currentPassword, owner: this);
                UpdateStatusBar();
            }

            return Task.CompletedTask;
        }

        private Task RunTestArchiveAsync()
        {
            if (string.IsNullOrEmpty(_currentArchivePath))
                return Task.CompletedTask;

            _lblCount.Text = "正在測試壓縮檔完整性...";
            SevenZipService.TestArchive(_sevenZip, _currentArchivePath, _activeMcpArg, _currentPassword, owner: this);
            UpdateStatusBar();
            return Task.CompletedTask;
        }

        private async Task PromptAndSetPasswordAsync(bool retryPreviewAfter = false)
        {
            string input = ShowPasswordDialog("設定密碼", "請輸入壓縮檔密碼（留空可清除已設定密碼）：", _currentPassword);
            if (input == null)
                return;

            _currentPassword = string.IsNullOrEmpty(input) ? null : input;
            _lastCancelledEncryptedEntry = null;

            if (!string.IsNullOrEmpty(_currentArchivePath))
            {
                if (retryPreviewAfter && _listView.SelectedItems.Count == 1)
                {
                    await UpdatePreviewForCurrentSelectionAsync(autoPromptPassword: false);
                }
                else
                {
                    await LoadArchiveAsync(_currentArchivePath, resetEncodingToAuto: false);
                }
            }
        }

        private string ShowPasswordDialog(string title, string prompt, string initialValue = null)
        {
            return ExtractionProgressDialog.ShowFluentPasswordDialog(this, title, prompt, initialValue);
        }

        private void UpdateToolbarState()
        {
            bool hasArchive = !string.IsNullOrEmpty(_currentArchivePath) && !_isLoading;
            bool hasSelection = hasArchive && _listView.SelectedItems.Count > 0;

            _btnOpen.Enabled = !_isLoading;
            _btnCompress.Enabled = !_isLoading;
            _btnSmartExtract.Enabled = hasArchive;
            _ddExtract.Enabled = hasArchive;
            _miSmartExtract.Enabled = hasArchive;
            _miExtractHere.Enabled = hasArchive;
            _miExtractNamedFolder.Enabled = hasArchive;
            _miExtractAll.Enabled = hasArchive;
            _miExtractSelected.Enabled = hasSelection;
            _miTestArchive.Enabled = hasArchive;
            _miViewComment.Enabled = hasArchive;
            _ddEncoding.Enabled = !_isLoading;
            _ddOptions.Enabled = !_isLoading;
            _btnUp.Enabled = hasArchive && !string.IsNullOrEmpty(_currentFolder);
        }

        private void UpdateStatusBar()
        {
            if (string.IsNullOrEmpty(_currentArchivePath))
            {
                _lblCount.Text = "請點擊「開啟」或直接拖曳壓縮檔至此視窗";
                _lblSelection.Text = "未選取";
                _lblRatio.Text = string.Empty;
                return;
            }

            int totalFiles = _allEntries.Count(e => !e.IsDirectory);
            int totalDirs = _allEntries.Count(e => e.IsDirectory);
            long totalSize = _allEntries.Where(e => !e.IsDirectory).Sum(e => e.Size);
            long totalPacked = _allEntries.Where(e => !e.IsDirectory).Sum(e => e.PackedSize);

            _lblCount.Text = $"{totalFiles} 檔案 / {totalDirs} 資料夾";

            var selected = GetSelectedEntries();
            if (selected.Count > 0)
            {
                long selSize = selected.Where(e => !e.IsDirectory).Sum(e => e.Size);
                _lblSelection.Text = $"已選 {selected.Count} ({SevenZipService.FormatBytes(selSize)})";
            }
            else
            {
                _lblSelection.Text = "已選 0";
            }

            if (totalSize > 0)
            {
                double ratio = (double)totalPacked / totalSize * 100.0;
                _lblRatio.Text = $"{SevenZipService.FormatBytes(totalSize)} → {SevenZipService.FormatBytes(totalPacked)} ({ratio:0.#}%)";
            }
            else
            {
                _lblRatio.Text = $"{SevenZipService.FormatBytes(totalSize)}";
            }
        }

        private List<ArchiveEntry> GetSelectedEntries()
        {
            var list = new List<ArchiveEntry>();
            foreach (ListViewItem item in _listView.SelectedItems)
            {
                var entry = item.Tag as ArchiveEntry;
                if (entry != null)
                    list.Add(entry);
            }
            return list;
        }

        private void ApplySavedSplitters()
        {
            try
            {
                int minLeft = Math.Min(S(160), Math.Max(80, _outerSplit.Width / 4));
                int minRight = Math.Min(S(260), Math.Max(120, _outerSplit.Width / 2));
                _outerSplit.Panel1MinSize = minLeft;
                _outerSplit.Panel2MinSize = minRight;
                int maxOuter = Math.Max(minLeft, _outerSplit.Width - minRight - _outerSplit.SplitterWidth);
                _outerSplit.SplitterDistance = Clamp(S(_uiSettings.OuterSplitterDistance), minLeft, maxOuter);
            }
            catch
            {
            }

            try
            {
                if (!_leftSplit.Panel2Collapsed)
                {
                    int minTop = Math.Min(S(80), Math.Max(50, _leftSplit.Height / 4));
                    int minBot = Math.Min(S(100), Math.Max(60, _leftSplit.Height / 3));
                    _leftSplit.Panel1MinSize = minTop;
                    _leftSplit.Panel2MinSize = minBot;
                    int maxLeft = Math.Max(minTop, _leftSplit.Height - minBot - _leftSplit.SplitterWidth);
                    _leftSplit.SplitterDistance = Clamp(S(_uiSettings.LeftSplitterDistance), minTop, maxLeft);
                }
            }
            catch
            {
            }
        }

        private static int Clamp(int value, int min, int max)
        {
            if (max < min) return min;
            if (value < min) return min;
            if (value > max) return max;
            return value;
        }

        private void OnTreeViewItemDrag(object sender, ItemDragEventArgs e)
        {
            if (string.IsNullOrEmpty(_currentArchivePath) || _isLoading)
                return;

            var node = e.Item as TreeNode;
            if (node == null)
                return;

            string folderTag = node.Tag as string ?? string.Empty;
            bool isRootArchive = string.IsNullOrEmpty(folderTag);

            bool hasEncrypted = isRootArchive
                ? _allEntries.Any(x => x.IsEncrypted)
                : _allEntries.Any(x => x.IsEncrypted &&
                    (string.Equals(x.FullPath, folderTag, StringComparison.OrdinalIgnoreCase) ||
                     x.FullPath.StartsWith(folderTag + "\\", StringComparison.OrdinalIgnoreCase)));

            if (hasEncrypted && string.IsNullOrEmpty(_currentPassword))
            {
                string pwd = ShowPasswordDialog("輸入壓縮檔密碼", "拖拉解壓縮包含加密檔案，請先輸入密碼：");
                if (string.IsNullOrEmpty(pwd))
                    return;
                _currentPassword = pwd;
            }

            string dragRoot = Path.Combine(Path.GetTempPath(), $"Smart7zDragOut_{Guid.NewGuid():N}");
            _dragTempDirs.Add(dragRoot);

            string targetDropFolder;
            bool ok;

            long totalBytes = isRootArchive
                ? _allEntries.Where(x => !x.IsDirectory).Sum(x => x.Size)
                : _allEntries.Where(x => !x.IsDirectory && x.FullPath.StartsWith(folderTag + "\\", StringComparison.OrdinalIgnoreCase)).Sum(x => x.Size);

            Cursor = Cursors.WaitCursor;
            _lblCount.Text = totalBytes > 30L * 1024 * 1024
                ? $"正在解壓較大檔案 ({SevenZipService.FormatBytes(totalBytes)}) 以供拖拉，請稍候..."
                : "正在準備拖拉解壓縮...";
            Application.DoEvents();
            try
            {
                if (isRootArchive)
                {
                    // Wrap archive contents inside a folder named after the archive (e.g. test.zip -> test\)
                    string baseName = SevenZipService.GetArchiveBaseName(_currentArchivePath);
                    targetDropFolder = Path.Combine(dragRoot, baseName);
                    ok = SevenZipService.ExtractAllToTemp(
                        _sevenZip,
                        _currentArchivePath,
                        targetDropFolder,
                        _activeMcpArg,
                        _currentPassword);
                }
                else
                {
                    targetDropFolder = Path.Combine(dragRoot, folderTag);
                    ok = SevenZipService.ExtractEntriesToTemp(
                        _sevenZip,
                        _currentArchivePath,
                        new[] { folderTag },
                        dragRoot,
                        _activeMcpArg,
                        _currentPassword);
                }
            }
            finally
            {
                Cursor = Cursors.Default;
                UpdateStatusBar();
            }

            if (!ok || !Directory.Exists(targetDropFolder))
            {
                if (hasEncrypted)
                    _currentPassword = null;
                MessageBox.Show(this, "拖拉解壓縮失敗（可能密碼錯誤或壓縮檔損毀）。", "Smart7zLauncher", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            _isDraggingOut = true;
            try
            {
                var dataObj = new DataObject(DataFormats.FileDrop, new[] { targetDropFolder });
                DoDragDrop(dataObj, DragDropEffects.Copy);
            }
            finally
            {
                _isDraggingOut = false;
            }
        }

        private void OnListViewItemDrag(object sender, ItemDragEventArgs e)
        {
            if (string.IsNullOrEmpty(_currentArchivePath) || _isLoading)
                return;

            var selected = GetSelectedEntries();
            if (selected.Count == 0)
                return;

            // Prompt password before drag-out if any selected entry is encrypted
            if (selected.Any(x => x.IsEncrypted) && string.IsNullOrEmpty(_currentPassword))
            {
                string pwd = ShowPasswordDialog("輸入壓縮檔密碼", "拖拉解壓縮包含加密檔案，請先輸入密碼：");
                if (string.IsNullOrEmpty(pwd))
                    return;
                _currentPassword = pwd;
            }

            string dragDir = Path.Combine(Path.GetTempPath(), $"Smart7zDragOut_{Guid.NewGuid():N}");
            _dragTempDirs.Add(dragDir);

            long totalBytes = selected.Where(x => !x.IsDirectory).Sum(x => x.Size);
            Cursor = Cursors.WaitCursor;
            _lblCount.Text = totalBytes > 30L * 1024 * 1024
                ? $"正在解壓較大檔案 ({SevenZipService.FormatBytes(totalBytes)}) 以供拖拉，請稍候..."
                : "正在準備拖拉解壓縮...";
            Application.DoEvents();
            bool ok;
            try
            {
                ok = SevenZipService.ExtractEntriesToTemp(
                    _sevenZip,
                    _currentArchivePath,
                    selected.Select(x => x.FullPath),
                    dragDir,
                    _activeMcpArg,
                    _currentPassword);
            }
            finally
            {
                Cursor = Cursors.Default;
                UpdateStatusBar();
            }

            if (!ok)
            {
                if (selected.Any(x => x.IsEncrypted))
                    _currentPassword = null;
                MessageBox.Show(this, "拖拉解壓縮失敗（可能密碼錯誤或壓縮檔損毀）。", "Smart7zLauncher", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            var dropPaths = new List<string>();
            foreach (var entry in selected)
            {
                string full = Path.Combine(dragDir, entry.FullPath);
                if (File.Exists(full) || Directory.Exists(full))
                    dropPaths.Add(full);
            }

            if (dropPaths.Count == 0)
                return;

            _isDraggingOut = true;
            try
            {
                var dataObj = new DataObject(DataFormats.FileDrop, dropPaths.ToArray());
                DoDragDrop(dataObj, DragDropEffects.Copy);
            }
            finally
            {
                _isDraggingOut = false;
            }
        }

        private void OnArchiveDragEnter(object sender, DragEventArgs e)
        {
            if (_isDraggingOut)
            {
                e.Effect = DragDropEffects.None;
                return;
            }

            if (e.Data.GetDataPresent(DataFormats.FileDrop))
                e.Effect = DragDropEffects.Copy;
        }

        private async void OnArchiveDragDrop(object sender, DragEventArgs e)
        {
            if (_isDraggingOut)
                return;

            var files = e.Data.GetData(DataFormats.FileDrop) as string[];
            if (files == null || files.Length == 0)
                return;

            // If no archive is open yet, open the first dropped archive
            if (string.IsNullOrEmpty(_currentArchivePath))
            {
                if (File.Exists(files[0]))
                    await LoadArchiveAsync(files[0], resetEncodingToAuto: true);
                return;
            }

            // If a single archive file is dropped onto an open archive, ask whether to open or add it
            if (files.Length == 1 && File.Exists(files[0]) && FileAssociationManager.SupportedExtensions.Contains(Path.GetExtension(files[0]), StringComparer.OrdinalIgnoreCase))
            {
                DialogResult choice = MessageBox.Show(
                    this,
                    $"要如何處理「{Path.GetFileName(files[0])}」？\n\n• 是 (Y)：開啟並檢視此壓縮檔\n• 否 (N)：將此檔案加入目前的壓縮檔\n• 取消：不執行任何操作",
                    "Smart7zLauncher - 拖放檔案",
                    MessageBoxButtons.YesNoCancel,
                    MessageBoxIcon.Question);

                if (choice == DialogResult.Cancel)
                    return;

                if (choice == DialogResult.Yes)
                {
                    await LoadArchiveAsync(files[0], resetEncodingToAuto: true);
                    return;
                }
            }

            // Add dropped files/folders into the current archive (at current folder)
            string archiveCopy = _currentArchivePath;
            string subFolderCopy = _currentFolder;
            string mcpCopy = _activeMcpArg;
            string pwdCopy = _currentPassword;

            _lblCount.Text = "正在加入檔案至壓縮檔...";
            string errorMsg = null;
            int exitCode = SevenZipService.AddFilesToArchive(_sevenZip, archiveCopy, files, subFolderCopy, mcpCopy, pwdCopy, out errorMsg, owner: this);

            if (exitCode != 0 && !string.IsNullOrEmpty(errorMsg))
            {
                MessageBox.Show(this, errorMsg, "無法加入檔案", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                UpdateStatusBar();
                return;
            }

            await LoadArchiveAsync(_currentArchivePath, resetEncodingToAuto: false);
        }

        private void OnFormKeyDown(object sender, KeyEventArgs e)
        {
            if (e.Control && e.KeyCode == Keys.O)
            {
                e.SuppressKeyPress = true;
                PromptOpenArchive();
            }
            else if (e.Control && e.KeyCode == Keys.N)
            {
                e.SuppressKeyPress = true;
                var _ = OpenCreateArchiveDialogAsync();
            }
            else if (e.Control && e.KeyCode == Keys.P)
            {
                e.SuppressKeyPress = true;
                TogglePreviewPane(!_previewVisible);
            }
            else if (e.KeyCode == Keys.F2 && ActiveControl == _listView)
            {
                e.SuppressKeyPress = true;
                var _ = RenameSelectedEntryAsync();
            }
            else if (e.KeyCode == Keys.Delete && ActiveControl == _listView)
            {
                e.SuppressKeyPress = true;
                var _ = DeleteSelectedEntriesAsync();
            }
            else if (e.KeyCode == Keys.Back && ActiveControl != _txtSearch)
            {
                e.SuppressKeyPress = true;
                NavigateUp();
            }
        }

        private void OnFormClosingCleanup(object sender, FormClosingEventArgs e)
        {
            // Persist user layout settings across sessions (normalized to 96-DPI logical pixels)
            try
            {
                float inv = _dpiScale > 0.1f ? (1.0f / _dpiScale) : 1.0f;
                _uiSettings.WindowMaximized = (WindowState == FormWindowState.Maximized);
                Rectangle bounds = WindowState == FormWindowState.Normal ? Bounds : RestoreBounds;
                int logicalW = (int)Math.Round(bounds.Width * inv);
                int logicalH = (int)Math.Round(bounds.Height * inv);
                if (logicalW >= 680 && logicalH >= 420)
                {
                    _uiSettings.WindowWidth = logicalW;
                    _uiSettings.WindowHeight = logicalH;
                }
                _uiSettings.OuterSplitterDistance = (int)Math.Round(_outerSplit.SplitterDistance * inv);
                if (!_leftSplit.Panel2Collapsed)
                    _uiSettings.LeftSplitterDistance = (int)Math.Round(_leftSplit.SplitterDistance * inv);
                _uiSettings.PreviewVisible = _previewVisible;
                _uiSettings.Save();
            }
            catch
            {
            }

            _previewDebounceTimer.Stop();
            _previewDebounceTimer.Dispose();
            _previewCts?.Cancel();
            _previewCts?.Dispose();
            _iconLoadCts?.Cancel();
            _iconLoadCts?.Dispose();

            try
            {
                if (Directory.Exists(_previewTempRoot))
                    Directory.Delete(_previewTempRoot, true);
            }
            catch
            {
            }

            foreach (string dragDir in _dragTempDirs)
            {
                try
                {
                    if (Directory.Exists(dragDir))
                        Directory.Delete(dragDir, true);
                }
                catch
                {
                }
            }

            _imageList.Dispose();
            _btnUp?.Image?.Dispose();
            _toolTip?.Dispose();
        }
    }
}
