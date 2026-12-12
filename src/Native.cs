// Classic Trilogy Enhanced - native helpers for the launcher.
// Part of the launcher (.NET Framework 4.8).
//
// - SectorImage / IsoFs: read files straight out of .iso and raw .bin images
//   (ISO9660 with Joliet long names), no mounting needed.
// - IsCab: InstallShield cabinet reader. Format logic ported from unshield
//   (https://github.com/twogood/unshield):
//     Copyright (c) 2003 David Eriksson <twogood@users.sourceforge.net>
//     Released under the MIT License.
// - BinImage.ToIso: convert a raw .bin data track to a mountable .iso.

using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;

namespace Cte
{
    // ------------------------------------------------------------------
    // Disc images
    // ------------------------------------------------------------------

    public class SectorImage : IDisposable
    {
        private FileStream file;
        private int sectorSize;
        private int dataOffset;
        private long startSector;

        public SectorImage(string path, int sectorSize, int dataOffset, long startSector)
        {
            this.file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
            this.sectorSize = sectorSize;
            this.dataOffset = dataOffset;
            this.startSector = startSector;
        }

        public long SectorCount
        {
            get { return file.Length / sectorSize - startSector; }
        }

        // Reads `count` logical 2048-byte sectors starting at `lba` into buf.
        public int Read(long lba, byte[] buf, int bufOffset, int count)
        {
            int total = 0;
            if (sectorSize == 2048)
            {
                file.Seek((startSector + lba) * 2048L, SeekOrigin.Begin);
                int want = count * 2048;
                while (total < want)
                {
                    int k = file.Read(buf, bufOffset + total, want - total);
                    if (k <= 0) break;
                    total += k;
                }
                return total;
            }
            for (int s = 0; s < count; s++)
            {
                file.Seek((startSector + lba + s) * (long)sectorSize + dataOffset, SeekOrigin.Begin);
                int got = 0;
                while (got < 2048)
                {
                    int k = file.Read(buf, bufOffset + total + got, 2048 - got);
                    if (k <= 0) break;
                    got += k;
                }
                total += got;
                if (got < 2048) break;
            }
            return total;
        }

        public void Dispose()
        {
            if (file != null) { file.Dispose(); file = null; }
        }
    }

    public class IsoEntry
    {
        public string Path;
        public long Lba;
        public long Size;
    }

    public class IsoFs : IDisposable
    {
        private SectorImage img;
        public string Label = "";
        public bool Joliet;
        public Dictionary<string, IsoEntry> Files = new Dictionary<string, IsoEntry>(StringComparer.OrdinalIgnoreCase);

        // sectorSize 2048 for .iso; 2352 (+16 MODE1 / +24 MODE2) for raw .bin
        public IsoFs(string path, int sectorSize, int dataOffset, long startSector)
        {
            img = new SectorImage(path, sectorSize, dataOffset, startSector);
            byte[] root = null, joliet = null;
            byte[] vd = new byte[2048];
            for (long lba = 16; lba < 64; lba++)
            {
                if (img.Read(lba, vd, 0, 1) < 2048) break;
                if (vd[1] != 'C' || vd[2] != 'D' || vd[3] != '0' || vd[4] != '0' || vd[5] != '1') break;
                if (vd[0] == 1 && root == null)
                {
                    Label = Encoding.ASCII.GetString(vd, 40, 32).Trim();
                    root = Slice(vd, 156, 34);
                }
                else if (vd[0] == 2 && vd[88] == '%' && vd[89] == '/' && (vd[90] == '@' || vd[90] == 'C' || vd[90] == 'E'))
                {
                    joliet = Slice(vd, 156, 34);
                }
                else if (vd[0] == 255) break;
            }
            if (root == null) { img.Dispose(); throw new InvalidDataException("Not an ISO9660 disk image."); }
            Joliet = joliet != null;
            byte[] rec = Joliet ? joliet : root;
            Walk(BitConverter.ToUInt32(rec, 2), BitConverter.ToUInt32(rec, 10), "", 0);
        }

