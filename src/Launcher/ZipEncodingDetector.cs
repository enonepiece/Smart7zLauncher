using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text;

namespace Smart7zLauncher
{
    public sealed class ZipQuickAnalysis
    {
        public string McpArg { get; set; }
        public int DetectedCodePage { get; set; }
        public bool HasValidStructure { get; set; }
        public bool ShouldCreateSubFolder { get; set; } = true;
        public bool HasEncryptedEntries { get; set; }
        public HashSet<string> TopLevelItems { get; } = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    }

    /// <summary>
    /// Performs a single-pass binary scan of legacy ZIP Central Directory headers (standard EOCD + ZIP64)
    /// to detect non-UTF-8 East Asian encodings (CP932, CP936, CP950) AND simultaneously determine
    /// top-level folder structure and encryption flags in &lt;1ms without spawning 7z.exe.
    /// </summary>
    public static class ZipEncodingDetector
    {
        private const uint EndOfCentralDirSignature = 0x06054b50;
        private const uint Zip64EndOfCentralDirLocatorSignature = 0x07064b50;
        private const uint Zip64EndOfCentralDirSignature = 0x06064b50;
        private const uint CentralDirFileHeaderSignature = 0x02014b50;

        private const int MaxEocdCommentLength = 65535;
        private const int EocdMinLength = 22;
        private const int Zip64LocatorLength = 20;
        private const int CentralDirMinLength = 46;
        private const int MaxSamples = 50;
        private const ulong MaxEntriesToScan = 50000UL;

        private static readonly int[] CandidateCodePages = { 932, 936, 950 };
        private static readonly UTF8Encoding StrictUtf8 = new UTF8Encoding(false, true);

        private static readonly HashSet<string> JunkTopLevelNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
        {
            "__MACOSX",
            ".DS_Store",
            "Thumbs.db",
            "desktop.ini"
        };

        public static string DetectMcpArgument(string filePath)
        {
            return AnalyzeZip(filePath).McpArg;
        }

        private sealed class RawZipEntry
        {
            public byte[] NameBytes;
            public bool IsUtf8;
            public bool IsEncrypted;
            public long Size;
            public long PackedSize;
            public uint Crc;
            public ushort ModTime;
            public ushort ModDate;
            public uint ExternalAttr;
        }

