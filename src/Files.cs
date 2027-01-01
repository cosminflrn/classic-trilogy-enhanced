// Classic Trilogy Enhanced - the launcher's one folder, disks inside .zip files, the installed-files check, mod options.

using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

namespace Cte
{
    // Cancel install: every read from a disk image and every unpacked block looks at this token
    public static class Io
    {
        public static CancellationToken Cancel = CancellationToken.None;

        // Deletes a folder the launcher made; an antivirus or Explorer may hold a file for a moment
        public static void DeleteFolder(string dir)
        {
            for (int attempt = 0; ; attempt++)
            {
                if (!Directory.Exists(dir)) return;
                try
                {
                    foreach (var f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories)) if ((File.GetAttributes(f) & FileAttributes.ReadOnly) != 0) File.SetAttributes(f, FileAttributes.Normal);
                    Directory.Delete(dir, true);
                    return;
                }
                catch (Exception e) when ((e is IOException || e is UnauthorizedAccessException) && attempt < 8) { Thread.Sleep(300); }
            }
        }
    }

    // Everything in one folder (owner, 2026-12-17): the launcher, cte.ini, the three games and Saves. The launcher sits in that
    // folder; started from a mixed one (Downloads, the desktop), it moves into its own when the first game is installed.
    public static class Home
    {
        static readonly Regex Ours = new Regex(@"^(cte\.ini(\.tmp)?|cte-temp|Saves|GTA III|GTA Vice City|GTA San Andreas|desktop\.ini|.+\.(iso|bin|cue|zip))$", RegexOptions.IgnoreCase);

        // Is this folder only the launcher's (its files, the games, disk images)?
        public static bool IsOwn(string dir)
        {
            try
            {
                if (string.Equals(Path.GetFileName(dir.TrimEnd('\\')), App.Name, StringComparison.OrdinalIgnoreCase)) return true;
                if (Path.GetPathRoot(dir).TrimEnd('\\') == dir.TrimEnd('\\')) return false;
                string profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
                foreach (var d in new[] { Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), profile, Path.Combine(profile, "Downloads") })
                    if (string.Equals(d.TrimEnd('\\'), dir.TrimEnd('\\'), StringComparison.OrdinalIgnoreCase)) return false;
                string exe = Path.GetFileName(App.ExePath);
                return Directory.EnumerateFileSystemEntries(dir).Select(Path.GetFileName)
                    .All(n => n.StartsWith(exe, StringComparison.OrdinalIgnoreCase) || Ours.IsMatch(n));
            }
            catch { return false; }
        }

        public static string Default { get { return IsOwn(App.Dir) ? App.Dir : Path.Combine(App.Dir, App.Name); } }

        public static bool CanMoveTo(string root)
        {
            return !Same(root, App.Dir) && string.Equals(Path.GetPathRoot(Path.GetFullPath(root)), Path.GetPathRoot(App.Dir), StringComparison.OrdinalIgnoreCase);
        }

        public static bool Same(string a, string b)
        {
            try { return string.Equals(Path.GetFullPath(a).TrimEnd('\\'), Path.GetFullPath(b).TrimEnd('\\'), StringComparison.OrdinalIgnoreCase); } catch { return false; }
        }

        // Moves the launcher and cte.ini next to the games (the same drive: a running .exe can be renamed, not copied away)
        public static bool MoveTo(Settings s, string root)
        {
            if (!CanMoveTo(root)) return false;
            string from = App.ExePath, oldIni = Settings.FilePath, to = Path.Combine(root, Path.GetFileName(from));
            try
            {
                Directory.CreateDirectory(root);
                if (File.Exists(to)) File.Delete(to);
                File.Move(from, to);
                App.Moved(to);
                if (s.Save()) try { File.Delete(oldIni); } catch { }
                return true;
            }
            catch (Exception e) { Log.Write("The launcher stays in " + App.Dir + " (" + e.Message + ")"); return false; }
        }
    }

    // ------------------------------------------------------------------
    // Disk images inside .zip files
    // ------------------------------------------------------------------

    // The start of a compressed file, read forward and remembered, so the file list of a disk can be read without
    // unpacking the whole image
    internal sealed class PeekStream : Stream
    {
        private readonly Stream src;
        private readonly MemoryStream kept = new MemoryStream();
        private readonly long length;
        private const long Limit = 64L << 20;
        private long position;

        public PeekStream(Stream src, long length) { this.src = src; this.length = length; }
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
            position = origin == SeekOrigin.Begin ? offset : origin == SeekOrigin.Current ? position + offset : length + offset;
            return position;
        }

        public override int Read(byte[] buffer, int offset, int count)
        {
            long end = Math.Min(length, position + count);
            if (end > Limit) throw new IOException("too far into the zip to look at");
            if (kept.Length < end)
            {
                kept.Position = kept.Length;
                var b = new byte[1 << 16];
                int k;
                while (kept.Length < end && (k = src.Read(b, 0, b.Length)) > 0) kept.Write(b, 0, k);
            }
            kept.Position = Math.Min(position, kept.Length);
            int n = kept.Read(buffer, offset, count);
            position += n;
            return n;
        }

        protected override void Dispose(bool disposing) { if (disposing) { src.Dispose(); kept.Dispose(); } base.Dispose(disposing); }
    }

    public static class ZipDisks
    {
        // The disks in a .zip: every .cue with its .bin, every .iso
        public static List<Disc> Find(string zip)
        {
            var found = new List<Disc>();
            using (var z = ZipFile.OpenRead(zip))
            {
                foreach (var e in z.Entries)
                {
                    string ext = Path.GetExtension(e.Name).ToLowerInvariant();
                    if (ext != ".iso" && ext != ".cue") continue;
                    var d = new Disc { Name = Path.GetFileName(zip) + (e.Name.Length > 0 ? " (" + e.Name + ")" : ""), Path = zip, Zip = zip, Kind = ext.TrimStart('.') };
                    ZipArchiveEntry data = e;
                    if (d.Kind == "cue")
                    {
                        if (e.Length > 1 << 20) continue;
                        string[] cue;
                        using (var r = new StreamReader(e.Open())) cue = r.ReadToEnd().Replace("\r", "").Split('\n');
                        // the .bin by its name, in the .cue's own folder first
                        string folder = e.FullName.Substring(0, e.FullName.Length - e.Name.Length);
                        Func<string, ZipArchiveEntry> bin = name =>
                        {
                            string leaf = name.Substring(name.LastIndexOfAny(new[] { '/', '\\' }) + 1);
                            return z.Entries.FirstOrDefault(x => string.Equals(x.FullName, folder + leaf, StringComparison.OrdinalIgnoreCase))
                                ?? z.Entries.FirstOrDefault(x => string.Equals(x.Name, leaf, StringComparison.OrdinalIgnoreCase));
                        };
                        d.Track = Discs.ReadCue(cue, name => { var b = bin(name); return b == null ? null : b.FullName; });
                        if (d.Track == null) { Log.Write("Skipping " + d.Name + ": no readable data track"); continue; }
                        data = z.GetEntry(d.Track.Bin);
                    }
                    d.ZipEntry = data.FullName;
                    d.ZipSize = data.Length;
                    using (var peek = new PeekStream(data.Open(), data.Length)) Discs.Identify(d, peek);
                    if (d.Game != null) found.Add(d);
                }
            }
            return found;
        }

        // Unpacks the disk's image into `temp` (deleted after the install)
        public static void Unpack(Disc d, string temp, Action<string, int> report)
        {
            Directory.CreateDirectory(temp);
            string to = Path.Combine(temp, Guid.NewGuid().ToString("N").Substring(0, 8) + (d.Kind == "iso" ? ".iso" : ".bin"));
            using (var z = ZipFile.OpenRead(d.Zip))
            using (var s = z.GetEntry(d.ZipEntry).Open())
            using (var o = new FileStream(to, FileMode.Create, FileAccess.Write, FileShare.None, 1 << 16))
            {
                var b = new byte[1 << 20];
                long done = 0;
                int k;
                while ((k = s.Read(b, 0, b.Length)) > 0)
                {
                    Io.Cancel.ThrowIfCancellationRequested();
                    o.Write(b, 0, k);
                    done += k;
                    report("Unpacking " + Path.GetFileName(d.Zip) + "...", (int)(done * 100 / Math.Max(1, d.ZipSize)));
                }
            }
            d.Unpacked = to;
            if (d.Header == null) Discs.Identify(d, null);   // the installer's files weren't in the part looked at before
        }
    }

    // ------------------------------------------------------------------
    // Are the installed files still as the launcher left them?
    // ------------------------------------------------------------------

    // Players never need to touch a game folder (owner, 2026-12-17), so anything changed or missing there is a problem the launcher
    // shows, with a reinstall. The list (name, size, checksum of files up to 256 KB; the big ones by size and date) is
    // one line per game in cte.ini. It is written again whenever the launcher itself, or the game while it runs, changed
    // files. Not looked at: logs, the texture cache III/VC build themselves, files that were added, and what is inside
    // the game's .exe (players bring their own).
    public static class Integrity
    {
        private const int Small = 256 * 1024;
        private const long Broken = -2;   // known bad: stays bad until a reinstall
        private sealed class Entry { public long Size; public uint Crc; }
        public sealed class Problem { public string File; public bool Missing; }

        static bool Ignored(string rel)
        {
            return rel.EndsWith(".log", StringComparison.OrdinalIgnoreCase) || rel.EndsWith(".dmp", StringComparison.OrdinalIgnoreCase)
                || Regex.IsMatch(rel, @"^(models\\txd\.(img|dir)|data\\caps\.dat)$", RegexOptions.IgnoreCase);
        }

        static Dictionary<string, Entry> Scan(GameDef g, string dir, bool flush)
        {
            var map = new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase);
            string root = dir.TrimEnd('\\') + "\\";
            System.Threading.Tasks.Parallel.ForEach(new DirectoryInfo(dir).EnumerateFiles("*", SearchOption.AllDirectories).ToList(), fi =>
            {
                if (Io.Cancel.IsCancellationRequested) return;
                string rel = fi.FullName.Substring(root.Length);
                if (Ignored(rel)) return;
                if (flush) Flush(fi.FullName);
                bool exe = string.Equals(rel, g.Exe, StringComparison.OrdinalIgnoreCase);
                var entry = new Entry { Size = exe ? -1 : fi.Length, Crc = !exe && fi.Length <= Small ? Crc32(File.ReadAllBytes(fi.FullName)) : 0 };
                lock (map) map[rel] = entry;
            });
            Io.Cancel.ThrowIfCancellationRequested();
            return map;
        }

        // On the disk for good, so a power cut right after the install can't leave holes in a finished one
        static void Flush(string file)
        {
            try
            {
                if ((File.GetAttributes(file) & FileAttributes.ReadOnly) != 0) File.SetAttributes(file, FileAttributes.Normal);
                using (var f = new FileStream(file, FileMode.Open, FileAccess.Write, FileShare.Read)) f.Flush(true);
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        // Remembers the folder as it is now. `bad` = problems already found: they stay problems
        public static void Seal(GameDef g, string dir, ICollection<Problem> bad = null, bool flush = false)
        {
            try
            {
                var now = Scan(g, dir, flush);
                if (bad != null && bad.Count > 0)
                {
                    DateTime at;
                    var old = Load(g, out at);
                    foreach (var p in bad)
                    {
                        Entry was, isNow;
                        if (!old.TryGetValue(p.File, out was)) continue;
                        bool there = now.TryGetValue(p.File, out isNow);
                        if (there && was.Size >= 0 && was.Size <= Small && was.Size == isNow.Size && was.Crc == isNow.Crc) continue;   // put back
                        now[p.File] = there && was.Size == isNow.Size && was.Size > Small ? new Entry { Size = Broken } : was;
                    }
                }
                var sb = new StringBuilder();
                foreach (var kv in now.OrderBy(x => x.Key, StringComparer.OrdinalIgnoreCase)) sb.Append(kv.Key).Append('|').Append(kv.Value.Size).Append('|').Append(kv.Value.Crc.ToString("x")).Append('\n');
                using (var m = new MemoryStream())
                {
                    using (var z = new DeflateStream(m, CompressionMode.Compress, true)) { var b = Encoding.UTF8.GetBytes(sb.ToString()); z.Write(b, 0, b.Length); }
                    Settings.Current.Set(g.Key + ".files", DateTime.UtcNow.Ticks + ":" + Convert.ToBase64String(m.ToArray()));
                }
                Settings.Current.Set(g.Key + ".playing", null);
                Settings.Current.Save();
            }
            catch (OperationCanceledException) { throw; }
            catch (Exception e) { Log.Write("Couldn't note " + g.Name + "'s files: " + e.GetBaseException().Message); }
        }

        static Dictionary<string, Entry> Load(GameDef g, out DateTime at)
        {
            var map = new Dictionary<string, Entry>(StringComparer.OrdinalIgnoreCase);
            at = DateTime.MaxValue;
            string v = Settings.Current.Get(g.Key + ".files");
            int colon = v == null ? -1 : v.IndexOf(':');
            if (colon <= 0) return map;
            try
            {
                at = new DateTime(long.Parse(v.Substring(0, colon)), DateTimeKind.Utc);
                using (var m = new MemoryStream(Convert.FromBase64String(v.Substring(colon + 1))))
                using (var z = new DeflateStream(m, CompressionMode.Decompress))
                using (var r = new StreamReader(z, Encoding.UTF8))
                {
                    string line;
                    while ((line = r.ReadLine()) != null)
                    {
                        var p = line.Split('|');
                        if (p.Length == 3) map[p[0]] = new Entry { Size = long.Parse(p[1]), Crc = Convert.ToUInt32(p[2], 16) };
                    }
                }
            }
            catch { map.Clear(); }   // an edited cte.ini: no list, so it is made again
            return map;
        }

        public static bool Known(GameDef g) { DateTime at; return Load(g, out at).Count > 0; }

        public static List<Problem> Check(GameDef g, string dir)
        {
            var bad = new List<Problem>();
            DateTime at;
            var was = Load(g, out at);
            // the PC went off while the game ran: the settings files the mods write themselves may have changed
            bool cut = Settings.Current.Get(g.Key + ".playing") == "1";
            // every file at once: the checksums are the slow part (owner, 2026-12-17: as quick as possible)
            System.Threading.Tasks.Parallel.ForEach(was, kv =>
            {
                string file = Path.Combine(dir, kv.Key);
                try
                {
                    var fi = new FileInfo(file);
                    if (!fi.Exists) { lock (bad) bad.Add(new Problem { File = kv.Key, Missing = true }); return; }
                    if (kv.Value.Size == -1) return;
                    if (cut && Regex.IsMatch(kv.Key, @"\.(ini|cfg)$", RegexOptions.IgnoreCase)) return;
                    bool same = kv.Value.Size == fi.Length
                        && (fi.Length <= Small ? Crc32(File.ReadAllBytes(file)) == kv.Value.Crc : fi.LastWriteTimeUtc <= at.AddSeconds(3));
                    if (!same) lock (bad) bad.Add(new Problem { File = kv.Key });
                }
                catch (IOException) { }                    // in use by something: not judged
                catch (UnauthorizedAccessException) { }
            });
            return bad.OrderBy(p => p.File, StringComparer.OrdinalIgnoreCase).ToList();
        }

        // "2 files missing, 1 changed (models\gta3.img, gta3.ini, ...)"
        public static string Describe(List<Problem> bad)
        {
            int gone = bad.Count(p => p.Missing), changed = bad.Count - gone;
            var parts = new List<string>();
            if (gone > 0) parts.Add(gone + (gone == 1 ? " file missing" : " files missing"));
            if (changed > 0) parts.Add(changed + (gone > 0 ? " changed" : changed == 1 ? " file changed" : " files changed"));
            return string.Join(", ", parts) + " (" + string.Join(", ", bad.Take(3).Select(p => p.File)) + (bad.Count > 3 ? ", ..." : "") + ")";
        }

        static readonly uint[] Table = Enumerable.Range(0, 256).Select(i => { uint c = (uint)i; for (int k = 0; k < 8; k++) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1; return c; }).ToArray();
        static uint Crc32(byte[] d) { uint c = 0xFFFFFFFF; foreach (var b in d) c = Table[(c ^ b) & 0xFF] ^ (c >> 8); return c ^ 0xFFFFFFFF; }
    }

    // ------------------------------------------------------------------
    // The mods' own settings worth choosing, as switches in the launcher (owner, 2026-12-17: nobody edits .ini files)
    // ------------------------------------------------------------------

    public sealed class ModOption
    {
        public string Key, Name, Hint, From;   // From: the mod the setting belongs to
        public Func<string, IEnumerable<string[]>> Values;   // per game: {file, section, key, value when on, value when off}
        public bool For(string game) { return Values(game).Any(); }
    }

    public static class ModOptions
    {
        static string Wsf(string g) { return @"scripts\" + (g == "gta3" ? "GTA3" : g == "gtavc" ? "GTAVC" : "GTASA") + ".WidescreenFix.ini"; }
        static string Silent(string g) { return "SilentPatch" + (g == "gta3" ? "III" : g == "gtavc" ? "VC" : "SA") + ".ini"; }

        // Options the owner took out (2026-12-17): always the same. Console colours (GTA IV's Xbox 360 gamma) would also fight the PS2 look
        static IEnumerable<string[]> Fixed(string g)
        {
            yield return new[] { Wsf(g), "MISC", "VCSCamShake", "0" };
            yield return new[] { Wsf(g), "GRAPHICS", "ConsoleGamma", "0" };
            if (g != "gta3") yield return new[] { Silent(g), "SilentPatch", "MinimalHUD", "0" };
            yield return new[] { Silent(g), "SilentPatch", "SlidingMissionTitleText", "0" };
            yield return new[] { Silent(g), "SilentPatch", "SlidingOddJobText", "0" };
            // owner, 2026-12-18: the car camera stays where it is at any speed, and no water drops on the screen
            if (g != "gtasa") yield return new[] { Wsf(g), "MISC", "CarSpeedDependantFOV", "0" };
            yield return new[] { @"scripts\skygfx.ini", "SkyGfx", "neoWaterDrops", "0" };
            // owner, 2026-12-31: outlined text and the HUD at its original size always, no options
            yield return new[] { Wsf(g), "MISC", "ReplaceTextShadowWithOutline", "2" };
            yield return new[] { Wsf(g), "MAIN", "HudWidthScale", "1.0" };
            yield return new[] { Wsf(g), "MAIN", "HudHeightScale", "1.0" };
            // owner, 2026-12-18: SA's white aiming dot always on, no option, so all three games have the same settings
            if (g == "gtasa") yield return new[] { Wsf(g), "MISC", "DisableWhiteCrosshairDot", "0" };
        }
        public static readonly string[] Gone = { "realistic graphics", "classic ps2 look", "realistic light", "soft shade", "wet roads", "outlined text", "bigger hud", "camera shake", "console colours", "hud only when needed", "sliding mission titles", "speed zoom in cars", "rain drops on the screen", "steady refresh rate", "white aiming dot", "sharper picture", "on-foot camera" };   // their names in cte.ini
        static IEnumerable<string[]> None { get { return new string[0][]; } }
        static string[] V(string file, string section, string key, string on, string off) { return new[] { file, section, key, on, off }; }

        public static readonly ModOption[] All =
        {
            new ModOption { Key = "tireless", Name = "Infinite stamina", From = "Classic Trilogy Enhanced", Hint = "Sprint as long as you like",
                Values = g => new[] { new string[0] } },   // passed to the plugin at launch (CTE_TIRELESS), no .ini
            new ModOption { Key = "retry", Name = "Retry mission", From = "Classic Trilogy Enhanced", Hint = "Fail a mission in any way: it starts again, nothing lost",
                Values = g => new[] { new string[0] } },   // CTE_RETRY
            new ModOption { Key = "reload", Name = "Reload after dying", From = "Classic Trilogy Enhanced", Hint = "Wasted or busted outside a mission: your last save (the autosave, or yours if newer) instead of the hospital or police station",
                Values = g => new[] { new string[0] } },   // CTE_RELOAD (owner, 2026-12-31: its own switch)
            new ModOption { Key = "fresh", Name = "Fresh start", From = "Classic Trilogy Enhanced", Hint = "After every reload save, health and armor will be replenished, while wanted level resets and your car is repaired. Ammo, time and money stay the same",
                Values = g => new[] { new string[0] } },   // CTE_FRESH (owner, 2027-01-01)
            new ModOption { Key = "city", Name = "City life", From = "Classic Trilogy Enhanced", Hint = "Far more people and traffic, calm drivers; off: as Rockstar made it",
                Values = g => new[] { new string[0] } },   // CTE_CITYLIFE 2 / 0 (owner, 2026-12-31: a switch, per game; off = normal, on = the most)
            new ModOption { Key = "handling", Name = "Car handling", From = "Classic Trilogy Enhanced", Hint = "Heavier cars that brake harder and steer finer; off: as Rockstar made it",
                Values = g => new[] { new string[0] } },   // CTE_HANDLING 2 / 0
            new ModOption { Key = "seethrough", Name = "See-through menu", From = "Widescreen Fix", Hint = "The game, blurred, behind the pause menu",
                Values = g => new[] { V(Wsf(g), "GRAPHICS", "TransparentMenu", "1", "0") } },
        };

        public static bool IsOn(GameDef g, ModOption o) { string v = Settings.Current.Get(g.Key + ".opt-" + o.Key); return v != "0"; }   // on unless switched off (owner, 2026-12-17: everything on by default)

        // Into the mods' .ini files: at install and before every Play
        public static void Apply(GameDef g, string dir)
        {
            foreach (var v in Fixed(g.Key))
                try { string path = Path.Combine(dir, v[0]); if (File.Exists(path)) Ini.Set(path, v[1], v[2], v[3]); }
                catch (Exception e) { Log.Write("Couldn't update " + v[0] + ": " + e.Message); }
            foreach (var o in All)
                foreach (var v in o.Values(g.Key).Where(x => x.Length > 0))
                {
                    string path = Path.Combine(dir, v[0]);
                    try { if (File.Exists(path)) Ini.Set(path, v[1], v[2], IsOn(g, o) ? v[3] : v[4]); }
                    catch (Exception e) { Log.Write("Couldn't update " + v[0] + ": " + e.Message); }
                }
        }
    }
}