        private static byte[] Slice(byte[] a, int off, int len)
        {
            byte[] r = new byte[len];
            Array.Copy(a, off, r, 0, len);
            return r;
        }

        private string DecodeName(byte[] d, int off, int len)
        {
            string n = Joliet ? Encoding.BigEndianUnicode.GetString(d, off, len) : Encoding.ASCII.GetString(d, off, len);
            int semi = n.IndexOf(';');
            if (semi >= 0) n = n.Substring(0, semi);
            if (!Joliet && n.EndsWith(".")) n = n.Substring(0, n.Length - 1);
            return n;
        }

        private void Walk(long lba, long size, string prefix, int depth)
        {
            if (depth > 32 || size <= 0 || size > (64L << 20)) return;
            int sectors = (int)((size + 2047) / 2048);
            byte[] data = new byte[sectors * 2048];
            img.Read(lba, data, 0, sectors);
            long pos = 0;
            while (pos < size)
            {
                int len = data[pos];
                if (len == 0) { pos = (pos / 2048 + 1) * 2048; continue; }
                if (pos + len > data.Length || len < 34) break;
                int p = (int)pos;
                uint ext = BitConverter.ToUInt32(data, p + 2);
                uint dlen = BitConverter.ToUInt32(data, p + 10);
                byte flags = data[p + 25];
                int nlen = data[p + 32];
                pos += len;
                if (nlen == 1 && (data[p + 33] == 0 || data[p + 33] == 1)) continue;
                string name = DecodeName(data, p + 33, nlen);
                string path = prefix + name;
                if ((flags & 2) != 0) Walk(ext, dlen, path + "/", depth + 1);
                else
                {
                    IsoEntry e = new IsoEntry();
                    e.Path = path; e.Lba = ext; e.Size = dlen;
                    Files[path] = e;
                }
            }
        }

        private static string Norm(string path)
        {
            return path.Replace('\\', '/').TrimStart('/');
        }

        public bool Exists(string path) { return Files.ContainsKey(Norm(path)); }

        public IsoEntry Get(string path)
        {
            IsoEntry e;
            return Files.TryGetValue(Norm(path), out e) ? e : null;
        }

        public Stream Open(string path)
        {
            IsoEntry e = Get(path);
            if (e == null) throw new FileNotFoundException("Not on the disk: " + path);
            return new IsoFileStream(img, e.Lba, e.Size);
        }

        public byte[] ReadAll(string path)
        {
            using (Stream s = Open(path))
            {
                byte[] b = new byte[s.Length];
                int got = 0;
                while (got < b.Length) { int k = s.Read(b, got, b.Length - got); if (k <= 0) break; got += k; }
                return b;
            }
        }

        // Copies a file from the disc to the local filesystem.
        public void CopyTo(string path, string destination)
        {
            string dir = System.IO.Path.GetDirectoryName(destination);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            using (Stream s = Open(path))
            using (FileStream o = new FileStream(destination, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20))
            {
                byte[] buf = new byte[1 << 20];
                int k;
                while ((k = s.Read(buf, 0, buf.Length)) > 0) o.Write(buf, 0, k);
            }
        }

        public void Dispose()
        {
            if (img != null) { img.Dispose(); img = null; }
        }
    }

    // Seekable read-only view of one file inside a disc image.
    public class IsoFileStream : Stream
    {
        private SectorImage img;
        private long lba, length, position;
        private byte[] cache = new byte[32 * 2048];
        private long cacheStart = -1;
        private int cacheLen;

        public IsoFileStream(SectorImage img, long lba, long length)
        {
            this.img = img; this.lba = lba; this.length = length;
        }

        public override bool CanRead { get { return true; } }
        public override bool CanSeek { get { return true; } }
        public override bool CanWrite { get { return false; } }
        public override long Length { get { return length; } }
        public override long Position { get { return position; } set { position = value; } }
        public override void Flush() { }
        public override void SetLength(long value) { throw new NotSupportedException(); }
        public override void Write(byte[] buffer, int offset, int count) { throw new NotSupportedException(); }