        /// <summary>
        /// Ultra-fast native C# ZIP Central Directory reader (standard EOCD + ZIP64).
        /// Reads all entries and auto-detects legacy East Asian encodings in a single pass (~1–5ms)
        /// without spawning an external 7z.exe child process.
        /// Returns false to fall back to 7z.exe for non-ZIP, split/multi-disk, or unusual archives.
        /// </summary>
        public static bool TryFastListZipEntries(
            string filePath,
            bool autoDetectEncoding,
            string forcedMcpArg,
            out string resolvedMcpArg,
            out ArchiveListResult result)
        {
            resolvedMcpArg = autoDetectEncoding ? null : forcedMcpArg;
            result = null;

            if (string.IsNullOrEmpty(filePath) || !File.Exists(filePath))
                return false;

            if (!string.Equals(Path.GetExtension(filePath), ".zip", StringComparison.OrdinalIgnoreCase))
                return false;

            try
            {
                List<RawZipEntry> rawEntries;
                List<byte[]> nonUtf8Samples;
                if (!ReadAllCentralDirectoryEntries(filePath, out rawEntries, out nonUtf8Samples))
                    return false;

                int chosenCp = 0;
                if (autoDetectEncoding)
                {
                    if (nonUtf8Samples.Count > 0)
                    {
                        chosenCp = SelectBestCodePage(nonUtf8Samples);
                        if (chosenCp > 0)
                            resolvedMcpArg = "-mcp=" + chosenCp;
                    }
                }
                else if (!string.IsNullOrEmpty(forcedMcpArg) &&
                         forcedMcpArg.StartsWith("-mcp=", StringComparison.OrdinalIgnoreCase))
                {
                    int.TryParse(forcedMcpArg.Substring(5), out chosenCp);
                }

                Encoding fallbackEnc = null;
                if (chosenCp > 0)
                {
                    try { fallbackEnc = Encoding.GetEncoding(chosenCp); } catch { }
                }
                if (fallbackEnc == null)
                    fallbackEnc = Encoding.UTF8;

                var entryMap = new Dictionary<string, ArchiveEntry>(Math.Max(16, rawEntries.Count), StringComparer.OrdinalIgnoreCase);

                foreach (var raw in rawEntries)
                {
                    string decoded;
                    try
                    {
                        if (autoDetectEncoding)
                        {
                            decoded = (raw.IsUtf8 || IsValidUtf8(raw.NameBytes))
                                ? Encoding.UTF8.GetString(raw.NameBytes)
                                : fallbackEnc.GetString(raw.NameBytes);
                        }
                        else if (chosenCp > 0)
                        {
                            decoded = raw.IsUtf8
                                ? Encoding.UTF8.GetString(raw.NameBytes)
                                : fallbackEnc.GetString(raw.NameBytes);
                        }
                        else
                        {
                            decoded = Encoding.UTF8.GetString(raw.NameBytes);
                        }
                    }
                    catch
                    {
                        decoded = Encoding.Default.GetString(raw.NameBytes);
                    }

                    bool endsWithSlash = decoded.EndsWith("/") || decoded.EndsWith("\\");
                    string normalized = decoded.Replace('/', '\\').Trim('\\');
                    if (string.IsNullOrEmpty(normalized))
                        continue;

                    bool isDir = endsWithSlash || ((raw.ExternalAttr & 0x10U) != 0);
                    int lastSlash = normalized.LastIndexOf('\\');
                    string parent = lastSlash > 0 ? normalized.Substring(0, lastSlash) : string.Empty;
                    string name = lastSlash >= 0 ? normalized.Substring(lastSlash + 1) : normalized;

                    var entry = new ArchiveEntry
                    {
                        FullPath = normalized,
                        Name = name,
                        ParentPath = parent,
                        IsDirectory = isDir,
                        Size = isDir ? 0 : raw.Size,
                        PackedSize = isDir ? 0 : raw.PackedSize,
                        Modified = FormatDosDateTime(raw.ModDate, raw.ModTime),
                        Attributes = FormatDosAttributes(raw.ExternalAttr, isDir),
                        Crc = isDir || raw.Crc == 0 ? string.Empty : raw.Crc.ToString("X8"),
                        IsEncrypted = !isDir && raw.IsEncrypted
                    };

                    entryMap[normalized] = entry;
                }

                // Synthesize missing intermediate virtual folder entries
                var synthesized = new List<ArchiveEntry>();
                foreach (var entry in entryMap.Values)
                {
                    string parent = entry.ParentPath;
                    while (!string.IsNullOrEmpty(parent))
                    {
                        if (entryMap.ContainsKey(parent))
                            break;

                        int lastSlash = parent.LastIndexOf('\\');
                        string grandParent = lastSlash > 0 ? parent.Substring(0, lastSlash) : string.Empty;
                        string folderName = lastSlash >= 0 ? parent.Substring(lastSlash + 1) : parent;
                        synthesized.Add(new ArchiveEntry
                        {
                            FullPath = parent,
                            Name = folderName,
                            ParentPath = grandParent,
                            IsDirectory = true,
                            Size = 0,
                            PackedSize = 0,
                            Modified = string.Empty,
                            Attributes = "D",
                            Crc = string.Empty,
                            IsEncrypted = false
                        });
                        parent = grandParent;
                    }
                }

                foreach (var sDir in synthesized)
                {
                    if (!entryMap.ContainsKey(sDir.FullPath))
                        entryMap[sDir.FullPath] = sDir;
                }

                var listRes = new ArchiveListResult
                {
                    Success = true,
                    Entries = new List<ArchiveEntry>(entryMap.Values)
                };

                var byParent = new Dictionary<string, List<ArchiveEntry>>(StringComparer.OrdinalIgnoreCase);
                foreach (var e in listRes.Entries)
                {
                    string p = e.ParentPath ?? string.Empty;
                    List<ArchiveEntry> bucket;
                    if (!byParent.TryGetValue(p, out bucket))
                    {
                        bucket = new List<ArchiveEntry>();
                        byParent[p] = bucket;
                    }
                    bucket.Add(e);
                }

                listRes.EntriesByParent = byParent;
                result = listRes;
                return true;
            }
            catch
            {
                return false;
            }
        }

