using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Windows.Forms;
using Microsoft.Win32;

namespace Smart7zLauncher
{
    internal static class ModernTheme
    {
        public static bool IsDarkMode { get; private set; }

        // Dynamic Windows 11 Fluent Palette (Light / Dark)
        public static Color Surface { get; private set; } = Color.FromArgb(255, 255, 255);
        public static Color SurfaceAlt { get; private set; } = Color.FromArgb(246, 248, 251);
        public static Color SidebarBg { get; private set; } = Color.FromArgb(250, 251, 253);
        public static Color Border { get; private set; } = Color.FromArgb(227, 232, 240);
        public static Color Accent { get; private set; } = Color.FromArgb(30, 111, 217);
        public static Color AccentHover { get; private set; } = Color.FromArgb(24, 96, 192);
        public static Color AccentSoft { get; private set; } = Color.FromArgb(235, 243, 255);
        public static Color AccentPressed { get; private set; } = Color.FromArgb(214, 231, 255);
        public static Color AccentChecked { get; private set; } = Color.FromArgb(220, 235, 255);
        public static Color TextPrimary { get; private set; } = Color.FromArgb(26, 32, 44);
        public static Color TextSecondary { get; private set; } = Color.FromArgb(90, 101, 119);
        public static Color TextMuted { get; private set; } = Color.FromArgb(132, 144, 163);
        public static Color WarningBg { get; private set; } = Color.FromArgb(255, 247, 230);
        public static Color WarningBorder { get; private set; } = Color.FromArgb(243, 209, 138);
        public static Color WarningText { get; private set; } = Color.FromArgb(138, 90, 0);

        private const int DWMWA_USE_IMMERSIVE_DARK_MODE = 20;
        private const int DWMWA_BORDER_COLOR = 34;
        private const int DWMWA_CAPTION_COLOR = 35;
        private const int DWMWA_TEXT_COLOR = 36;
        private const int EM_SETCUEBANNER = 0x1501;

        [DllImport("dwmapi.dll", PreserveSig = true)]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, int dwAttribute, ref int pvAttribute, int cbAttribute);

