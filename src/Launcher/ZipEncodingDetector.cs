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