        private static bool ReadAllCentralDirectoryEntries(
            string filePath,
            out List<RawZipEntry> entries,
            out List<byte[]> nonUtf8Samples)
        {
            entries = new List<RawZipEntry>(64);
            nonUtf8Samples = new List<byte[]>(MaxSamples);

            using (var fs = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 65536))
            {
                long fileLength = fs.Length;
                if (fileLength < EocdMinLength)
                    return false;

                int searchLen = (int)Math.Min(fileLength, MaxEocdCommentLength + EocdMinLength);
                long searchStart = fileLength - searchLen;
                byte[] tail = new byte[searchLen];

                fs.Seek(searchStart, SeekOrigin.Begin);
                int read = ReadExactlyOrAvailable(fs, tail, 0, searchLen);
                if (read < EocdMinLength)
                    return false;

                int eocdPos = -1;
                for (int i = read - EocdMinLength; i >= 0; i--)
                {
                    if (BitConverter.ToUInt32(tail, i) == EndOfCentralDirSignature)
                    {
                        ushort commentLen = BitConverter.ToUInt16(tail, i + 20);
                        if (i + EocdMinLength + commentLen <= read)
                        {
                            eocdPos = i;
                            break;
                        }
                    }
                }

                if (eocdPos < 0)
                    return false;

                // Multi-disk / split ZIP -> let 7z.exe handle it
                ushort diskNum = BitConverter.ToUInt16(tail, eocdPos + 4);
                ushort cdStartDisk = BitConverter.ToUInt16(tail, eocdPos + 6);
                if ((diskNum != 0 && diskNum != 0xFFFF) || (cdStartDisk != 0 && cdStartDisk != 0xFFFF))
                    return false;

                long eocdOffset = searchStart + eocdPos;
                ulong totalEntries = BitConverter.ToUInt16(tail, eocdPos + 10);
                ulong cdSize = BitConverter.ToUInt32(tail, eocdPos + 12);
                ulong cdOffset = BitConverter.ToUInt32(tail, eocdPos + 16);

                if ((totalEntries == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF) &&
                    eocdOffset >= Zip64LocatorLength)
                {
                    byte[] locator = new byte[Zip64LocatorLength];
                    fs.Seek(eocdOffset - Zip64LocatorLength, SeekOrigin.Begin);
                    if (ReadExactlyOrAvailable(fs, locator, 0, Zip64LocatorLength) == Zip64LocatorLength &&
                        BitConverter.ToUInt32(locator, 0) == Zip64EndOfCentralDirLocatorSignature)
                    {
                        ulong zip64EocdOffset = BitConverter.ToUInt64(locator, 8);
                        if (zip64EocdOffset + 56 <= (ulong)fileLength)
                        {
                            byte[] zip64Eocd = new byte[56];
                            fs.Seek((long)zip64EocdOffset, SeekOrigin.Begin);
                            if (ReadExactlyOrAvailable(fs, zip64Eocd, 0, 56) == 56 &&
                                BitConverter.ToUInt32(zip64Eocd, 0) == Zip64EndOfCentralDirSignature)
                            {
                                totalEntries = BitConverter.ToUInt64(zip64Eocd, 32);
                                cdSize = BitConverter.ToUInt64(zip64Eocd, 40);
                                cdOffset = BitConverter.ToUInt64(zip64Eocd, 48);
                            }
                        }
                    }
                }

                // Sanity bounds: read entire Central Directory in a single bulk I/O buffer (up to 64 MB)
                if (cdOffset >= (ulong)fileLength || cdSize > 64UL * 1024 * 1024 || cdOffset + cdSize > (ulong)fileLength)
                    return false;

                byte[] cdBuf = new byte[(int)cdSize];
                fs.Seek((long)cdOffset, SeekOrigin.Begin);
                if (ReadExactlyOrAvailable(fs, cdBuf, 0, cdBuf.Length) < cdBuf.Length)
                    return false;

                int pos = 0;
                int limit = cdBuf.Length;
                entries = new List<RawZipEntry>((int)Math.Min(totalEntries, 200000UL));

                for (ulong idx = 0; idx < totalEntries && pos + CentralDirMinLength <= limit; idx++)
                {
                    if (BitConverter.ToUInt32(cdBuf, pos) != CentralDirFileHeaderSignature)
                        return false;

                    ushort bitFlag = BitConverter.ToUInt16(cdBuf, pos + 8);
                    ushort modTime = BitConverter.ToUInt16(cdBuf, pos + 12);
                    ushort modDate = BitConverter.ToUInt16(cdBuf, pos + 14);
                    uint crc = BitConverter.ToUInt32(cdBuf, pos + 16);
                    uint compSize32 = BitConverter.ToUInt32(cdBuf, pos + 20);
                    uint uncompSize32 = BitConverter.ToUInt32(cdBuf, pos + 24);
                    ushort nameLen = BitConverter.ToUInt16(cdBuf, pos + 28);
                    ushort extraLen = BitConverter.ToUInt16(cdBuf, pos + 30);
                    ushort commentLen = BitConverter.ToUInt16(cdBuf, pos + 32);
                    uint extAttr = BitConverter.ToUInt32(cdBuf, pos + 38);

                    int nextPos = pos + CentralDirMinLength + nameLen + extraLen + commentLen;
                    if (nextPos > limit)
                        return false;

                    long size = uncompSize32;
                    long packedSize = compSize32;

                    // Parse ZIP64 Extended Information Extra Field (Header ID 0x0001) if needed
                    if ((uncompSize32 == 0xFFFFFFFF || compSize32 == 0xFFFFFFFF) && extraLen >= 4)
                    {
                        int exPos = pos + CentralDirMinLength + nameLen;
                        int exEnd = exPos + extraLen;
                        while (exPos + 4 <= exEnd)
                        {
                            ushort headerId = BitConverter.ToUInt16(cdBuf, exPos);
                            ushort dataSize = BitConverter.ToUInt16(cdBuf, exPos + 2);
                            exPos += 4;
                            if (exPos + dataSize > exEnd)
                                break;
                            if (headerId == 0x0001)
                            {
                                int fPos = exPos;
                                if (uncompSize32 == 0xFFFFFFFF && fPos + 8 <= exPos + dataSize)
                                {
                                    size = (long)BitConverter.ToUInt64(cdBuf, fPos);
                                    fPos += 8;
                                }
                                if (compSize32 == 0xFFFFFFFF && fPos + 8 <= exPos + dataSize)
                                {
                                    packedSize = (long)BitConverter.ToUInt64(cdBuf, fPos);
                                }
                                break;
                            }
                            exPos += dataSize;
                        }
                    }

                    byte[] nameBytes = new byte[nameLen];
                    if (nameLen > 0)
                        Buffer.BlockCopy(cdBuf, pos + CentralDirMinLength, nameBytes, 0, nameLen);

                    bool isUtf8 = (bitFlag & 0x0800) != 0;
                    if (!isUtf8 && nonUtf8Samples.Count < MaxSamples && nameLen > 0 &&
                        ContainsHighByte(nameBytes) && !IsValidUtf8(nameBytes))
                    {
                        nonUtf8Samples.Add(nameBytes);
                    }

                    entries.Add(new RawZipEntry
                    {
                        NameBytes = nameBytes,
                        IsUtf8 = isUtf8,
                        IsEncrypted = (bitFlag & 0x0001) != 0,
                        Size = size,
                        PackedSize = packedSize,
                        Crc = crc,
                        ModTime = modTime,
                        ModDate = modDate,
                        ExternalAttr = extAttr
                    });

                    pos = nextPos;
                }

                return true;
            }
        }