        [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)]
        private static extern int SetWindowTheme(IntPtr hWnd, string pszSubAppName, string pszSubIdList);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, string lParam);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool DestroyIcon(IntPtr hIcon);

        [DllImport("user32.dll")]
        private static extern uint GetDpiForWindow(IntPtr hwnd);

        [DllImport("user32.dll")]
        private static extern uint GetDpiForSystem();

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromPoint(POINT pt, uint dwFlags);

        [DllImport("shcore.dll")]
        private static extern int GetDpiForMonitor(IntPtr hmonitor, int dpiType, out uint dpiX, out uint dpiY);

        [StructLayout(LayoutKind.Sequential)]
        private struct POINT
        {
            public int X;
            public int Y;
        }

        private const uint MONITOR_DEFAULTTONEAREST = 2;
        private const int MDT_EFFECTIVE_DPI = 0;

        private static float _cachedSystemDpiScale;
        private static Icon _cachedAppIcon;

        public static Icon GetAppIcon()
        {
            if (_cachedAppIcon != null)
                return _cachedAppIcon;

            try
            {
                _cachedAppIcon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? CreateAppIcon();
            }
            catch
            {
                _cachedAppIcon = CreateAppIcon();
            }

            return _cachedAppIcon;
        }

        public static float SystemDpiScale
        {
            get
            {
                if (_cachedSystemDpiScale > 0f)
                    return _cachedSystemDpiScale;

                try
                {
                    uint sysDpi = GetDpiForSystem();
                    if (sysDpi >= 72 && sysDpi <= 480)
                    {
                        _cachedSystemDpiScale = sysDpi / 96f;
                        return _cachedSystemDpiScale;
                    }
                }
                catch
                {
                }

                try
                {
                    using (var g = Graphics.FromHwnd(IntPtr.Zero))
                    {
                        if (g.DpiX > 0)
                        {
                            _cachedSystemDpiScale = g.DpiX / 96f;
                            return _cachedSystemDpiScale;
                        }
                    }
                }
                catch
                {
                }

                _cachedSystemDpiScale = 1.0f;
                return _cachedSystemDpiScale;
            }
        }

        public static void ApplyThemeMode(string mode)
        {
            bool dark;
            if (string.Equals(mode, "Dark", StringComparison.OrdinalIgnoreCase))
                dark = true;
            else if (string.Equals(mode, "Light", StringComparison.OrdinalIgnoreCase))
                dark = false;
            else
                dark = DetectSystemDarkMode();

            IsDarkMode = dark;
            if (dark)
            {
                Surface = Color.FromArgb(32, 32, 32);
                SurfaceAlt = Color.FromArgb(43, 43, 43);
                SidebarBg = Color.FromArgb(28, 28, 28);
                Border = Color.FromArgb(58, 58, 58);
                Accent = Color.FromArgb(59, 147, 255);
                AccentHover = Color.FromArgb(84, 163, 255);
                AccentSoft = Color.FromArgb(44, 62, 84);
                AccentPressed = Color.FromArgb(52, 76, 106);
                AccentChecked = Color.FromArgb(46, 70, 98);
                TextPrimary = Color.FromArgb(243, 244, 246);
                TextSecondary = Color.FromArgb(184, 192, 204);
                TextMuted = Color.FromArgb(136, 144, 158);
                WarningBg = Color.FromArgb(62, 48, 20);
                WarningBorder = Color.FromArgb(128, 92, 26);
                WarningText = Color.FromArgb(255, 214, 130);
            }
            else
            {
                Surface = Color.FromArgb(255, 255, 255);
                SurfaceAlt = Color.FromArgb(246, 248, 251);
                SidebarBg = Color.FromArgb(250, 251, 253);
                Border = Color.FromArgb(227, 232, 240);
                Accent = Color.FromArgb(30, 111, 217);
                AccentHover = Color.FromArgb(24, 96, 192);
                AccentSoft = Color.FromArgb(235, 243, 255);
                AccentPressed = Color.FromArgb(214, 231, 255);
                AccentChecked = Color.FromArgb(220, 235, 255);
                TextPrimary = Color.FromArgb(26, 32, 44);
                TextSecondary = Color.FromArgb(90, 101, 119);
                TextMuted = Color.FromArgb(132, 144, 163);
                WarningBg = Color.FromArgb(255, 247, 230);
                WarningBorder = Color.FromArgb(243, 209, 138);
                WarningText = Color.FromArgb(138, 90, 0);
            }
        }

        private static bool DetectSystemDarkMode()
        {
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", false))
                {
                    object val = key?.GetValue("AppsUseLightTheme");
                    if (val is int i)
                        return i == 0;
                }
            }
            catch
            {
            }
            return false;
        }

        public static void ApplyModernTitleBar(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero)
                return;

            try
            {
                int darkFlag = IsDarkMode ? 1 : 0;
                DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, ref darkFlag, sizeof(int));

                int captionColor = ColorTranslator.ToWin32(Surface);
                int textColor = ColorTranslator.ToWin32(TextPrimary);
                int borderColor = ColorTranslator.ToWin32(Border);

                DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, ref captionColor, sizeof(int));
                DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, ref textColor, sizeof(int));
                DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, ref borderColor, sizeof(int));
            }
            catch
            {
            }
        }

        public static void ApplyControlExplorerTheme(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero)
                return;

            try
            {
                SetWindowTheme(hwnd, IsDarkMode ? "DarkMode_Explorer" : "Explorer", null);
            }
            catch
            {
            }
        }

        public static void SetPlaceholderText(TextBox textBox, string placeholder)
        {
            if (textBox == null || !textBox.IsHandleCreated)
                return;

            try
            {
                SendMessage(textBox.Handle, EM_SETCUEBANNER, IntPtr.Zero, placeholder ?? string.Empty);
            }
            catch
            {
            }
        }

        public static float GetDpiScale(Control control = null, IWin32Window owner = null)
        {
            // 1. If control already has a window handle, query its exact per-monitor DPI
            if (control != null && control.IsHandleCreated)
            {
                float winScale = GetWindowDpiScale(control.Handle);
                if (winScale > 0f)
                    return winScale;
            }

            // 2. If an owner window was passed (e.g. modal dialog), match the owner's monitor DPI
            if (owner != null)
            {
                try
                {
                    IntPtr ownerHwnd = owner.Handle;
                    if (ownerHwnd != IntPtr.Zero)
                    {
                        float ownerScale = GetWindowDpiScale(ownerHwnd);
                        if (ownerScale > 0f)
                            return ownerScale;
                    }
                }
                catch
                {
                }
            }

            // 3. Before handle creation (e.g. Form constructor), query the monitor where the cursor is
            float cursorScale = GetCursorMonitorDpiScale();
            if (cursorScale > 0f)
                return cursorScale;

            return SystemDpiScale;
        }

        public static float GetWindowDpiScale(IntPtr hwnd)
        {
            if (hwnd == IntPtr.Zero)
                return 0f;

            try
            {
                uint dpi = GetDpiForWindow(hwnd);
                if (dpi >= 72 && dpi <= 480)
                    return Math.Max(1.0f, Math.Min(3.0f, dpi / 96f));
            }
            catch
            {
            }

            return 0f;
        }

        public static float GetCursorMonitorDpiScale()
        {
            try
            {
                Point p = Cursor.Position;
                IntPtr hMon = MonitorFromPoint(new POINT { X = p.X, Y = p.Y }, MONITOR_DEFAULTTONEAREST);
                if (hMon != IntPtr.Zero)
                {
                    uint dx, dy;
                    if (GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, out dx, out dy) == 0 && dx >= 72 && dx <= 480)
                    {
                        return Math.Max(1.0f, Math.Min(3.0f, dx / 96f));
                    }
                }
            }
            catch
            {
            }

            return 0f;
        }

        /// <summary>
        /// Creates a font whose rendered pixel height matches basePt at the target monitor's dpiScale,
        /// compensating for .NET Framework 4.8 GDI+ always interpreting GraphicsUnit.Point against SystemDpiScale.
        /// </summary>
        public static Font CreateScaledFont(float basePt, float dpiScale, FontStyle style = FontStyle.Regular, string family = "Microsoft JhengHei UI")
        {
            float sys = SystemDpiScale;
            float effectivePt = basePt * (dpiScale / (sys > 0.1f ? sys : 1.0f));
            effectivePt = Math.Max(6.5f, Math.Min(36f, effectivePt));
            return new Font(family, effectivePt, style);
        }

        public static void RescaleControlFonts(Control root, float oldScale, float newScale)
        {
            if (root == null || oldScale <= 0.01f || newScale <= 0.01f)
                return;

            float ratio = newScale / oldScale;
            if (Math.Abs(ratio - 1.0f) < 0.01f)
                return;

            var scaledFonts = new System.Collections.Generic.Dictionary<Font, Font>();
            var createdFonts = new System.Collections.Generic.HashSet<Font>();
            RescaleControlFontsRecursive(root, ratio, scaledFonts, createdFonts);
        }

        private static void RescaleControlFontsRecursive(
            Control ctrl,
            float ratio,
            System.Collections.Generic.Dictionary<Font, Font> cache,
            System.Collections.Generic.HashSet<Font> createdFonts)
        {
            if (ctrl == null)
                return;

            Font oldFont = ctrl.Font;
            if (oldFont != null && !createdFonts.Contains(oldFont))
            {
                Font newFont;
                if (!cache.TryGetValue(oldFont, out newFont))
                {
                    float nextSize = Math.Max(6.5f, Math.Min(36f, oldFont.Size * ratio));
                    newFont = new Font(oldFont.FontFamily, nextSize, oldFont.Style, oldFont.Unit);
                    cache[oldFont] = newFont;
                    createdFonts.Add(newFont);
                }
                ctrl.Font = newFont;
            }

            if (ctrl is ToolStrip strip)
            {
                foreach (ToolStripItem item in strip.Items)
                {
                    if (item.Font != null && !createdFonts.Contains(item.Font))
                    {
                        Font nf;
                        if (!cache.TryGetValue(item.Font, out nf))
                        {
                            float nextSize = Math.Max(6.5f, Math.Min(36f, item.Font.Size * ratio));
                            nf = new Font(item.Font.FontFamily, nextSize, item.Font.Style, item.Font.Unit);
                            cache[item.Font] = nf;
                            createdFonts.Add(nf);
                        }
                        item.Font = nf;
                    }
                }
            }

            foreach (Control child in ctrl.Controls)
            {
                RescaleControlFontsRecursive(child, ratio, cache, createdFonts);
            }
        }

        public static int Scale(int px96, float dpiScale)
        {
            if (px96 == 0)
                return 0;
            int scaled = (int)Math.Round(px96 * dpiScale);
            return px96 > 0 ? Math.Max(1, scaled) : Math.Min(-1, scaled);
        }

        public static int Scale(int px96, Control control)
        {
            return Scale(px96, GetDpiScale(control));
        }

        public static Size ScaleSize(int width96, int height96, float dpiScale)
        {
            return new Size(Scale(width96, dpiScale), Scale(height96, dpiScale));
        }

        public static Padding ScalePadding(int left96, int top96, int right96, int bottom96, float dpiScale)
        {
            return new Padding(
                Scale(left96, dpiScale),
                Scale(top96, dpiScale),
                Scale(right96, dpiScale),
                Scale(bottom96, dpiScale));
        }

        public static Padding ScalePadding(int all96, float dpiScale)
        {
            return new Padding(Scale(all96, dpiScale));
        }

        public static void ClampFormToWorkingArea(Form form, double maxWidthRatio = 0.94, double maxHeightRatio = 0.92)
        {
            if (form == null || form.IsDisposed)
                return;

            try
            {
                Screen screen = form.IsHandleCreated
                    ? Screen.FromHandle(form.Handle)
                    : Screen.FromPoint(Cursor.Position);
                Rectangle wa = screen.WorkingArea;
                if (wa.Width <= 0 || wa.Height <= 0)
                    return;

                int maxW = Math.Max(320, (int)(wa.Width * maxWidthRatio));
                int maxH = Math.Max(240, (int)(wa.Height * maxHeightRatio));

                // Never allow MinimumSize to exceed the available screen area
                if (form.MinimumSize.Width > maxW || form.MinimumSize.Height > maxH)
                {
                    form.MinimumSize = new Size(
                        Math.Min(form.MinimumSize.Width, maxW),
                        Math.Min(form.MinimumSize.Height, maxH));
                }

                if (form.WindowState == FormWindowState.Maximized)
                    return;

                bool overflowW = form.Width > maxW;
                bool overflowH = form.Height > maxH;

                if (overflowW || overflowH)
                {
                    if (form.AutoSize)
                    {
                        form.AutoSize = false;
                        form.AutoScroll = true;
                    }

                    int targetW = overflowW
                        ? maxW
                        : Math.Min(maxW, form.Width + (overflowH ? SystemInformation.VerticalScrollBarWidth + 8 : 0));
                    int targetH = overflowH ? maxH : form.Height;
                    form.Size = new Size(targetW, targetH);
                }

                // Ensure the window stays completely inside the working area
                int x = form.Left;
                int y = form.Top;
                if (x + form.Width > wa.Right) x = wa.Right - form.Width;
                if (y + form.Height > wa.Bottom) y = wa.Bottom - form.Height;
                if (x < wa.Left) x = wa.Left;
                if (y < wa.Top) y = wa.Top;

                if (x != form.Left || y != form.Top)
                {
                    form.Location = new Point(x, y);
                }
            }
            catch
            {
            }
        }

        public static GraphicsPath CreateRoundedRect(Rectangle rect, int radius)
        {
            var path = new GraphicsPath();
            int d = radius * 2;
            if (d > rect.Width) d = rect.Width;
            if (d > rect.Height) d = rect.Height;

            if (d <= 0)
            {
                path.AddRectangle(rect);
                return path;
            }

            path.AddArc(rect.X, rect.Y, d, d, 180, 90);
            path.AddArc(rect.Right - d, rect.Y, d, d, 270, 90);
            path.AddArc(rect.Right - d, rect.Bottom - d, d, d, 0, 90);
            path.AddArc(rect.X, rect.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        }

        public static Icon CreateAppIcon()
        {
            using (var bmp = new Bitmap(32, 32))
            {
                using (var g = Graphics.FromImage(bmp))
                {
                    g.SmoothingMode = SmoothingMode.AntiAlias;
                    g.TextRenderingHint = System.Drawing.Text.TextRenderingHint.AntiAliasGridFit;
                    using (var bg = CreateRoundedRect(new Rectangle(1, 1, 30, 30), 6))
                    using (var brush = new LinearGradientBrush(new Rectangle(0, 0, 32, 32), Color.FromArgb(46, 134, 242), Color.FromArgb(20, 90, 190), 45f))
                    {
                        g.FillPath(brush, bg);
                    }
                    using (var pen = new Pen(Color.FromArgb(90, 255, 255, 255), 1.2f))
                    using (var inner = CreateRoundedRect(new Rectangle(5, 5, 22, 22), 4))
                    {
                        g.DrawPath(pen, inner);
                    }
                    using (var font = new Font("Segoe UI", 12.5f, FontStyle.Bold, GraphicsUnit.Pixel))
                    using (var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                    {
                        g.DrawString("7z", font, Brushes.White, new RectangleF(0, 0, 32, 32), sf);
                    }
                }

                IntPtr hIcon = bmp.GetHicon();
                try
                {
                    using (var tempIcon = Icon.FromHandle(hIcon))
                    {
                        return (Icon)tempIcon.Clone();
                    }
                }
                finally
                {
                    DestroyIcon(hIcon);
                }
            }
        }

        public static Bitmap CreateToolbarIcon(string kind, Color color, int size = 20)
        {
            var bmp = new Bitmap(size, size);
            using (var g = Graphics.FromImage(bmp))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                float s = size / 20f;
                using (var pen = new Pen(color, 1.6f * s) { LineJoin = LineJoin.Round, StartCap = LineCap.Round, EndCap = LineCap.Round })
                using (var brush = new SolidBrush(color))
                {
                    switch (kind)
                    {
                        case "open":
                            g.DrawLines(pen, new[]
                            {
                                new PointF(2.5f * s, 6 * s),
                                new PointF(7.5f * s, 6 * s),
                                new PointF(9.5f * s, 8 * s),
                                new PointF(17.5f * s, 8 * s),
                                new PointF(17.5f * s, 16 * s),
                                new PointF(2.5f * s, 16 * s),
                                new PointF(2.5f * s, 6 * s)
                            });
                            break;

                        case "smart":
                            g.DrawLine(pen, 10 * s, 3 * s, 10 * s, 12.5f * s);
                            g.DrawLines(pen, new[] { new PointF(6.5f * s, 9.5f * s), new PointF(10 * s, 13 * s), new PointF(13.5f * s, 9.5f * s) });
                            g.DrawLines(pen, new[] { new PointF(3.5f * s, 13.5f * s), new PointF(3.5f * s, 16.5f * s), new PointF(16.5f * s, 16.5f * s), new PointF(16.5f * s, 13.5f * s) });
                            break;

                        case "extract":
                            g.DrawRectangle(pen, 3.5f * s, 3.5f * s, 13 * s, 9 * s);
                            g.DrawLine(pen, 10 * s, 8.5f * s, 10 * s, 16.5f * s);
                            g.DrawLines(pen, new[] { new PointF(7 * s, 13.5f * s), new PointF(10 * s, 16.5f * s), new PointF(13 * s, 13.5f * s) });
                            break;

                        case "extract_sel":
                            g.DrawRectangle(pen, 3 * s, 4 * s, 10 * s, 10 * s);
                            g.DrawLines(pen, new[] { new PointF(5.5f * s, 9 * s), new PointF(7.5f * s, 11 * s), new PointF(11 * s, 7 * s) });
                            g.DrawLine(pen, 15.5f * s, 8 * s, 15.5f * s, 16.5f * s);
                            g.DrawLines(pen, new[] { new PointF(13 * s, 14 * s), new PointF(15.5f * s, 16.5f * s), new PointF(18 * s, 14 * s) });
                            break;

                        case "test":
                            g.DrawLines(pen, new[]
                            {
                                new PointF(10 * s, 2.5f * s),
                                new PointF(16.5f * s, 5 * s),
                                new PointF(16.5f * s, 10.5f * s),
                                new PointF(10 * s, 17.5f * s),
                                new PointF(3.5f * s, 10.5f * s),
                                new PointF(3.5f * s, 5 * s),
                                new PointF(10 * s, 2.5f * s)
                            });
                            g.DrawLines(pen, new[] { new PointF(7 * s, 10 * s), new PointF(9.2f * s, 12.2f * s), new PointF(13.2f * s, 7.8f * s) });
                            break;

                        case "password":
                            g.DrawRectangle(pen, 4.5f * s, 9 * s, 11 * s, 8 * s);
                            g.DrawArc(pen, 6.5f * s, 3.5f * s, 7 * s, 10 * s, 180, 180);
                            g.FillEllipse(brush, 9 * s, 12 * s, 2 * s, 2.4f * s);
                            break;

                        case "preview":
                            g.DrawRectangle(pen, 2.5f * s, 3.5f * s, 15 * s, 13 * s);
                            g.DrawLine(pen, 11.5f * s, 3.5f * s, 11.5f * s, 16.5f * s);
                            using (var soft = new SolidBrush(Color.FromArgb(70, color)))
                            {
                                g.FillRectangle(soft, 11.8f * s, 3.8f * s, 5.4f * s, 12.4f * s);
                            }
                            break;

                        case "assoc":
                            g.DrawArc(pen, 2.5f * s, 7.5f * s, 8 * s, 6.5f * s, 110, 200);
                            g.DrawArc(pen, 9.5f * s, 6 * s, 8 * s, 6.5f * s, 290, 200);
                            g.DrawLine(pen, 7.5f * s, 10.2f * s, 12.5f * s, 9.8f * s);
                            break;

                        case "options":
                            using (var knobFill = new SolidBrush(Surface))
                            {
                                g.DrawLine(pen, 3 * s, 5.5f * s, 17 * s, 5.5f * s);
                                g.DrawLine(pen, 3 * s, 10 * s, 17 * s, 10 * s);
                                g.DrawLine(pen, 3 * s, 14.5f * s, 17 * s, 14.5f * s);
                                g.FillEllipse(knobFill, 5.5f * s, 3.5f * s, 4 * s, 4 * s);
                                g.DrawEllipse(pen, 5.5f * s, 3.5f * s, 4 * s, 4 * s);
                                g.FillEllipse(knobFill, 11.5f * s, 8 * s, 4 * s, 4 * s);
                                g.DrawEllipse(pen, 11.5f * s, 8 * s, 4 * s, 4 * s);
                                g.FillEllipse(knobFill, 7 * s, 12.5f * s, 4 * s, 4 * s);
                                g.DrawEllipse(pen, 7 * s, 12.5f * s, 4 * s, 4 * s);
                            }
                            break;

                        case "encoding":
                            g.DrawEllipse(pen, 3 * s, 3 * s, 14 * s, 14 * s);
                            g.DrawLine(pen, 3 * s, 10 * s, 17 * s, 10 * s);
                            g.DrawEllipse(pen, 7 * s, 3 * s, 6 * s, 14 * s);
                            break;

                        case "up":
                            g.DrawLine(pen, 10 * s, 16 * s, 10 * s, 4.5f * s);
                            g.DrawLines(pen, new[] { new PointF(5.5f * s, 9 * s), new PointF(10 * s, 4.2f * s), new PointF(14.5f * s, 9 * s) });
                            break;

                        case "external":
                            g.DrawLines(pen, new[]
                            {
                                new PointF(9 * s, 4 * s),
                                new PointF(4 * s, 4 * s),
                                new PointF(4 * s, 16 * s),
                                new PointF(16 * s, 16 * s),
                                new PointF(16 * s, 11 * s)
                            });
                            g.DrawLine(pen, 10 * s, 10 * s, 16.5f * s, 3.5f * s);
                            g.DrawLines(pen, new[] { new PointF(12 * s, 3.5f * s), new PointF(16.5f * s, 3.5f * s), new PointF(16.5f * s, 8 * s) });
                            break;

                        case "compress":
                            g.DrawRectangle(pen, 3 * s, 4 * s, 14 * s, 12.5f * s);
                            g.DrawLine(pen, 3 * s, 8 * s, 17 * s, 8 * s);
                            g.DrawLine(pen, 10 * s, 10.2f * s, 10 * s, 14.4f * s);
                            g.DrawLine(pen, 7.9f * s, 12.3f * s, 12.1f * s, 12.3f * s);
                            break;

                        case "copy":
                            g.DrawRectangle(pen, 6.5f * s, 6.5f * s, 9.5f * s, 10.5f * s);
                            g.DrawLines(pen, new[]
                            {
                                new PointF(12.5f * s, 6.5f * s),
                                new PointF(12.5f * s, 3.5f * s),
                                new PointF(4 * s, 3.5f * s),
                                new PointF(4 * s, 13.5f * s),
                                new PointF(6.5f * s, 13.5f * s)
                            });
                            break;
                    }
                }
            }
            return bmp;
        }

        public static Bitmap CreateFileTypeIcon(string kind, int size = 18)
        {
            var bmp = new Bitmap(size, size);
            using (var g = Graphics.FromImage(bmp))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                float s = size / 18f;

                switch (kind)
                {
                    case "archive":
                        using (var path = CreateRoundedRect(new Rectangle(1, 1, size - 2, size - 2), 3))
                        using (var brush = new SolidBrush(Accent))
                        {
                            g.FillPath(brush, path);
                        }
                        using (var font = new Font("Segoe UI", 7.2f * s, FontStyle.Bold, GraphicsUnit.Pixel))
                        using (var sf = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
                        {
                            g.DrawString("7z", font, Brushes.White, new RectangleF(0, 0, size, size), sf);
                        }
                        break;

                    case "folder":
                        using (var tab = new SolidBrush(Color.FromArgb(229, 169, 44)))
                        using (var body = new SolidBrush(Color.FromArgb(250, 206, 82)))
                        using (var border = new Pen(Color.FromArgb(199, 144, 30), 1f))
                        {
                            g.FillRectangle(tab, 1.5f * s, 3 * s, 6.5f * s, 3.5f * s);
                            using (var rectPath = CreateRoundedRect(new Rectangle((int)(1.5f * s), (int)(5.5f * s), (int)(15 * s), (int)(10 * s)), 2))
                            {
                                g.FillPath(body, rectPath);
                                g.DrawPath(border, rectPath);
                            }
                        }
                        break;

                    case "image":
                        using (var fill = new SolidBrush(Color.FromArgb(236, 248, 255)))
                        using (var pen = new Pen(Color.FromArgb(40, 140, 210), 1.2f))
                        using (var sun = new SolidBrush(Color.FromArgb(245, 175, 45)))
                        using (var mtn = new SolidBrush(Color.FromArgb(65, 165, 125)))
                        {
                            var r = new Rectangle((int)(2 * s), (int)(2 * s), (int)(14 * s), (int)(14 * s));
                            g.FillRectangle(fill, r);
                            g.FillEllipse(sun, 10.5f * s, 4.5f * s, 3.2f * s, 3.2f * s);
                            g.FillPolygon(mtn, new[]
                            {
                                new PointF(2.5f * s, 15 * s),
                                new PointF(7 * s, 9 * s),
                                new PointF(10.5f * s, 12.5f * s),
                                new PointF(12.5f * s, 10.5f * s),
                                new PointF(15.5f * s, 15 * s)
                            });
                            g.DrawRectangle(pen, r);
                        }
                        break;

                    case "text":
                        using (var pen = new Pen(Color.FromArgb(72, 118, 178), 1.2f))
                        using (var linePen = new Pen(Color.FromArgb(135, 158, 188), 1.2f))
                        {
                            g.FillRectangle(Brushes.White, 3 * s, 1.5f * s, 12 * s, 15 * s);
                            g.DrawRectangle(pen, 3 * s, 1.5f * s, 12 * s, 15 * s);
                            g.DrawLine(linePen, 5.5f * s, 5.5f * s, 12.5f * s, 5.5f * s);
                            g.DrawLine(linePen, 5.5f * s, 8.8f * s, 12.5f * s, 8.8f * s);
                            g.DrawLine(linePen, 5.5f * s, 12.1f * s, 10 * s, 12.1f * s);
                        }
                        break;

                    case "locked":
                        using (var pen = new Pen(Color.FromArgb(209, 125, 25), 1.3f))
                        using (var fill = new SolidBrush(Color.FromArgb(255, 245, 224)))
                        {
                            g.FillRectangle(fill, 4 * s, 8 * s, 10 * s, 8 * s);
                            g.DrawRectangle(pen, 4 * s, 8 * s, 10 * s, 8 * s);
                            g.DrawArc(pen, 6 * s, 2.5f * s, 6 * s, 9 * s, 180, 180);
                        }
                        break;

                    default:
                        using (var pen = new Pen(Color.FromArgb(148, 160, 178), 1.2f))
                        {
                            g.FillRectangle(Brushes.White, 3 * s, 1.5f * s, 12 * s, 15 * s);
                            g.DrawRectangle(pen, 3 * s, 1.5f * s, 12 * s, 15 * s);
                        }
                        break;
                }
            }
            return bmp;
        }
    }

    internal sealed class FluentToolStripRenderer : ToolStripProfessionalRenderer
    {
        protected override void OnRenderToolStripBackground(ToolStripRenderEventArgs e)
        {
            using (var brush = new SolidBrush(ModernTheme.Surface))
            {
                e.Graphics.FillRectangle(brush, e.AffectedBounds);
            }
        }

        protected override void OnRenderImageMargin(ToolStripRenderEventArgs e)
        {
            using (var brush = new SolidBrush(ModernTheme.Surface))
            {
                e.Graphics.FillRectangle(brush, e.AffectedBounds);
            }
        }

        protected override void OnRenderToolStripBorder(ToolStripRenderEventArgs e)
        {
            using (var pen = new Pen(ModernTheme.Border, 1f))
            {
                if (e.ToolStrip is ToolStripDropDownMenu)
                {
                    e.Graphics.DrawRectangle(pen, 0, 0, e.ToolStrip.Width - 1, e.ToolStrip.Height - 1);
                }
                else
                {
                    int y = e.ToolStrip.Height - 1;
                    e.Graphics.DrawLine(pen, 0, y, e.ToolStrip.Width, y);
                }
            }
        }

        protected override void OnRenderButtonBackground(ToolStripItemRenderEventArgs e)
        {
            var btn = e.Item as ToolStripButton;
            if (btn == null)
            {
                base.OnRenderButtonBackground(e);
                return;
            }

            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var rect = new Rectangle(1, 2, btn.Width - 3, btn.Height - 4);
            bool isPrimary = string.Equals(btn.Tag as string, "primary", StringComparison.Ordinal);

            if (isPrimary)
            {
                Color bg = !btn.Enabled
                    ? Color.FromArgb(120, ModernTheme.Accent)
                    : (btn.Pressed ? ModernTheme.AccentPressed : (btn.Selected ? ModernTheme.AccentHover : ModernTheme.Accent));
                using (var path = ModernTheme.CreateRoundedRect(rect, 5))
                using (var brush = new SolidBrush(bg))
                {
                    g.FillPath(brush, path);
                }
                return;
            }

            if (btn.Checked)
            {
                using (var path = ModernTheme.CreateRoundedRect(rect, 5))
                using (var brush = new SolidBrush(ModernTheme.AccentChecked))
                using (var pen = new Pen(Color.FromArgb(120, ModernTheme.Accent), 1f))
                {
                    g.FillPath(brush, path);
                    g.DrawPath(pen, path);
                }
            }
            else if (btn.Pressed)
            {
                using (var path = ModernTheme.CreateRoundedRect(rect, 5))
                using (var brush = new SolidBrush(ModernTheme.AccentPressed))
                {
                    g.FillPath(brush, path);
                }
            }
            else if (btn.Selected && btn.Enabled)
            {
                using (var path = ModernTheme.CreateRoundedRect(rect, 5))
                using (var brush = new SolidBrush(ModernTheme.AccentSoft))
                {
                    g.FillPath(brush, path);
                }
            }
        }

        protected override void OnRenderDropDownButtonBackground(ToolStripItemRenderEventArgs e)
        {
            var btn = e.Item as ToolStripDropDownButton;
            if (btn == null)
            {
                base.OnRenderDropDownButtonBackground(e);
                return;
            }

            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var rect = new Rectangle(1, 2, btn.Width - 3, btn.Height - 4);

            if (btn.Pressed)
            {
                using (var path = ModernTheme.CreateRoundedRect(rect, 5))
                using (var brush = new SolidBrush(ModernTheme.AccentPressed))
                {
                    g.FillPath(brush, path);
                }
            }
            else if (btn.Selected && btn.Enabled)
            {
                using (var path = ModernTheme.CreateRoundedRect(rect, 5))
                using (var brush = new SolidBrush(ModernTheme.AccentSoft))
                {
                    g.FillPath(brush, path);
                }
            }
        }

        protected override void OnRenderMenuItemBackground(ToolStripItemRenderEventArgs e)
        {
            if (e.Item.Selected && e.Item.Enabled)
            {
                var g = e.Graphics;
                g.SmoothingMode = SmoothingMode.AntiAlias;
                var rect = new Rectangle(4, 2, e.Item.Width - 8, e.Item.Height - 4);
                using (var path = ModernTheme.CreateRoundedRect(rect, 4))
                using (var brush = new SolidBrush(ModernTheme.AccentSoft))
                {
                    g.FillPath(brush, path);
                }
                return;
            }

            using (var brush = new SolidBrush(ModernTheme.Surface))
            {
                e.Graphics.FillRectangle(brush, new Rectangle(Point.Empty, e.Item.Size));
            }
        }

        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
        {
            bool isPrimary = string.Equals(e.Item.Tag as string, "primary", StringComparison.Ordinal);
            if (isPrimary)
                e.TextColor = Color.White;
            else if (!e.Item.Enabled)
                e.TextColor = ModernTheme.TextMuted;
            else
                e.TextColor = ModernTheme.TextPrimary;

            base.OnRenderItemText(e);
        }

        protected override void OnRenderArrow(ToolStripArrowRenderEventArgs e)
        {
            e.ArrowColor = e.Item.Enabled ? ModernTheme.TextSecondary : ModernTheme.TextMuted;
            base.OnRenderArrow(e);
        }

        protected override void OnRenderSeparator(ToolStripSeparatorRenderEventArgs e)
        {
            using (var pen = new Pen(ModernTheme.Border, 1f))
            {
                if (e.Vertical)
                {
                    int x = e.Item.Width / 2;
                    e.Graphics.DrawLine(pen, x, 8, x, e.Item.Height - 8);
                }
                else
                {
                    int y = e.Item.Height / 2;
                    e.Graphics.DrawLine(pen, 8, y, e.Item.Width - 8, y);
                }
            }
        }
    }
}