        public override long Seek(long offset, SeekOrigin origin)
        {
            if (origin == SeekOrigin.Begin) position = offset;
            else if (origin == SeekOrigin.Current) position += offset;
            else position = length + offset;
            return position;
        }

        public override int Read(byte[] buffer, int offset, int count)
        {
            int total = 0;
            while (count > 0 && position < length)
            {
                long sector = position / 2048;
                if (cacheStart < 0 || sector < cacheStart || sector >= cacheStart + cacheLen / 2048)
                {
                    cacheStart = sector;
                    cacheLen = img.Read(lba + sector, cache, 0, 32);
                    if (cacheLen <= 0) break;
                }
                int inCache = (int)(position - cacheStart * 2048);
                int n = Math.Min(count, cacheLen - inCache);
                n = (int)Math.Min(n, length - position);
                if (n <= 0) break;
                Buffer.BlockCopy(cache, inCache, buffer, offset, n);
                position += n; offset += n; count -= n; total += n;
            }
            return total;
        }
    }

    public static class BinImage
    {
        // Copies the 2048 data bytes of each raw sector into a plain .iso.
        public static long ToIso(string bin, string iso, long startSector, long sectorCount, int sectorSize, int dataOffset)
        {
            using (FileStream i = new FileStream(bin, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 20))
            using (FileStream o = new FileStream(iso, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20))
            {
                i.Seek(startSector * sectorSize, SeekOrigin.Begin);
                byte[] buf = new byte[sectorSize];
                long n = 0;
                while (sectorCount < 0 || n < sectorCount)
                {
                    int r = 0;
                    while (r < sectorSize) { int k = i.Read(buf, r, sectorSize - r); if (k <= 0) break; r += k; }
                    if (r < sectorSize) break;
                    o.Write(buf, dataOffset, 2048);
                    n++;
                }
                return n;
            }
        }
    }

    // ------------------------------------------------------------------
    // InstallShield cabinets (port of unshield's format logic, MIT)
    // ------------------------------------------------------------------

    public class CabFileInfo
    {
        public bool InCabinet = true;
        public int Index;
        public string Name;
        public string Directory;
        public string Group;
        public long Size;
    }

    public class IsCab
    {
        private const uint CabSignature = 0x28635349;
        private const int FileSplit = 1, FileObfuscated = 2, FileCompressed = 4, FileInvalid = 8;
        private const int LinkPrev = 1;

        private class Fd
        {
            public uint NameOffset, DirIndex;
            public int Flags;
            public ulong Expanded, Compressed, DataOffset;
            public byte[] Md5;
            public uint LinkPrev, LinkNext;
            public int LinkFlags;
            public int Volume;
        }

        private class Reader
        {
            public Fd F;
            public int Index;
            public Stream File;
            public int Volume;
            public ulong Left;
            public uint Seed;
            public uint FirstIndex, LastIndex;
        }

        // Where the cabinet volumes live: a folder on disk or a folder on a disc image.
        private IsoFs iso;
        private string folder;
        private string prefix;

        private byte[] d;
        private int headerIndex;
        private uint descOff, ftOff, ftOff2, dirCount, fileCount;
        private uint[] groupOffsets = new uint[71];
        private uint[] fileTable;
        private Dictionary<int, Fd> fds = new Dictionary<int, Fd>();

        public int MajorVersion;
        public int FileCount { get { return (int)fileCount; } }
        public int DirectoryCount { get { return (int)dirCount; } }

        // headerPath: e.g. "data1.hdr" (or "data1.cab" when there is no .hdr), inside the image.
        public static IsCab FromImage(IsoFs iso, string headerPath)
        {
            IsCab c = new IsCab();
            c.iso = iso;
            c.Init(headerPath, iso.ReadAll(headerPath));
            return c;
        }

        public static IsCab FromFolder(string headerPath)
        {
            IsCab c = new IsCab();
            c.folder = System.IO.Path.GetDirectoryName(System.IO.Path.GetFullPath(headerPath));
            c.Init(headerPath, File.ReadAllBytes(headerPath));
            return c;
        }

