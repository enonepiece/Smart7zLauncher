using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Smart7zLauncher
{
    /// <summary>
    /// Retrieves real Windows Shell per-extension icons via SHGetFileInfoW (SHGFI_USEFILEATTRIBUTES),
    /// caches them thread-safely across the process, and supports non-blocking async hydration
    /// so archive opening and folder navigation render instantaneously.
    /// </summary>
    public static class FileIconProvider
    {
        private const uint SHGFI_ICON = 0x000000100;
        private const uint SHGFI_SMALLICON = 0x000000001;
        private const uint SHGFI_USEFILEATTRIBUTES = 0x000000010;
        private const uint FILE_ATTRIBUTE_NORMAL = 0x00000080;

        private static readonly ConcurrentDictionary<string, Bitmap> _bitmapCache =
            new ConcurrentDictionary<string, Bitmap>(StringComparer.OrdinalIgnoreCase);

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct SHFILEINFO
        {
            public IntPtr hIcon;
            public int iIcon;
            public uint dwAttributes;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)]
            public string szDisplayName;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)]
            public string szTypeName;
        }

        [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr SHGetFileInfoW(
            string pszPath,
            uint dwFileAttributes,
            ref SHFILEINFO psfi,
            uint cbFileInfo,
            uint uFlags);

        [DllImport("user32.dll", SetLastError = true)]
        private static extern bool DestroyIcon(IntPtr hIcon);

        public static string BuildCacheKey(ArchiveEntry entry)
        {
            if (entry == null) return "file";
            if (entry.IsDirectory) return "folder";
            string ext = (Path.GetExtension(entry.Name) ?? string.Empty).ToLowerInvariant();
            return entry.IsEncrypted ? $"ext:{ext}:locked" : $"ext:{ext}";
        }

        /// <summary>
        /// Non-blocking lookup: uses ImageList or in-memory process cache immediately;
        /// returns a lightweight fallback ("file" / "locked") if SHGetFileInfoW hasn't run yet.
        /// </summary>
        public static bool TryGetCachedImageKey(ImageList imageList, ArchiveEntry entry, out string imageKey)
        {
            imageKey = "file";
            if (imageList == null || entry == null)
                return false;

            if (entry.IsDirectory)
            {
                imageKey = "folder";
                return true;
            }

            string cacheKey = BuildCacheKey(entry);
            if (imageList.Images.ContainsKey(cacheKey))
            {
                imageKey = cacheKey;
                return true;
            }

            Bitmap cachedBmp;
            if (_bitmapCache.TryGetValue(cacheKey, out cachedBmp))
            {
                lock (cachedBmp)
                {
                    imageList.Images.Add(cacheKey, (Bitmap)cachedBmp.Clone());
                }
                imageKey = cacheKey;
                return true;
            }

            imageKey = entry.IsEncrypted ? "locked" : "file";
            return false;
        }

        /// <summary>
        /// Synchronous convenience wrapper used by tests and preview header.
        /// </summary>
        public static string EnsureImageKey(ImageList imageList, ArchiveEntry entry)
        {
            string key;
            if (TryGetCachedImageKey(imageList, entry, out key))
                return key;

            string cacheKey = BuildCacheKey(entry);
            int size = imageList.ImageSize.Width > 0 ? imageList.ImageSize.Width : 18;
            Bitmap bmp = _bitmapCache.GetOrAdd(cacheKey, _ =>
                GetEntryIconBitmap(entry.Name, isDirectory: false, isEncrypted: entry.IsEncrypted, size: size));

            if (!imageList.Images.ContainsKey(cacheKey))
            {
                lock (bmp)
                {
                    imageList.Images.Add(cacheKey, (Bitmap)bmp.Clone());
                }
            }

            return cacheKey;
        }

        /// <summary>
        /// Loads any uncached per-extension Windows Shell icons on a background thread.
        /// Returns true if at least one new icon was fetched and cached.
        /// </summary>
        public static Task<bool> PreloadExtensionIconsAsync(
            IEnumerable<ArchiveEntry> entries,
            int size,
            CancellationToken token)
        {
            var pending = new Dictionary<string, ArchiveEntry>(StringComparer.OrdinalIgnoreCase);
            foreach (var entry in entries)
            {
                if (entry == null || entry.IsDirectory)
                    continue;
                string key = BuildCacheKey(entry);
                if (!_bitmapCache.ContainsKey(key) && !pending.ContainsKey(key))
                    pending[key] = entry;
            }

            if (pending.Count == 0)
                return Task.FromResult(false);

            return Task.Run(() =>
            {
                bool loadedAny = false;
                foreach (var kv in pending)
                {
                    if (token.IsCancellationRequested)
                        break;

                    if (_bitmapCache.ContainsKey(kv.Key))
                        continue;

                    var entry = kv.Value;
                    Bitmap bmp = GetEntryIconBitmap(entry.Name, isDirectory: false, isEncrypted: entry.IsEncrypted, size: size);
                    if (_bitmapCache.TryAdd(kv.Key, bmp))
                        loadedAny = true;
                    else
                        bmp.Dispose();
                }
                return loadedAny;
            }, token);
        }

        public static Bitmap GetEntryIconBitmap(string fileName, bool isDirectory, bool isEncrypted, int size = 18)
        {
            if (isDirectory)
                return ModernTheme.CreateFileTypeIcon("folder", size);

            string ext = (Path.GetExtension(fileName) ?? string.Empty).ToLowerInvariant();
            string cacheKey = isEncrypted ? $"ext:{ext}:locked" : $"ext:{ext}";

            Bitmap cached;
            if (_bitmapCache.TryGetValue(cacheKey, out cached) && cached.Width == size && cached.Height == size)
            {
                lock (cached)
                {
                    return (Bitmap)cached.Clone();
                }
            }

            Bitmap result = TryExtractShellIcon(ext, size);
            if (result == null)
            {
                result = ModernTheme.CreateFileTypeIcon(isEncrypted ? "locked" : "file", size);
            }

            if (isEncrypted)
            {
                DrawLockOverlay(result);
            }

            return result;
        }

        private static Bitmap TryExtractShellIcon(string ext, int size)
        {
            string probeName = string.IsNullOrEmpty(ext) ? "file" : ("dummy" + ext);
            var shfi = new SHFILEINFO();

            try
            {
                IntPtr ret = SHGetFileInfoW(
                    probeName,
                    FILE_ATTRIBUTE_NORMAL,
                    ref shfi,
                    (uint)Marshal.SizeOf(typeof(SHFILEINFO)),
                    SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);

                if (ret == IntPtr.Zero || shfi.hIcon == IntPtr.Zero)
                    return null;

                using (var icon = Icon.FromHandle(shfi.hIcon))
                using (var rawBmp = icon.ToBitmap())
                {
                    var scaled = new Bitmap(size, size, System.Drawing.Imaging.PixelFormat.Format32bppArgb);
                    using (var g = Graphics.FromImage(scaled))
                    {
                        g.SmoothingMode = SmoothingMode.HighQuality;
                        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                        g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                        g.Clear(Color.Transparent);
                        g.DrawImage(rawBmp, 0, 0, size, size);
                    }
                    return scaled;
                }
            }
            catch
            {
                return null;
            }
            finally
            {
                if (shfi.hIcon != IntPtr.Zero)
                {
                    try { DestroyIcon(shfi.hIcon); } catch { }
                }
            }
        }

        private static void DrawLockOverlay(Bitmap target)
        {
            int w = target.Width;
            int h = target.Height;
            float bx = w - 8.5f;
            float by = h - 8.5f;

            using (var g = Graphics.FromImage(target))
            {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                using (var halo = new SolidBrush(Color.FromArgb(235, 255, 255, 255)))
                {
                    g.FillEllipse(halo, bx - 1.5f, by - 2.2f, 10f, 10.5f);
                }
                using (var shackle = new Pen(Color.FromArgb(180, 105, 18), 1.3f))
                {
                    g.DrawArc(shackle, bx + 1.2f, by - 0.8f, 4.4f, 4.8f, 180, 180);
                }
                using (var body = new SolidBrush(Color.FromArgb(245, 158, 11)))
                using (var border = new Pen(Color.FromArgb(180, 105, 18), 0.9f))
                {
                    g.FillRectangle(body, bx + 0.4f, by + 2.4f, 6.2f, 5f);
                    g.DrawRectangle(border, bx + 0.4f, by + 2.4f, 6.2f, 5f);
                }
            }
        }
    }
}
