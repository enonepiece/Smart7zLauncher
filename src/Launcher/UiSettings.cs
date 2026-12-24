using System;
using Microsoft.Win32;

namespace Smart7zLauncher
{
    public sealed class UiSettings
    {
        private const string RegistryPath = @"Software\Smart7zLauncher\UI";

        public int WindowWidth { get; set; } = 1160;
        public int WindowHeight { get; set; } = 720;
        public bool WindowMaximized { get; set; }
        public int OuterSplitterDistance { get; set; } = 240;
        public int LeftSplitterDistance { get; set; } = 180;
        public bool PreviewVisible { get; set; } = true;
        public bool OpenFolderAfterExtract { get; set; } = false;
        public string ThemeMode { get; set; } = "Auto"; // Auto, Light, Dark

        // Remembered compression settings
        public string LastCompressFormat { get; set; } = ".zip";
        public int LastCompressLevel { get; set; } = 2; // 0=Store, 1=Fast, 2=Normal, 3=Ultra
        public string LastZipEncryption { get; set; } = "AES256";
        public bool LastEncrypt7zNames { get; set; } = false;
        public int LastSplitVolumeIndex { get; set; } = 0;

        // Cached 7-Zip path for instant startup
        public string CachedSevenZipPath { get; set; } = string.Empty;
        public int CachedSevenZipMajor { get; set; } = 0;

        // 7-Zip update check state
        public string LastSevenZipUpdateCheckDate { get; set; } = string.Empty;
        public string IgnoredSevenZipVersion { get; set; } = string.Empty;

        public static UiSettings Load()
        {
            var s = new UiSettings();
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(RegistryPath, writable: false))
                {
                    if (key == null)
                        return s;

                    s.WindowWidth = ReadInt(key, "WindowWidth", s.WindowWidth, 700, 4000);
                    s.WindowHeight = ReadInt(key, "WindowHeight", s.WindowHeight, 480, 3000);
                    s.WindowMaximized = ReadInt(key, "WindowMaximized", 0, 0, 1) == 1;
                    s.OuterSplitterDistance = ReadInt(key, "OuterSplitterDistance", s.OuterSplitterDistance, 160, 1200);
                    s.LeftSplitterDistance = ReadInt(key, "LeftSplitterDistance", s.LeftSplitterDistance, 80, 1600);
                    s.PreviewVisible = ReadInt(key, "PreviewVisible", 1, 0, 1) == 1;
                    s.OpenFolderAfterExtract = ReadInt(key, "OpenFolderAfterExtract", 0, 0, 1) == 1;

                    string theme = key.GetValue("ThemeMode") as string;
                    if (theme == "Auto" || theme == "Light" || theme == "Dark")
                        s.ThemeMode = theme;

                    string fmt = key.GetValue("LastCompressFormat") as string;
                    if (fmt == ".zip" || fmt == ".7z" || fmt == ".tar.gz" || fmt == ".tar.xz")
                        s.LastCompressFormat = fmt;

                    s.LastCompressLevel = ReadInt(key, "LastCompressLevel", s.LastCompressLevel, 0, 3);

                    string zipEnc = key.GetValue("LastZipEncryption") as string;
                    if (zipEnc == "AES256" || zipEnc == "ZipCrypto")
                        s.LastZipEncryption = zipEnc;

                    s.LastEncrypt7zNames = ReadInt(key, "LastEncrypt7zNames", 0, 0, 1) == 1;
                    s.LastSplitVolumeIndex = ReadInt(key, "LastSplitVolumeIndex", s.LastSplitVolumeIndex, 0, 4);
                    s.CachedSevenZipPath = key.GetValue("CachedSevenZipPath") as string ?? string.Empty;
                    s.CachedSevenZipMajor = ReadInt(key, "CachedSevenZipMajor", 0, 0, 999);
                    s.LastSevenZipUpdateCheckDate = key.GetValue("LastSevenZipUpdateCheckDate") as string ?? string.Empty;
                    s.IgnoredSevenZipVersion = key.GetValue("IgnoredSevenZipVersion") as string ?? string.Empty;
                }
            }
            catch
            {
            }

            return s;
        }

        public void Save()
        {
            try
            {
                using (var key = Registry.CurrentUser.CreateSubKey(RegistryPath))
                {
                    key.SetValue("WindowWidth", Math.Max(700, WindowWidth), RegistryValueKind.DWord);
                    key.SetValue("WindowHeight", Math.Max(480, WindowHeight), RegistryValueKind.DWord);
                    key.SetValue("WindowMaximized", WindowMaximized ? 1 : 0, RegistryValueKind.DWord);
                    key.SetValue("OuterSplitterDistance", Math.Max(160, OuterSplitterDistance), RegistryValueKind.DWord);
                    key.SetValue("LeftSplitterDistance", Math.Max(80, LeftSplitterDistance), RegistryValueKind.DWord);
                    key.SetValue("PreviewVisible", PreviewVisible ? 1 : 0, RegistryValueKind.DWord);
                    key.SetValue("OpenFolderAfterExtract", OpenFolderAfterExtract ? 1 : 0, RegistryValueKind.DWord);
                    key.SetValue("ThemeMode", string.IsNullOrEmpty(ThemeMode) ? "Auto" : ThemeMode, RegistryValueKind.String);
                    key.SetValue("LastCompressFormat", string.IsNullOrEmpty(LastCompressFormat) ? ".zip" : LastCompressFormat, RegistryValueKind.String);
                    key.SetValue("LastCompressLevel", Math.Max(0, Math.Min(3, LastCompressLevel)), RegistryValueKind.DWord);
                    key.SetValue("LastZipEncryption", LastZipEncryption == "ZipCrypto" ? "ZipCrypto" : "AES256", RegistryValueKind.String);
                    key.SetValue("LastEncrypt7zNames", LastEncrypt7zNames ? 1 : 0, RegistryValueKind.DWord);
                    key.SetValue("LastSplitVolumeIndex", Math.Max(0, Math.Min(4, LastSplitVolumeIndex)), RegistryValueKind.DWord);
                    if (!string.IsNullOrEmpty(CachedSevenZipPath))
                        key.SetValue("CachedSevenZipPath", CachedSevenZipPath, RegistryValueKind.String);
                    key.SetValue("CachedSevenZipMajor", Math.Max(0, CachedSevenZipMajor), RegistryValueKind.DWord);
                    key.SetValue("LastSevenZipUpdateCheckDate", LastSevenZipUpdateCheckDate ?? string.Empty, RegistryValueKind.String);
                    key.SetValue("IgnoredSevenZipVersion", IgnoredSevenZipVersion ?? string.Empty, RegistryValueKind.String);
                }
            }
            catch
            {
            }
        }

        private static int ReadInt(RegistryKey key, string name, int defaultVal, int minVal, int maxVal)
        {
            object raw = key.GetValue(name);
            if (raw == null)
                return defaultVal;

            int val;
            if (raw is int i)
                val = i;
            else if (!int.TryParse(raw.ToString(), out val))
                return defaultVal;

            if (val < minVal) return minVal;
            if (val > maxVal) return maxVal;
            return val;
        }
    }
}