        private void Init(string headerPath, byte[] header)
        {
            string norm = headerPath.Replace('\\', '/');
            string dir = norm.Contains("/") ? norm.Substring(0, norm.LastIndexOf('/') + 1) : "";
            string baseName = norm.Substring(dir.Length);
            int cut = baseName.Length;
            for (int k = 0; k < baseName.Length; k++)
            {
                if (baseName[k] == '.' || char.IsDigit(baseName[k])) { cut = k; break; }
            }
            prefix = (iso != null ? dir : "") + baseName.Substring(0, cut);
            d = header;
            headerIndex = 1;

            if (U32(0) != CabSignature) throw new InvalidDataException("Not an InstallShield cabinet.");
            uint version = U32(4);
            descOff = U32(12);
            if ((version >> 24) == 1) MajorVersion = (int)((version >> 12) & 0xF);
            else if ((version >> 24) == 2 || (version >> 24) == 4)
            {
                MajorVersion = (int)(version & 0xFFFF);
                if (MajorVersion != 0) MajorVersion = MajorVersion / 100;
            }
            else MajorVersion = 0;

            uint p = descOff + 0x0C;
            ftOff = U32(p); p += 8;
            p += 4; // file table size
            p += 4; // file table size 2
            dirCount = U32(p); p += 12;
            fileCount = U32(p); p += 4;
            ftOff2 = U32(p); p += 4;
            p += 0x0E;
            for (int i = 0; i < 71; i++) { groupOffsets[i] = U32(p); p += 4; }

            uint start = descOff + ftOff;
            uint count = dirCount + fileCount;
            if (count == 0 || (ulong)start + (ulong)count * 4 > (ulong)d.Length) throw new InvalidDataException("Cabinet file table is out of bounds.");
            fileTable = new uint[count];
            for (uint i = 0; i < count; i++) fileTable[i] = U32(start + i * 4);
        }

        private uint U16(uint o) { return (uint)(d[o] | d[o + 1] << 8); }
        private uint U32(uint o) { return BitConverter.ToUInt32(d, (int)o); }
        private int I32(uint o) { return BitConverter.ToInt32(d, (int)o); }
        private ulong U64(uint o) { return BitConverter.ToUInt64(d, (int)o); }

        private string CStr(uint off)
        {
            int end = (int)off;
            while (end < d.Length && d[end] != 0) end++;
            if (MajorVersion >= 17)
            {
                end = (int)off;
                while (end + 1 < d.Length && (d[end] != 0 || d[end + 1] != 0)) end += 2;
                return Encoding.Unicode.GetString(d, (int)off, end - (int)off);
            }
            return Encoding.GetEncoding(1252).GetString(d, (int)off, end - (int)off);
        }

        public string DirectoryName(int i)
        {
            if (i < 0 || i >= dirCount) return "";
            return CStr(descOff + ftOff + fileTable[i]);
        }

        public string FileName(int i) { return CStr(descOff + ftOff + GetFd(i).NameOffset); }

        private Fd GetFd(int i)
        {
            Fd f;
            if (fds.TryGetValue(i, out f)) return f;
            if (i < 0 || i >= fileCount) throw new ArgumentOutOfRangeException("i");
            f = new Fd();
            if (MajorVersion == 0 || MajorVersion == 5)
            {
                uint p = descOff + ftOff + fileTable[dirCount + i];
                f.Volume = headerIndex;
                f.NameOffset = U32(p); p += 4;
                f.DirIndex = U16(p); p += 4;
                f.Flags = (int)U16(p); p += 2;
                f.Expanded = U32(p); p += 4;
                f.Compressed = U32(p); p += 4;
                p += 0x14;
                f.DataOffset = U32(p); p += 4;
                if (MajorVersion == 5) { f.Md5 = new byte[16]; Array.Copy(d, (int)p, f.Md5, 0, 16); }
            }
            else
            {
                uint p = descOff + ftOff + ftOff2 + (uint)i * 0x57;
                f.Flags = (int)U16(p); p += 2;
                f.Expanded = U64(p); p += 8;
                f.Compressed = U64(p); p += 8;
                f.DataOffset = U64(p); p += 8;
                f.Md5 = new byte[16]; Array.Copy(d, (int)p, f.Md5, 0, 16); p += 32;
                f.NameOffset = U32(p); p += 4;
                f.DirIndex = U16(p); p += 2;
                p += 0x0C;
                f.LinkPrev = U32(p); p += 4;
                f.LinkNext = U32(p); p += 4;
                f.LinkFlags = d[p]; p += 1;
                f.Volume = (int)U16(p);
            }
            fds[i] = f;
            return f;
        }