        private static string FormatDosDateTime(ushort dosDate, ushort dosTime)
        {
            if (dosDate == 0 && dosTime == 0)
                return string.Empty;

            int year = ((dosDate >> 9) & 0x7F) + 1980;
            int month = (dosDate >> 5) & 0x0F;
            int day = dosDate & 0x1F;
            int hour = (dosTime >> 11) & 0x1F;
            int minute = (dosTime >> 5) & 0x3F;
            int second = (dosTime & 0x1F) * 2;

            if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59)
                return string.Empty;

            return $"{year:D4}-{month:D2}-{day:D2} {hour:D2}:{minute:D2}:{second:D2}";
        }

        private static string FormatDosAttributes(uint externalAttr, bool isDir)
        {
            if (isDir)
                return "D";

            uint dos = externalAttr & 0xFFU;
            if ((dos & 0x20U) != 0)
                return "A";
            return string.Empty;
        }

        public static ZipQuickAnalysis AnalyzeZip(string filePath)
        {
            var analysis = new ZipQuickAnalysis();
            if (string.IsNullOrEmpty(filePath) || !File.Exists(filePath))
                return analysis;

            string ext = Path.GetExtension(filePath);
            if (!string.Equals(ext, ".zip", StringComparison.OrdinalIgnoreCase))
                return analysis;

            List<byte[]> nonUtf8Samples;
            List<Tuple<byte[], bool>> topLevelRawSamples;
            try
            {
                ReadCentralDirectory(filePath, analysis, out nonUtf8Samples, out topLevelRawSamples);
            }
            catch
            {
                analysis.HasValidStructure = false;
                return analysis;
            }

            if (nonUtf8Samples != null && nonUtf8Samples.Count > 0)
            {
                int bestCp = SelectBestCodePage(nonUtf8Samples);
                if (bestCp > 0)
                {
                    analysis.DetectedCodePage = bestCp;
                    analysis.McpArg = "-mcp=" + bestCp;
                }
            }

            // Decode top-level segment names using the detected codepage (or UTF-8) for accurate conflict checks
            if (analysis.HasValidStructure && topLevelRawSamples != null)
            {
                Encoding fallbackEnc = null;
                if (analysis.DetectedCodePage > 0)
                {
                    try { fallbackEnc = Encoding.GetEncoding(analysis.DetectedCodePage); } catch { }
                }
                if (fallbackEnc == null)
                    fallbackEnc = Encoding.Default;

                foreach (var pair in topLevelRawSamples)
                {
                    byte[] rawName = pair.Item1;
                    bool isUtf8Flag = pair.Item2;
                    string decoded;
                    try
                    {
                        decoded = (isUtf8Flag || IsValidUtf8(rawName))
                            ? Encoding.UTF8.GetString(rawName)
                            : fallbackEnc.GetString(rawName);
                    }
                    catch
                    {
                        continue;
                    }

                    string normalized = decoded.Replace('/', '\\').TrimStart('\\');
                    if (string.IsNullOrEmpty(normalized))
                        continue;

                    int slash = normalized.IndexOf('\\');
                    string topName = slash >= 0 ? normalized.Substring(0, slash) : normalized;
                    if (string.IsNullOrEmpty(topName) || topName == "." || topName == "..")
                        continue;

                    if (JunkTopLevelNames.Contains(topName))
                        continue;

                    analysis.TopLevelItems.Add(topName);
                }

                analysis.ShouldCreateSubFolder = analysis.TopLevelItems.Count > 1;
            }

            return analysis;
        }

        private static void ReadCentralDirectory(
            string filePath,
            ZipQuickAnalysis analysis,
            out List<byte[]> nonUtf8Samples,
            out List<Tuple<byte[], bool>> topLevelRawSamples)
        {
            nonUtf8Samples = new List<byte[]>(MaxSamples);
            topLevelRawSamples = new List<Tuple<byte[], bool>>(64);
            var seenTopBytes = new HashSet<string>(StringComparer.Ordinal);

            using (var fs = new FileStream(filePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 65536))
            {
                long fileLength = fs.Length;
                if (fileLength < EocdMinLength)
                    return;

                int searchLen = (int)Math.Min(fileLength, MaxEocdCommentLength + EocdMinLength);
                long searchStart = fileLength - searchLen;
                byte[] tail = new byte[searchLen];

                fs.Seek(searchStart, SeekOrigin.Begin);
                int read = ReadExactlyOrAvailable(fs, tail, 0, searchLen);
                if (read < EocdMinLength)
                    return;

                int eocdPosInTail = -1;
                for (int i = read - EocdMinLength; i >= 0; i--)
                {
                    if (BitConverter.ToUInt32(tail, i) == EndOfCentralDirSignature)
                    {
                        ushort commentLen = BitConverter.ToUInt16(tail, i + 20);
                        if (i + EocdMinLength + commentLen <= read)
                        {
                            eocdPosInTail = i;
                            break;
                        }
                    }
                }

                if (eocdPosInTail < 0)
                    return;

                long eocdOffset = searchStart + eocdPosInTail;
                ulong totalEntries = BitConverter.ToUInt16(tail, eocdPosInTail + 10);
                ulong cdSize = BitConverter.ToUInt32(tail, eocdPosInTail + 12);
                ulong cdOffset = BitConverter.ToUInt32(tail, eocdPosInTail + 16);

                // Check for ZIP64 indicators
                if ((totalEntries == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF) &&
                    eocdOffset >= Zip64LocatorLength)
                {
                    byte[] locator = new byte[Zip64LocatorLength];
                    fs.Seek(eocdOffset - Zip64LocatorLength, SeekOrigin.Begin);
                    if (ReadExactlyOrAvailable(fs, locator, 0, Zip64LocatorLength) == Zip64LocatorLength &&
                        BitConverter.ToUInt32(locator, 0) == Zip64EndOfCentralDirLocatorSignature)
                    {
                        ulong zip64EocdOffset = BitConverter.ToUInt64(locator, 8);
                        if (zip64EocdOffset + 56 <= (ulong)fileLength)
                        {
                            byte[] zip64Eocd = new byte[56];
                            fs.Seek((long)zip64EocdOffset, SeekOrigin.Begin);
                            if (ReadExactlyOrAvailable(fs, zip64Eocd, 0, 56) == 56 &&
                                BitConverter.ToUInt32(zip64Eocd, 0) == Zip64EndOfCentralDirSignature)
                            {
                                totalEntries = BitConverter.ToUInt64(zip64Eocd, 32);
                                cdSize = BitConverter.ToUInt64(zip64Eocd, 40);
                                cdOffset = BitConverter.ToUInt64(zip64Eocd, 48);
                            }
                        }
                    }
                }

                if (cdOffset >= (ulong)fileLength)
                    return;

                fs.Seek((long)cdOffset, SeekOrigin.Begin);
                byte[] header = new byte[CentralDirMinLength];
                ulong entriesToRead = Math.Min(totalEntries, MaxEntriesToScan);
                ulong scanned = 0;

                for (ulong idx = 0; idx < entriesToRead; idx++)
                {
                    if (fs.Position + CentralDirMinLength > fileLength)
                        break;

                    if (ReadExactlyOrAvailable(fs, header, 0, CentralDirMinLength) < CentralDirMinLength)
                        break;

                    if (BitConverter.ToUInt32(header, 0) != CentralDirFileHeaderSignature)
                        break;

                    ushort bitFlag = BitConverter.ToUInt16(header, 8);
                    ushort fileNameLen = BitConverter.ToUInt16(header, 28);
                    ushort extraLen = BitConverter.ToUInt16(header, 30);
                    ushort commentLen = BitConverter.ToUInt16(header, 32);

                    if (fs.Position + fileNameLen + extraLen + commentLen > fileLength)
                        break;

                    if ((bitFlag & 0x0001) != 0)
                        analysis.HasEncryptedEntries = true;

                    bool isUtf8Flag = (bitFlag & 0x0800) != 0;
                    bool needNameForEncoding = !isUtf8Flag && nonUtf8Samples.Count < MaxSamples;
                    bool needNameForStructure = topLevelRawSamples.Count < 16;

                    if ((needNameForEncoding || needNameForStructure) && fileNameLen > 0)
                    {
                        byte[] nameBytes = new byte[fileNameLen];
                        if (ReadExactlyOrAvailable(fs, nameBytes, 0, fileNameLen) < fileNameLen)
                            break;

                        if (needNameForEncoding && ContainsHighByte(nameBytes) && !IsValidUtf8(nameBytes))
                        {
                            nonUtf8Samples.Add(nameBytes);
                        }

                        if (needNameForStructure)
                        {
                            int segLen = FindFirstSlashIndex(nameBytes);
                            byte[] topSeg = segLen >= 0 ? Slice(nameBytes, segLen) : nameBytes;
                            if (topSeg.Length > 0)
                            {
                                string rawKey = Convert.ToBase64String(topSeg);
                                if (seenTopBytes.Add(rawKey))
                                {
                                    topLevelRawSamples.Add(Tuple.Create(topSeg, isUtf8Flag));
                                }
                            }
                        }
                    }
                    else if (fileNameLen > 0)
                    {
                        fs.Seek(fileNameLen, SeekOrigin.Current);
                    }

                    long skip = extraLen + commentLen;
                    if (skip > 0)
                    {
                        fs.Seek(skip, SeekOrigin.Current);
                    }

                    scanned++;

                    // Fast exit when we already have enough encoding samples, >2 top-level items, and encryption info
                    if (nonUtf8Samples.Count >= MaxSamples && topLevelRawSamples.Count >= 6 && analysis.HasEncryptedEntries)
                        break;
                }

                // Only trust structural shortcut if we scanned every entry or already confirmed >1 valid top-level item
                if (scanned == totalEntries && totalEntries > 0)
                    analysis.HasValidStructure = true;
                else if (topLevelRawSamples.Count >= 6)
                    analysis.HasValidStructure = true;
            }
        }

        private static int FindFirstSlashIndex(byte[] data)
        {
            for (int i = 0; i < data.Length; i++)
            {
                if (data[i] == (byte)'/' || data[i] == (byte)'\\')
                    return i;
            }
            return -1;
        }

        private static byte[] Slice(byte[] data, int length)
        {
            var copy = new byte[length];
            Buffer.BlockCopy(data, 0, copy, 0, length);
            return copy;
        }

        private static int SelectBestCodePage(List<byte[]> samples)
        {
            int bestCodePage = 0;
            long bestScore = long.MinValue;
            int systemAnsi = GetPreferredSystemCodePage();

            foreach (int cp in CandidateCodePages)
            {
                Encoding enc;
                try
                {
                    enc = Encoding.GetEncoding(cp, EncoderFallback.ExceptionFallback, DecoderFallback.ExceptionFallback);
                }
                catch
                {
                    continue;
                }

                bool valid = true;
                long score = 0;

                foreach (byte[] raw in samples)
                {
                    string decoded;
                    try
                    {
                        decoded = enc.GetString(raw);
                    }
                    catch (DecoderFallbackException)
                    {
                        valid = false;
                        break;
                    }

                    score += ScoreDecodedString(decoded);
                    score += ScoreRawCommonRangeBonus(cp, raw);
                }

                if (!valid)
                    continue;

                if (score > bestScore)
                {
                    bestScore = score;
                    bestCodePage = cp;
                }
                else if (score == bestScore && bestCodePage != 0)
                {
                    if (GetTieBreakPriority(cp, systemAnsi) > GetTieBreakPriority(bestCodePage, systemAnsi))
                    {
                        bestCodePage = cp;
                    }
                }
            }

            return bestCodePage;
        }

        private static long ScoreDecodedString(string text)
        {
            long score = 0;
            for (int i = 0; i < text.Length; i++)
            {
                char ch = text[i];

                if (ch < 0x80)
                {
                    if (ch < 0x20 || ch == 0x7F)
                        score -= 20;
                    continue;
                }

                if (ch >= 0x0080 && ch <= 0x009F)
                {
                    score -= 20;
                }
                else if ((ch >= 0x3040 && ch <= 0x309F) || (ch >= 0x30A0 && ch <= 0x30FF))
                {
                    score += 6;
                }
                else if (ch >= 0x4E00 && ch <= 0x9FFF)
                {
                    score += 2;
                }
                else if ((ch >= 0x3000 && ch <= 0x303F) || (ch >= 0xFF01 && ch <= 0xFF5E))
                {
                    score += 1;
                }
                else if (ch >= 0xFF61 && ch <= 0xFF9F)
                {
                    score -= 3;
                }
                else if ((ch >= 0x00A0 && ch <= 0x04FF) || (ch >= 0x2500 && ch <= 0x257F))
                {
                    score -= 4;
                }
                else if ((ch >= 0xE000 && ch <= 0xF8FF) || (ch >= 0xF900 && ch <= 0xFAFF))
                {
                    score -= 6;
                }
            }

            return score;
        }

        private static long ScoreRawCommonRangeBonus(int codePage, byte[] raw)
        {
            if (codePage != 936 && codePage != 950)
                return 0;

            long bonus = 0;
            for (int i = 0; i < raw.Length; i++)
            {
                byte b0 = raw[i];
                if (b0 < 0x80)
                    continue;

                if (i + 1 >= raw.Length)
                    break;

                byte b1 = raw[i + 1];
                i++;

                if (codePage == 936)
                {
                    if (b0 >= 0xB0 && b0 <= 0xD7 && b1 >= 0xA1 && b1 <= 0xFE)
                        bonus += 3;
                    else if (b0 >= 0xA1 && b0 <= 0xA9 && b1 >= 0xA1 && b1 <= 0xFE)
                        bonus += 1;
                    else
                        bonus -= 2;
                }
                else if (codePage == 950)
                {
                    bool validTrail = (b1 >= 0x40 && b1 <= 0x7E) || (b1 >= 0xA1 && b1 <= 0xFE);
                    if (!validTrail)
                        bonus -= 2;
                    else if (b0 >= 0xA4 && b0 <= 0xC6 && (b0 < 0xC6 || b1 <= 0x7E))
                        bonus += 3;
                    else if (b0 >= 0xA1 && b0 <= 0xA3)
                        bonus += 1;
                    else
                        bonus -= 2;
                }
            }

            return bonus;
        }

        private static int GetPreferredSystemCodePage()
        {
            try
            {
                int cp = CultureInfo.CurrentCulture.TextInfo.ANSICodePage;
                if (cp == 932 || cp == 936 || cp == 950)
                    return cp;
            }
            catch
            {
            }
            return 0;
        }

        private static int GetTieBreakPriority(int cp, int systemAnsi)
        {
            if (cp == systemAnsi)
                return 100;

            switch (cp)
            {
                case 950: return 3;
                case 936: return 2;
                case 932: return 1;
                default: return 0;
            }
        }

        private static bool ContainsHighByte(byte[] data)
        {
            for (int i = 0; i < data.Length; i++)
            {
                if (data[i] >= 0x80)
                    return true;
            }
            return false;
        }

        private static bool IsValidUtf8(byte[] data)
        {
            try
            {
                StrictUtf8.GetString(data);
                return true;
            }
            catch (DecoderFallbackException)
            {
                return false;
            }
        }

        private static int ReadExactlyOrAvailable(Stream stream, byte[] buffer, int offset, int count)
        {
            int totalRead = 0;
            while (totalRead < count)
            {
                int r = stream.Read(buffer, offset + totalRead, count - totalRead);
                if (r <= 0)
                    break;
                totalRead += r;
            }
            return totalRead;
        }
    }
}