        public bool IsValid(int i)
        {
            Fd f = GetFd(i);
            return (f.Flags & FileInvalid) == 0 && f.NameOffset != 0 && f.DataOffset != 0;
        }

        // includeOutside: also list files the installer expects to find outside its cabinets
        public List<CabFileInfo> ListFiles(bool includeOutside = false)
        {
            // A file can fall inside several groups' ranges; it belongs to the most specific (smallest) one
            string[] groupOf = new string[fileCount];
            long[] groupSpan = new long[fileCount];
            foreach (uint start in groupOffsets)
            {
                uint next = start;
                int guard = 0;
                while (next != 0 && guard++ < 10000)
                {
                    uint p = descOff + next;
                    uint desc = U32(p + 4);
                    next = U32(p + 8);
                    uint q = descOff + desc;
                    uint nameOff = U32(q);
                    string name = nameOff != 0 ? CStr(descOff + nameOff) : "";
                    q += 4u + (MajorVersion <= 5 ? 0x48u : 0x12u);
                    int first = I32(q), last = I32(q + 4);
                    long span = (long)last - first;
                    for (int k = Math.Max(0, first); k <= last && k < fileCount; k++)
                        if (groupOf[k] == null || span < groupSpan[k]) { groupOf[k] = name; groupSpan[k] = span; }
                }
            }
            List<CabFileInfo> list = new List<CabFileInfo>();
            for (int i = 0; i < fileCount; i++)
            {
                Fd f = GetFd(i);
                bool valid = IsValid(i);
                if (!valid && (!includeOutside || f.NameOffset == 0)) continue;
                CabFileInfo info = new CabFileInfo();
                info.Index = i;
                info.Name = FileName(i);
                info.Directory = DirectoryName((int)f.DirIndex);
                info.Group = groupOf[i] ?? "";
                info.Size = (long)f.Expanded;
                info.InCabinet = valid;
                list.Add(info);
            }
            return list;
        }

        // ---- volume access ----

        private Stream OpenVolume(int n)
        {
            string name = prefix + n + ".cab";
            if (iso != null) return iso.Exists(name) ? iso.Open(name) : null;
            string path = System.IO.Path.Combine(folder, name);
            if (File.Exists(path)) return new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
            foreach (string cand in Directory.GetFiles(folder))
                if (string.Equals(System.IO.Path.GetFileName(cand), name, StringComparison.OrdinalIgnoreCase))
                    return new FileStream(cand, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16);
            return null;
        }

        private Stream OpenExternal(string rel)
        {
            if (iso != null) return iso.Exists(rel) ? iso.Open(rel) : null;
            string path = System.IO.Path.Combine(folder, rel.Replace('/', System.IO.Path.DirectorySeparatorChar));
            return File.Exists(path) ? new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read) : null;
        }

        private static void ReadExact(Stream s, byte[] buf, int off, int count)
        {
            int got = 0;
            while (got < count)
            {
                int k = s.Read(buf, off + got, count - got);
                if (k <= 0) throw new EndOfStreamException("Unexpected end of cabinet data.");
                got += k;
            }
        }

        private void OpenReaderVolume(Reader r, int volume)
        {
            if (r.File != null) { r.File.Dispose(); r.File = null; }
            Stream fh = OpenVolume(volume);
            if (fh == null) throw new FileNotFoundException("Missing installer cabinet volume " + volume + ".");
            byte[] common = new byte[20];
            ReadExact(fh, common, 0, 20);
            if (BitConverter.ToUInt32(common, 0) != CabSignature) { fh.Dispose(); throw new InvalidDataException("Cabinet volume " + volume + " is damaged."); }

            ulong dataOffset, exp, comp;
            uint firstIndex, lastIndex;
            ulong firstOff, firstExp, firstComp, lastOff, lastExp, lastComp;
            if (MajorVersion == 0 || MajorVersion == 5)
            {
                byte[] b = new byte[40];
                ReadExact(fh, b, 0, 40);
                firstIndex = BitConverter.ToUInt32(b, 8);
                lastIndex = BitConverter.ToUInt32(b, 12);
                firstOff = BitConverter.ToUInt32(b, 16);
                firstExp = BitConverter.ToUInt32(b, 20);
                firstComp = BitConverter.ToUInt32(b, 24);
                lastOff = BitConverter.ToUInt32(b, 28);
                lastExp = BitConverter.ToUInt32(b, 32);
                lastComp = BitConverter.ToUInt32(b, 36);
                if (lastOff == 0) lastOff = 0x7FFFFFFF;
            }
            else
            {
                byte[] b = new byte[64];
                ReadExact(fh, b, 0, 64);
                firstIndex = BitConverter.ToUInt32(b, 8);
                lastIndex = BitConverter.ToUInt32(b, 12);
                firstOff = BitConverter.ToUInt32(b, 16);
                firstExp = BitConverter.ToUInt32(b, 24);
                firstComp = BitConverter.ToUInt32(b, 32);
                lastOff = BitConverter.ToUInt32(b, 40);
                lastExp = BitConverter.ToUInt32(b, 48);
                lastComp = BitConverter.ToUInt32(b, 56);
            }
            r.FirstIndex = firstIndex;
            r.LastIndex = lastIndex;
            Fd f = r.F;
            int idx = r.Index;
            if (MajorVersion == 5)
            {
                if (idx < fileCount - 1 && idx == lastIndex && lastComp != f.Compressed) f.Flags |= FileSplit;
                else if (idx > 0 && idx == firstIndex && firstComp != f.Compressed) f.Flags |= FileSplit;
            }
            if ((f.Flags & FileSplit) != 0)
            {
                if (idx == lastIndex && lastOff != 0x7FFFFFFF) { dataOffset = lastOff; exp = lastExp; comp = lastComp; }
                else if (idx == firstIndex) { dataOffset = firstOff; exp = firstExp; comp = firstComp; }
                else { r.File = fh; r.Volume = volume; return; }
            }
            else { dataOffset = f.DataOffset; exp = f.Expanded; comp = f.Compressed; }
            r.Left = (f.Flags & FileCompressed) != 0 ? comp : exp;
            fh.Seek((long)dataOffset, SeekOrigin.Begin);
            r.File = fh;
            r.Volume = volume;
        }

        private void ReaderRead(Reader r, byte[] buf, int off, int count)
        {
            int start = off;
            int left = count;
            while (true)
            {
                int take = (int)Math.Min((ulong)left, r.Left);
                if (take == 0) throw new InvalidDataException("Read past the end of the cabinet data.");
                ReadExact(r.File, buf, off, take);
                off += take; left -= take; r.Left -= (ulong)take;
                if (left == 0) break;
                OpenReaderVolume(r, r.Volume + 1);
            }
            if ((r.F.Flags & FileObfuscated) != 0)
            {
                for (int k = start; k < start + count; k++)
                {
                    int x = buf[k] ^ 0xD5;
                    x = ((x >> 2) | (x << 6)) & 0xFF;
                    buf[k] = (byte)((x - (int)(r.Seed % 0x47)) & 0xFF);
                    r.Seed++;
                }
            }
        }

        private static byte[] Inflate(byte[] src, int off, int len)
        {
            byte[] input = new byte[len + 1];
            Buffer.BlockCopy(src, off, input, 0, len);
            using (MemoryStream ms = new MemoryStream(input))
            using (DeflateStream ds = new DeflateStream(ms, CompressionMode.Decompress))
            using (MemoryStream o = new MemoryStream())
            {
                byte[] b = new byte[65536];
                int k;
                try
                {
                    while ((k = ds.Read(b, 0, b.Length)) > 0) o.Write(b, 0, k);
                }
                catch (InvalidDataException)
                {
                    // Chunks of the older format end without a final block marker.
                    if (o.Length == 0) throw;
                }
                return o.ToArray();
            }
        }

        private static int FindChunkEnd(byte[] b, int start, int end)
        {
            for (int i = start; i + 3 < end; i++)
                if (b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 0xFF && b[i + 3] == 0xFF) return i;
            return -1;
        }

        // Extracts file i to `destination`. Tries the current format first, then the older one.
        public void ExtractTo(int i, string destination)
        {
            string dir = System.IO.Path.GetDirectoryName(destination);
            if (!string.IsNullOrEmpty(dir)) Directory.CreateDirectory(dir);
            Exception first = null;
            for (int attempt = 0; attempt < 2; attempt++)
            {
                try
                {
                    using (FileStream o = new FileStream(destination, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 20))
                    {
                        Extract(i, o, attempt == 1);
                    }
                    return;
                }
                catch (Exception e)
                {
                    if (first == null) first = e;
                    try { File.Delete(destination); } catch { }
                }
            }
            throw new IOException("Could not extract " + FileName(i) + ": " + first.Message, first);
        }

        public long Extract(int i, Stream output, bool oldFormat)
        {
            Fd f = GetFd(i);
            if ((f.Flags & FileInvalid) != 0 || f.DataOffset == 0) throw new InvalidDataException("Invalid file entry.");
            if ((f.LinkFlags & LinkPrev) != 0) return Extract((int)f.LinkPrev, output, oldFormat);

            Reader r = new Reader();
            r.F = f; r.Index = i;
            int volume = f.Volume;
            try
            {
                while (true)
                {
                    OpenReaderVolume(r, volume);
                    if (MajorVersion <= 5 && i > r.LastIndex) { volume++; continue; }
                    break;
                }
                long here = r.File.Position;
                if ((ulong)r.File.Length == f.DataOffset)
                {
                    r.File.Dispose(); r.File = null;
                    return ExtractExternal(i, f, output);
                }
                r.File.Position = here;
                return oldFormat ? ExtractOld(r, f, output) : ExtractNew(r, f, output);
            }
            finally
            {
                if (r.File != null) r.File.Dispose();
            }
        }

        private long ExtractNew(Reader r, Fd f, Stream output)
        {
            MD5 md5 = MD5.Create();
            long total = 0;
            ulong left = (f.Flags & FileCompressed) != 0 ? f.Compressed : f.Expanded;
            byte[] lenBuf = new byte[2];
            byte[] inBuf = new byte[65536 + 1];
            while (left > 0)
            {
                byte[] block;
                int blockLen;
                if ((f.Flags & FileCompressed) != 0)
                {
                    ReaderRead(r, lenBuf, 0, 2);
                    int n = lenBuf[0] | lenBuf[1] << 8;
                    if (n == 0) throw new InvalidDataException("Zero-length compressed chunk.");
                    ReaderRead(r, inBuf, 0, n);
                    block = Inflate(inBuf, 0, n);
                    blockLen = block.Length;
                    left -= (ulong)(2 + n);
                }
                else
                {
                    blockLen = (int)Math.Min(left, 65536UL);
                    block = new byte[blockLen];
                    ReaderRead(r, block, 0, blockLen);
                    left -= (ulong)blockLen;
                }
                md5.TransformBlock(block, 0, blockLen, null, 0);
                output.Write(block, 0, blockLen);
                total += blockLen;
            }
            md5.TransformFinalBlock(new byte[0], 0, 0);
            if ((ulong)total != f.Expanded) throw new InvalidDataException("Size mismatch (" + total + " != " + f.Expanded + ").");
            if (MajorVersion >= 6 && f.Md5 != null)
            {
                byte[] h = md5.Hash;
                for (int k = 0; k < 16; k++)
                    if (h[k] != f.Md5[k]) throw new InvalidDataException("Checksum mismatch.");
            }
            return total;
        }

        private long ExtractOld(Reader r, Fd f, Stream output)
        {
            ulong left = f.Expanded;
            long total = 0;
            while (left > 0)
            {
                if (r.Left == 0) OpenReaderVolume(r, r.Volume + 1);
                if ((f.Flags & FileCompressed) != 0)
                {
                    int size = (int)r.Left;
                    byte[] data = new byte[size];
                    ReaderRead(r, data, 0, size);
                    int pos = 0;
                    while (pos < size && left > 0)
                    {
                        int m = FindChunkEnd(data, pos, size);
                        if (m < 0) throw new InvalidDataException("Missing end-of-chunk marker.");
                        while (m + 4 < size && (data[m + 4] & 1) != 0)
                        {
                            int m2 = FindChunkEnd(data, m + 4, size);
                            if (m2 < 0) throw new InvalidDataException("Missing end-of-chunk marker.");
                            m = m2;
                        }
                        byte[] block = Inflate(data, pos, m - pos);
                        output.Write(block, 0, block.Length);
                        total += block.Length;
                        left -= (ulong)Math.Min((ulong)block.Length, left);
                        pos = m + 4;
                    }
                }
                else
                {
                    int take = (int)Math.Min(left, 65536UL);
                    byte[] block = new byte[take];
                    ReaderRead(r, block, 0, take);
                    output.Write(block, 0, take);
                    total += take;
                    left -= (ulong)take;
                }
            }
            if ((ulong)total != f.Expanded) throw new InvalidDataException("Size mismatch (" + total + " != " + f.Expanded + ").");
            return total;
        }

        // Some installers keep files next to the cabinets instead of inside them.
        private long ExtractExternal(int i, Fd f, Stream output)
        {
            string rel = DirectoryName((int)f.DirIndex).Replace('\\', '/').Trim('/');
            rel = (rel.Length > 0 ? rel + "/" : "") + FileName(i);
            if (iso != null && prefix.Contains("/")) rel = prefix.Substring(0, prefix.LastIndexOf('/') + 1) + rel;
            Stream fh = OpenExternal(rel);
            if (fh == null) throw new FileNotFoundException("Missing file next to the installer: " + rel);
            byte[] data;
            using (fh)
            {
                data = new byte[fh.Length];
                ReadExact(fh, data, 0, data.Length);
            }
            if ((f.Flags & FileCompressed) == 0)
            {
                if ((ulong)data.Length < f.Expanded) throw new InvalidDataException("External file is too short.");
                output.Write(data, 0, (int)f.Expanded);
                return (long)f.Expanded;
            }
            if (f.Compressed > (ulong)data.Length)
            {
                int pad = (int)Math.Min(4UL, f.Compressed - (ulong)data.Length);
                byte[] marker = { 0x00, 0x00, 0xFF, 0xFF };
                byte[] grown = new byte[data.Length + pad];
                Buffer.BlockCopy(data, 0, grown, 0, data.Length);
                Buffer.BlockCopy(marker, 4 - pad, grown, data.Length, pad);
                data = grown;
            }
            long total = 0;
            int pos = 0;
            while (pos < data.Length && (ulong)total < f.Expanded)
            {
                int m = FindChunkEnd(data, pos, data.Length);
                if (m < 0) m = data.Length;
                byte[] block = Inflate(data, pos, m - pos);
                output.Write(block, 0, block.Length);
                total += block.Length;
                pos = m + 4;
            }
            if ((ulong)total != f.Expanded) throw new InvalidDataException("Size mismatch (" + total + " != " + f.Expanded + ").");
            return total;
        }
    }
}
