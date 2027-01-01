// Classic Trilogy Enhanced - launcher logic: settings, log, discs, install, play, update.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Net;
using System.Reflection;
using System.Security.Cryptography;
using System.Text;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Threading;

namespace Cte
{
    public static class App
    {
        public static readonly string Name = "Classic Trilogy Enhanced";
        // Before v0.16.41 the launcher kept settings, logs and converted disc images here (hidden, up to 2 GB). Owner: nothing
        // outside the games folder. It is read once for the old settings, then deleted (CleanLegacy).
        public static readonly string LegacyDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ClassicTrilogyEnhanced");

        public static Version Version
        {
            get
            {
                var v = Assembly.GetExecutingAssembly().GetName().Version;
                return new Version(v.Major, v.Minor, Math.Max(0, v.Build));
            }
        }

        private static string exePath = Assembly.GetExecutingAssembly().Location;
        public static string ExePath { get { return exePath; } }
        public static string Dir { get { return Path.GetDirectoryName(exePath) ?? ""; } }
        public static void Moved(string to) { exePath = to; }   // Home.MoveTo: the running .exe was moved

        // The file is called "Classic Trilogy Enhanced.exe" (owner, 2026-12-17). GitHub can't host a name with spaces, so the download is
        // ClassicTrilogyEnhanced.exe and renames itself at its first start (a running .exe can be renamed).
        public static void SpacedName()
        {
            try
            {
                if (!Regex.IsMatch(Path.GetFileName(exePath), @"^(ClassicTrilogyEnhanced( ?\(\d+\))?|cte)\.exe$", RegexOptions.IgnoreCase)) return;
                string to = Path.Combine(Dir, Name + ".exe");
                foreach (var left in new[] { exePath + ".old", exePath + ".new" }) try { if (File.Exists(left)) File.Delete(left); } catch { }
                if (File.Exists(to)) File.Delete(to);   // an older copy of the launcher
                File.Move(exePath, to);
                exePath = to;
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { }   // it keeps its name
        }

        // Removes what older versions left outside the games folder: the old data folder, and download leftovers in %TEMP%
        // from a launcher that was closed mid-download
        public static void CleanLegacy()
        {
            try { if (Directory.Exists(LegacyDir)) { Directory.Delete(LegacyDir, true); Log.Write("Removed the old data folder " + LegacyDir); } }
            catch (Exception e) { Log.Write("Couldn't remove " + LegacyDir + ": " + e.Message); }
            try { foreach (var f in Directory.GetFiles(Path.GetTempPath(), "cte-*.zip")) try { File.Delete(f); } catch { } } catch { }
        }
    }

    // The log lives in memory only (owner: no log files). The launcher shows it (log button) and copies it from there.
    // One log, short but enough to debug from (owner, 2026-12-12: no hidden "Copy details" part): what happened, one
    // summary line per mod/plugin, and every error.
    public static class Log
    {
        private static readonly object Gate = new object();
        private static readonly List<string> lines = new List<string>();

        public static void StartSession() { Write(App.Name + " " + App.Version + " (" + WindowsName() + ")"); }

        // "Windows 11 25H2": the registry still says Windows 10 on 11, the build number doesn't
        private static string WindowsName()
        {
            int build = Environment.OSVersion.Version.Build;
            string name = build >= 22000 ? "Windows 11" : build >= 10240 ? "Windows 10" : "Windows " + Environment.OSVersion.Version.ToString(2);
            try
            {
                using (var k = Microsoft.Win32.Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Microsoft\Windows NT\CurrentVersion"))
                {
                    string v = k == null ? null : (k.GetValue("DisplayVersion") ?? k.GetValue("ReleaseId")) as string;
                    if (!string.IsNullOrEmpty(v)) name += " " + v;
                }
            }
            catch (Exception) { }
            return name;
        }

        // While a game runs, what the launcher writes is held back and summed up in a few lines when it closes
        // (owner: a short log, easy to read, only what's needed); null = not holding
        private static List<string> held;
        public static void Hold() { lock (Gate) held = new List<string>(); }
        public static List<string> Release() { lock (Gate) { var r = held ?? new List<string>(); held = null; return r; } }

        public static void Write(string message)
        {
            lock (Gate) { if (held != null) { held.Add(message); return; } }
            Add(lines, message);
        }

        static void Add(List<string> to, string message)
        {
            lock (Gate)
            {
                to.Add(DateTime.Now.ToString("HH:mm:ss") + "  " + message);
                if (to.Count > 20000) to.RemoveRange(0, 1000);
            }
        }

        // Lines from index `from` on (for the log view); `from` moves to the end
        public static List<string> Since(ref int from)
        {
            lock (Gate)
            {
                if (from > lines.Count) from = lines.Count;
                var r = lines.GetRange(from, lines.Count - from);
                from = lines.Count;
                return r;
            }
        }

    }

    // Settings: ONE file, cte.ini next to cte.exe (owner: one file next to the launcher and that's it, per-game settings
    // included, so they survive a deleted games folder). Per game: "<game>.installed", the switches ("<game>.look/crt/lod/
    // borderless/audio" = 1/0) and the once-only defaults already applied ("<game>.done"). Older places (v0.16.41: the
    // games folder; before: %LOCALAPPDATA%; cte-defaults.txt / cte-install.json in game folders) are read once and deleted.
    public class Settings
    {
        static readonly string OldRoot = Path.Combine(Path.GetPathRoot(Environment.SystemDirectory) ?? "C:\\", "Games", "Classic Trilogy Enhanced");   // the default up to v0.17
        public static string FilePath { get { return Path.Combine(Path.GetDirectoryName(App.ExePath) ?? "", "cte.ini"); } }

        public string DiscFolder = "";
        public string InstallRoot = Home.Default;
        public bool InstallRootChosen;
        public bool OneFolderAsked;   // offered once: moving the launcher next to games installed elsewhere
        public bool AutoUpdate = true;   // look for a new launcher at start and install it
        public string NewsFor;   // the version whose news was shown last; null = never
        public bool Existed;     // there was a cte.ini: not the first start ever
        private readonly SortedDictionary<string, string> perGame = new SortedDictionary<string, string>(StringComparer.Ordinal);
        private readonly object gate = new object();

        // The one instance (the settings-file code for the games runs without a reference to it)
        public static Settings Current { get; private set; }

        public string Get(string key) { lock (gate) { string v; return perGame.TryGetValue(key, out v) ? v : null; } }
        public void Set(string key, string value) { lock (gate) { if (value == null) perGame.Remove(key); else perGame[key] = value; } }

        // The once-only defaults already applied to a game's settings file (older versions: cte-defaults.txt in the game folder)
        public HashSet<string> Done(string game, string gameDir)
        {
            var set = new HashSet<string>((Get(game + ".done") ?? "").Split(new[] { ',' }, StringSplitOptions.RemoveEmptyEntries));
            string old = Path.Combine(gameDir ?? "", "cte-defaults.txt");
            if (gameDir != null && File.Exists(old))
            {
                try { set.UnionWith(File.ReadAllLines(old).Where(x => x.Trim().Length > 0)); File.Delete(old); } catch { }
                SetDone(game, set);
            }
            return set;
        }

        public void SetDone(string game, IEnumerable<string> done) { Set(game + ".done", string.Join(",", done.OrderBy(x => x))); Save(); }

        private static readonly object FileGate = new object();

        public static Settings Load()
        {
            var s = new Settings();
            Current = s;
            string old41 = Path.Combine(OldRoot, "cte.ini"), legacy = Path.Combine(App.LegacyDir, "settings.ini");
            try
            {
                string file = new[] { FilePath, old41, legacy }.FirstOrDefault(File.Exists);
                if (file != null)
                {
                    s.Existed = true;
                    var text = File.ReadAllLines(file);
                    Parse(text, s);
                    // the old flat format (up to v0.16.85): rewritten in the new one at once
                    if (file == FilePath && !text.Any(x => x.Trim().StartsWith("["))) s.Save();
                    if (file != FilePath) { s.Save(); if (file == old41 && !string.Equals(old41, FilePath, StringComparison.OrdinalIgnoreCase)) try { File.Delete(old41); } catch { } }
                }
                // the whole folder was moved or copied: the games are next to the launcher
                if (!Home.Same(s.InstallRoot, App.Dir) && !Games.All.Any(g => Directory.Exists(Installer.InstallDir(s, g))) && Games.All.Any(g => File.Exists(Path.Combine(App.Dir, g.Folder, g.Exe))))
                { s.InstallRoot = App.Dir; s.InstallRootChosen = true; s.Save(); }
                // a disc folder that's gone (owner deleted his images) isn't kept
                if (s.DiscFolder.Length > 0 && !Directory.Exists(s.DiscFolder)) { s.DiscFolder = ""; s.Save(); }
                // a cte.ini left in a custom games folder by v0.16.41
                string inRoot = Path.Combine(s.InstallRoot, "cte.ini");
                if (!string.Equals(inRoot, FilePath, StringComparison.OrdinalIgnoreCase) && File.Exists(inRoot)) try { File.Delete(inRoot); } catch { }
            }
            catch (Exception e) { Log.Write("Settings unreadable, using defaults: " + e.Message); }
            App.CleanLegacy();
            return s;
        }

        // Written beside and swapped in, so a power cut never leaves half a cte.ini
        public bool Save()
        {
            try
            {
                List<string> lines;
                lock (gate) lines = Format(DiscFolder, Home.Same(InstallRoot, App.Dir) ? NextToLauncher : InstallRoot, InstallRootChosen, perGame);
                lines.Insert(lines.FindIndex(x => x.StartsWith("disk images folder")) + 1, "automatic updates = " + (AutoUpdate ? "on" : "off"));
                if (NewsFor != null) lines.Insert(lines.FindIndex(x => x.StartsWith("automatic updates")) + 1, "news shown for = " + NewsFor);
                if (OneFolderAsked) lines.Insert(lines.FindIndex(x => x.StartsWith("games folder chosen")) + 1, "one folder offered = yes");
                lock (FileGate)
                {
                    string tmp = FilePath + ".tmp";
                    using (var f = new FileStream(tmp, FileMode.Create, FileAccess.Write, FileShare.None))
                    {
                        var b = new UTF8Encoding(false).GetBytes(string.Join("\r\n", lines) + "\r\n");
                        f.Write(b, 0, b.Length);
                        f.Flush(true);
                    }
                    if (File.Exists(FilePath)) File.Replace(tmp, FilePath, null); else File.Move(tmp, FilePath);
                }
                return true;
            }
            catch (Exception e) { Log.Write("Couldn't save settings: " + e.Message); return false; }
        }
        const string NextToLauncher = "(next to the launcher)";

        // cte.ini, written for people (owner, 2026-12-12: "nicer, easier to read, more room"): a section for the launcher and
        // one per game, readable names, on/off and yes/no. Up to v0.16.85 it was flat "gta3.look=1" lines: still read.
        static readonly string[][] GameSections = { new[] { "gta3", "GTA III" }, new[] { "gtavc", "GTA Vice City" }, new[] { "gtasa", "GTA San Andreas" } };
        // per-game key, its name in the file, and how its value reads ("onoff", "yesno" or as is)
        static readonly string[][] GameKeys = new[]
        {
            new[] { "installed", "installed", "yesno" },
            new[] { "installing", "install not finished", "yesno" },
            new[] { "playing", "game running", "yesno" },
            new[] { "mods", "mods installed", "yesno" },
            new[] { "graphics", "graphics", "" },   // pc, ps2 or shader (nothing: shader)
            new[] { "crt", "CRT screen", "onoff" },
            new[] { "lod", "detailed distance", "onoff" },
            new[] { "borderless", "borderless window", "onoff" },
            new[] { "audio", "better audio", "onoff" },
            new[] { "quick", "quick load into the latest save", "onoff" },
            new[] { "badsave", "save that crashes", "" },   // "file date": left out of quick load
            new[] { "pedcam", "camera on foot", "" },   // III, VC: 0 close, 1 medium, 2 far (V in the game; the plugin logs the last one)
            new[] { "done", "our defaults already set", "" },
        }.Concat(ModOptions.All.Select(o => new[] { "opt-" + o.Key, o.Name.ToLowerInvariant(), "onoff" })).ToArray();
        const string FilesSection = "Installed files";   // "<game>.files": what Integrity checks, one long line per game
        // once-only markers no longer used (brightness is set once as "bright" since v0.16.76)
        static readonly HashSet<string> OldDone = new HashSet<string> { "brightness" };

        public static List<string> Format(string disc, string root, bool chosen, IDictionary<string, string> perGame)
        {
            var l = new List<string>
            {
                "; Classic Trilogy Enhanced settings. The launcher keeps this file up to date;",
                "; change it only while the launcher is closed.",
                "",
                "[Launcher]",
                "games folder = " + root,
                "games folder chosen = " + (chosen ? "yes" : "no"),
                "disk images folder = " + disc,
            };
            foreach (var g in GameSections)
            {
                var keys = perGame.Keys.Where(k => k.StartsWith(g[0] + ".", StringComparison.Ordinal) && k != g[0] + ".files").ToList();
                if (keys.Count == 0) continue;
                l.Add("");
                l.Add("[" + g[1] + "]");
                foreach (var gk in GameKeys)
                {
                    string v;
                    if (!perGame.TryGetValue(g[0] + "." + gk[0], out v)) continue;
                    if (gk[2] == "onoff") v = v == "1" ? "on" : "off";
                    else if (gk[2] == "yesno") v = v == "1" ? "yes" : "no";
                    else if (gk[0] == "done") v = string.Join(", ", v.Split(new[] { ',' }, StringSplitOptions.RemoveEmptyEntries).Where(x => !OldDone.Contains(x)));
                    l.Add(gk[1] + " = " + v);
                }
                foreach (var k in keys.Where(k => !GameKeys.Any(gk => k == g[0] + "." + gk[0])))
                    l.Add(k.Substring(g[0].Length + 1) + " = " + perGame[k]);
            }
            foreach (var k in perGame.Keys.Where(k => !GameSections.Any(g => k.StartsWith(g[0] + ".", StringComparison.Ordinal))))
                l.Add(k + " = " + perGame[k]);   // a key of no known game: kept as is (never happens today)
            if (GameSections.Any(g => perGame.ContainsKey(g[0] + ".files")))
            {
                l.Add("");
                l.Add("[" + FilesSection + "]");
                l.Add("; used to notice missing or changed game files; nothing to change here");
                foreach (var g in GameSections) { string v; if (perGame.TryGetValue(g[0] + ".files", out v)) l.Add(g[1] + " = " + v); }
            }
            return l;
        }

        public static void Parse(IEnumerable<string> lines, Settings s)
        {
            string game = null;   // null = [Launcher] or the old flat file
            bool files = false;
            foreach (var raw in lines)
            {
                string line = raw.Trim();
                if (line.Length == 0 || line.StartsWith(";") || line.StartsWith("#")) continue;
                if (line.StartsWith("[") && line.EndsWith("]"))
                {
                    string name = line.Substring(1, line.Length - 2).Trim();
                    var g = GameSections.FirstOrDefault(x => string.Equals(x[1], name, StringComparison.OrdinalIgnoreCase));
                    game = g == null ? null : g[0];
                    files = name == FilesSection;
                    continue;
                }
                int eq = line.IndexOf('=');
                if (eq <= 0) continue;
                string k = line.Substring(0, eq).Trim(), v = line.Substring(eq + 1).Trim();
                if (files)
                {
                    var g = GameSections.FirstOrDefault(x => string.Equals(x[1], k, StringComparison.OrdinalIgnoreCase));
                    if (g != null) s.perGame[g[0] + ".files"] = v;
                    continue;
                }
                if (game != null)
                {
                    if (string.Equals(k, "quick load", StringComparison.OrdinalIgnoreCase) || ModOptions.Gone.Contains(k.ToLowerInvariant())) continue;   // v0.16.99-v0.17.1: on by default, dropped (owner: off by default)
                    if (string.Equals(k, "never tired from running", StringComparison.OrdinalIgnoreCase)) k = "infinite stamina";   // its name up to v0.21
                    var gk = GameKeys.FirstOrDefault(x => string.Equals(x[1], k, StringComparison.OrdinalIgnoreCase));
                    string key = gk == null ? k : gk[0];
                    if (gk != null && (gk[2] == "onoff" || gk[2] == "yesno")) v = Regex.IsMatch(v, @"^(on|yes|1|true)\b", RegexOptions.IgnoreCase) ? "1" : "0";
                    else if (key == "done") v = string.Join(",", v.Split(new[] { ',', ' ' }, StringSplitOptions.RemoveEmptyEntries).Where(x => !OldDone.Contains(x)).OrderBy(x => x));
                    s.perGame[game + "." + key] = v;
                    continue;
                }
                if (k == "games folder" || k == "installRoot") { if (v == NextToLauncher) s.InstallRoot = App.Dir; else if (v.Length > 0) s.InstallRoot = v; }
                else if (k == "automatic updates") s.AutoUpdate = !Regex.IsMatch(v, @"^(off|no|0|false)\b", RegexOptions.IgnoreCase);
                else if (k == "one folder offered") s.OneFolderAsked = v == "yes";
                else if (k == "games folder chosen" || k == "installRootChosen") s.InstallRootChosen = Regex.IsMatch(v, @"^(yes|1|true)\b", RegexOptions.IgnoreCase);
                else if (k == "disk images folder" || k == "diskFolder" || k == "discFolder") s.DiscFolder = v;   // "discFolder" up to v0.16.44
                else if (k == "city life" || k == "cityLife2" || k == "car handling")   // up to v0.27: one level for all three games
                {
                    if (Regex.IsMatch(v, @"^(normal|0)\b", RegexOptions.IgnoreCase))
                        foreach (var g in GameSections) s.perGame[g[0] + (k == "car handling" ? ".opt-handling" : ".opt-city")] = "0";
                }
                else if (k == "news shown for") s.NewsFor = v;
                else if (k.Contains("."))   // the old flat file: "gta3.look=1"
                {
                    if (k.EndsWith(".done", StringComparison.Ordinal)) v = string.Join(",", v.Split(new[] { ',' }, StringSplitOptions.RemoveEmptyEntries).Where(x => !OldDone.Contains(x)));
                    s.perGame[k] = v;
                }
            }
        }
    }

    // ------------------------------------------------------------------
    // Games and discs
    // ------------------------------------------------------------------

    public class GameDef
    {
        public string Key, Name, Folder, Exe, InstallRole, PlayRole;
    }

    public static class Games
    {
        public static readonly GameDef[] All =
        {
            new GameDef { Key = "gta3",  Name = "GTA III",         Folder = "GTA III",         Exe = "gta3.exe",   InstallRole = "install", PlayRole = "play" },
            new GameDef { Key = "gtavc", Name = "GTA Vice City",   Folder = "GTA Vice City",   Exe = "gta-vc.exe", InstallRole = "install", PlayRole = "play" },
            new GameDef { Key = "gtasa", Name = "GTA San Andreas", Folder = "GTA San Andreas", Exe = "gta_sa.exe", InstallRole = "dvd",     PlayRole = "dvd"  },
        };
    }

    public class CueTrack
    {
        public string Bin;
        public int SectorSize = 2352, Offset = 16;
        public long Start, Count = -1;
    }

    public class Disc
    {
        public string Name, Path, Kind, Game, Role, Label, Header;
        public CueTrack Track;
        // In a .zip: the image's entry (the .iso, or the .bin of the .cue) and, while installing, where it is unpacked
        public string Zip, ZipEntry, Unpacked;
        public long ZipSize;

        public IsoFs Open(Stream image = null)
        {
            if (image != null) return Kind == "iso" ? new IsoFs(new SectorImage(image, 2048, 0, 0)) : new IsoFs(new SectorImage(image, Track.SectorSize, Track.Offset, Track.Start));
            if (Zip != null) return Kind == "iso" ? new IsoFs(Unpacked, 2048, 0, 0) : new IsoFs(Unpacked, Track.SectorSize, Track.Offset, Track.Start);
            if (Kind == "iso") return new IsoFs(Path, 2048, 0, 0);
            return new IsoFs(Track.Bin, Track.SectorSize, Track.Offset, Track.Start);
        }
    }

    public static class Discs
    {
        private static readonly string[] Gta3RadioWavs = { "head.wav", "class.wav", "kjah.wav", "rise.wav", "lips.wav", "game.wav", "msx.wav", "flash.wav", "chat.wav" };

        private static int Msf(string msf)
        {
            var p = msf.Split(':');
            return (int.Parse(p[0]) * 60 + int.Parse(p[1])) * 75 + int.Parse(p[2]);
        }

        // Geometry of the data track in a .cue sheet.
        public static CueTrack ReadCue(string cuePath)
        {
            string dir = System.IO.Path.GetDirectoryName(cuePath);
            return ReadCue(File.ReadAllLines(cuePath), name => { string f = System.IO.Path.Combine(dir, name); return File.Exists(f) ? f : null; });
        }

        // `find` gives the .bin's real place (a file, or an entry of a .zip), null when it isn't there
        public static CueTrack ReadCue(IEnumerable<string> cue, Func<string, string> find)
        {
            var tracks = new List<Dictionary<string, object>>();
            string file = null;
            Dictionary<string, object> cur = null;
            foreach (var raw in cue)
            {
                string t = raw.Trim();
                Match m;
                if ((m = Regex.Match(t, "^FILE\\s+\"(.+)\"\\s+\\S+$")).Success || (m = Regex.Match(t, "^FILE\\s+(\\S+)\\s+\\S+$")).Success)
                    file = find(m.Groups[1].Value);
                else if ((m = Regex.Match(t, "^TRACK\\s+(\\d+)\\s+(\\S+)")).Success)
                {
                    cur = new Dictionary<string, object> { { "n", int.Parse(m.Groups[1].Value) }, { "mode", m.Groups[2].Value.ToUpperInvariant() }, { "file", file } };
                    tracks.Add(cur);
                }
                else if (cur != null && (m = Regex.Match(t, "^INDEX\\s+(\\d+)\\s+(\\d+:\\d+:\\d+)")).Success)
                    cur["i" + int.Parse(m.Groups[1].Value)] = Msf(m.Groups[2].Value);
            }
            var data = tracks.FirstOrDefault(x => ((string)x["mode"]).StartsWith("MODE"));
            if (data == null || data["file"] == null) return null;
            var ct = new CueTrack { Bin = (string)data["file"] };
            switch ((string)data["mode"])
            {
                case "MODE1/2048": ct.SectorSize = 2048; ct.Offset = 0; break;
                case "MODE2/2352": ct.Offset = 24; break;
                case "MODE2/2336": ct.SectorSize = 2336; ct.Offset = 8; break;
            }
            if (data.ContainsKey("i1")) ct.Start = (int)data["i1"];
            var next = tracks.FirstOrDefault(x => (int)x["n"] > (int)data["n"] && (string)x["file"] == (string)data["file"]);
            if (next != null)
            {
                object end = next.ContainsKey("i0") ? next["i0"] : (next.ContainsKey("i1") ? next["i1"] : null);
                if (end != null) ct.Count = (int)end - ct.Start;
            }
            return ct;
        }

        public static List<Disc> Find(string folder)
        {
            var found = new List<Disc>();
            if (string.IsNullOrEmpty(folder) || !Directory.Exists(folder)) return found;
            IEnumerable<string> files;
            try { files = Directory.EnumerateFiles(folder, "*.*", SearchOption.AllDirectories).ToList(); }
            catch (Exception e) { Log.Write("Could not list " + folder + ": " + e.Message); return found; }
            foreach (var f in files)
            {
                string ext = System.IO.Path.GetExtension(f).ToLowerInvariant();
                if (ext == ".zip")
                {
                    try { found.AddRange(ZipDisks.Find(f)); } catch (Exception e) { Log.Write("Couldn't read " + System.IO.Path.GetFileName(f) + ": " + e.Message); }
                    continue;
                }
                if (ext != ".iso" && ext != ".cue") continue;
                var d = new Disc { Name = System.IO.Path.GetFileName(f), Path = f, Kind = ext.TrimStart('.') };
                if (d.Kind == "cue")
                {
                    try { d.Track = ReadCue(f); } catch (Exception e) { Log.Write("Bad cue " + d.Name + ": " + e.Message); }
                    if (d.Track == null) { Log.Write("Skipping " + d.Name + ": no readable data track"); continue; }
                }
                Identify(d, null);
                found.Add(d);
            }
            found = found.OrderBy(d => d.Zip == null ? 0 : 1).ToList();   // the same disk twice: the unpacked image first
            // the disks found aren't listed in the log (owner, 2026-12-18): the cards say what can be installed
            return found;
        }

        // `image`: the start of an image still in its .zip (not enough of it: named by its label or file name)
        public static void Identify(Disc d, Stream image)
        {
            try
            {
                using (var fs = d.Open(image))
                {
                    d.Label = fs.Label;
                    string header = new[] { "data1.hdr", "data1.cab" }.FirstOrDefault(fs.Exists);
                    if (header != null)
                    {
                        var names = new HashSet<string>(IsCab.FromImage(fs, header).ListFiles().Select(x => x.Name.ToLowerInvariant()));
                        if (names.Contains("gta_sa.exe")) { d.Game = "gtasa"; d.Role = "dvd"; }
                        else if (names.Contains("gta-vc.exe")) { d.Game = "gtavc"; d.Role = "install"; }
                        else if (names.Contains("gta3.exe")) { d.Game = "gta3"; d.Role = "install"; }
                        d.Header = header;
                    }
                    else
                    {
                        var leaf = fs.Files.Keys.Select(k => k.Substring(k.LastIndexOf('/') + 1).ToLowerInvariant()).ToList();
                        if (leaf.Any(n => n.EndsWith(".adf"))) { d.Game = "gtavc"; d.Role = "play"; }
                        else if (leaf.Count(n => Gta3RadioWavs.Contains(n)) >= 3) { d.Game = "gta3"; d.Role = "play"; }
                    }
                }
            }
            catch (Exception e) when (!(e is OperationCanceledException)) { if (image == null) Log.Write("Could not read " + d.Name + ": " + e.Message); }

            string up = d.Name.ToUpperInvariant();
            if (d.Game == null)
            {
                if (Regex.IsMatch(up, "SAN.?ANDREAS")) d.Game = "gtasa";
                else if (Regex.IsMatch(up, "VICE.?CITY")) d.Game = "gtavc";
                else if (Regex.IsMatch(up, "GTA.?(3|III)\\b|THEFT.?AUTO.?(3|III)\\b")) d.Game = "gta3";
            }
            if (d.Game != null && d.Role == null)
            {
                if (d.Game == "gtasa") d.Role = "dvd";
                else if (up.Contains("PLAY")) d.Role = "play";
                else if (up.Contains("INSTALL")) d.Role = "install";
            }
        }

    }

    // ------------------------------------------------------------------
    // Installing and playing
    // ------------------------------------------------------------------

    public class Installer
    {
        private static readonly HashSet<string> SkipDiscFolders = new HashSet<string>(StringComparer.OrdinalIgnoreCase)
            { "directx", "readme", "bin", "support", "setup", "redist", "manual", "eula", "gamespy" };

        private readonly Settings settings;
        private readonly List<Disc> discs;
        private readonly Action<string, int> report; // status, percent (-1 = keep)
        public int Copied;   // files put in the game folder

        public Installer(Settings settings, List<Disc> discs, Action<string, int> report)
        {
            this.settings = settings; this.discs = discs; this.report = report;
        }

        public static string InstallDir(Settings s, GameDef g) { return Path.Combine(s.InstallRoot, g.Folder); }
        // Installed = finished by the launcher (cte.ini "<game>.installed=1") and its .exe is there. Older versions marked it
        // with cte-install.json in the game folder: moved into cte.ini once.
        public static bool IsInstalled(Settings s, GameDef g)
        {
            string dir = InstallDir(s, g), old = Path.Combine(dir, "cte-install.json");
            if (File.Exists(old)) { s.Set(g.Key + ".installed", "1"); s.Save(); try { File.Delete(old); } catch { } }
            return s.Get(g.Key + ".installed") == "1" && File.Exists(Path.Combine(dir, g.Exe));
        }

        // Deletes an installed game's folder (only ever a folder the launcher created).
        // The game (or anything else) still running from its folder locks files there
        public static bool IsRunning(Settings s, GameDef g)
        {
            string dir = Path.GetFullPath(InstallDir(s, g)).TrimEnd('\\') + "\\";
            foreach (var p in System.Diagnostics.Process.GetProcessesByName(Path.GetFileNameWithoutExtension(g.Exe)))
            {
                try { if (p.MainModule.FileName.StartsWith(dir, StringComparison.OrdinalIgnoreCase)) return true; }
                catch { return true; }
            }
            return false;
        }

        public static void Uninstall(Settings s, GameDef g)
        {
            if (IsRunning(s, g)) throw new InvalidOperationException(g.Name + " is still running. Close it first (or end " + g.Exe + " in Task Manager), then try again.");
            if (s.Get(g.Key + ".installed") != "1") throw new InvalidOperationException("That folder wasn't created by the launcher, so it was left alone.");
            // Marked first, so a half-finished uninstall shows as not installed (its switches in cte.ini stay)
            Remove(s, g);
        }

        // The game folder and everything noted about it, gone (uninstall, a cancelled or failed install)
        public static void Remove(Settings s, GameDef g)
        {
            string dir = Path.GetFullPath(InstallDir(s, g)), root = Path.GetFullPath(s.InstallRoot).TrimEnd('\\') + "\\";
            if (!dir.StartsWith(root, StringComparison.OrdinalIgnoreCase)) return;
            s.Set(g.Key + ".installed", null); s.Set(g.Key + ".mods", null); s.Set(g.Key + ".files", null); s.Set(g.Key + ".playing", null);
            s.Set(g.Key + ".installing", "1");
            s.Save();
            Io.DeleteFolder(dir);
            s.Set(g.Key + ".installing", null);
            s.Save();
        }

        // Unpacked disk images, only there while installing
        public static string TempDir(Settings s) { return Path.Combine(s.InstallRoot, "cte-temp"); }

        // A folder with the game's name that the launcher didn't make
        public static bool IsStranger(Settings s, GameDef g)
        {
            string dir = InstallDir(s, g);
            return s.Get(g.Key + ".installed") != "1" && s.Get(g.Key + ".installing") != "1" && Directory.Exists(dir) && Directory.EnumerateFileSystemEntries(dir).Any();
        }

        public static Disc Find(List<Disc> discs, string game, string role)
        {
            return discs.FirstOrDefault(d => d.Game == game && d.Role == role);
        }

        private static string CleanCabDir(string dir)
        {
            return Regex.Replace(dir ?? "", "<[^>]*>", "").Replace('/', '\\').Trim('\\', ' ');
        }

        private class OutsideFile { public string Name, Dir, Group; }

        // Some installers (San Andreas) keep a file group per game folder, named after it
        // ("models", "data", "audio", ...), with paths inside the cabinet relative to that folder
        private static string WithGroupFolder(string rel, string group)
        {
            if (string.IsNullOrEmpty(group) || !Regex.IsMatch(group, "^(anim|audio|data|models|movies|text)$", RegexOptions.IgnoreCase)) return rel;
            if (rel.Equals(group, StringComparison.OrdinalIgnoreCase) || rel.StartsWith(group + "\\", StringComparison.OrdinalIgnoreCase)) return rel;
            return rel.Length > 0 ? group + "\\" + rel : group;
        }

        // Files of the installer itself that live on the disc, never game files
        private static bool IsInstallerFile(string name)
        {
            return Regex.IsMatch(name ?? "", "^(data\\d+\\.(cab|hdr)|engine32\\.cab|layout\\.bin|setup\\.(exe|ini|inx|ibt|isn|bmp|skin)|install\\.(exe|ini)|autorun\\.inf|_setup.*|isscript\\.msi|.*\\.(iss|ini)$)", RegexOptions.IgnoreCase)
                && !string.Equals(name, "gta3.ini", StringComparison.OrdinalIgnoreCase);
        }

        private static string OutsideDest(OutsideFile w, string target, string root)
        {
            string rel = w.Dir;
            if (root.Length > 0 && rel.StartsWith(root, StringComparison.OrdinalIgnoreCase)) rel = rel.Substring(root.Length).TrimStart('\\');
            return rel.Length > 0 ? Path.Combine(target, rel, w.Name) : Path.Combine(target, w.Name);
        }

        private readonly HashSet<OutsideFile> outsideDone = new HashSet<OutsideFile>();

        private void CopyOutside(IsoFs fs, List<OutsideFile> wanted, string target, string root, GameDef g, HashSet<string> written)
        {
            foreach (var w in wanted)
            {
                if (outsideDone.Contains(w)) continue;
                string dest = OutsideDest(w, target, root);
                if (File.Exists(dest)) { outsideDone.Add(w); continue; }
                // Same folder on the disc first, then the file name anywhere outside installer folders
                string key = fs.Files.Keys.FirstOrDefault(k => string.Equals(k.Replace('/', '\\'), (w.Dir.Length > 0 ? w.Dir + "\\" : "") + w.Name, StringComparison.OrdinalIgnoreCase))
                          ?? fs.Files.Keys.FirstOrDefault(k => string.Equals(k.Substring(k.LastIndexOf('/') + 1), w.Name, StringComparison.OrdinalIgnoreCase)
                                                               && (k.IndexOf('/') < 0 || !SkipDiscFolders.Contains(k.Substring(0, k.IndexOf('/')))));
                if (key == null) continue;
                // Found under a folder on the disc: keep that folder (e.g. audio/STREAMS)
                if (key.IndexOf('/') >= 0 && w.Dir.Length == 0)
                {
                    dest = Path.Combine(target, key.Replace('/', '\\'));
                    if (File.Exists(dest)) { outsideDone.Add(w); continue; }
                }
                report("Copying " + w.Name + "...", -1);
                fs.CopyTo(key, dest);
                Copied++;
                written.Add(dest.ToLowerInvariant());
                outsideDone.Add(w);
                // A SafeDisc loader needs its .icd next to it
                if (string.Equals(w.Name, g.Exe, StringComparison.OrdinalIgnoreCase))
                {
                    string stem = Path.GetFileNameWithoutExtension(w.Name);
                    foreach (var sib in fs.Files.Keys.Where(k => k.IndexOf('/') < 0 && k.EndsWith(".icd", StringComparison.OrdinalIgnoreCase)
                                                                 && Path.GetFileNameWithoutExtension(k).Equals(stem, StringComparison.OrdinalIgnoreCase)).ToList())
                    {
                        string sdest = Path.Combine(Path.GetDirectoryName(dest), sib);
                        if (!File.Exists(sdest)) { fs.CopyTo(sib, sdest); Copied++; }
                    }
                }
            }
        }

        private int CopyLooseFolders(IsoFs fs, string target, HashSet<string> written)
        {
            int copied = 0;
            foreach (var key in fs.Files.Keys.ToList())
            {
                int slash = key.IndexOf('/');
                if (slash < 0) continue; // root files are installer files
                if (SkipDiscFolders.Contains(key.Substring(0, slash))) continue;
                var e = fs.Get(key);
                string dest = Path.Combine(target, e.Path.Replace('/', '\\'));
                if (!written.Add(dest.ToLowerInvariant())) continue;
                report(string.Format("Copying {0} ({1} MB)...", e.Path, e.Size >> 20), -1);
                fs.CopyTo(key, dest);
                copied++;
            }
            return copied;
        }

        public void Install(GameDef g)
        {
            string target = InstallDir(settings, g);
            var installDisc = Find(discs, g.Key, g.InstallRole);
            var playDisc = Find(discs, g.Key, g.PlayRole);
            if (installDisc == null || (installDisc.Header == null && installDisc.Zip == null)) throw new InvalidOperationException("No " + g.Name + " install disk found in your disk folder.");

            Directory.CreateDirectory(settings.InstallRoot);
            var drive = new DriveInfo(Path.GetPathRoot(Path.GetFullPath(settings.InstallRoot)));
            var zipped = new[] { installDisc, playDisc }.Where(d => d != null && d.Zip != null).Distinct().ToList();
            long need = (6L << 30) + zipped.Sum(d => d.ZipSize);   // zipped images are unpacked for the install
            if (drive.AvailableFreeSpace < need)
                throw new IOException(string.Format("Not enough free space on {0} ({1:0.0} GB free, about {2:0} GB needed).", drive.Name, drive.AvailableFreeSpace / (double)(1L << 30), Math.Ceiling(need / (double)(1L << 30))));

            if (IsRunning(settings, g)) throw new InvalidOperationException(g.Name + " is still running. Close it first (or end " + g.Exe + " in Task Manager), then try again.");
            settings.Set(g.Key + ".installing", "1");   // until everything, mods included, is in place (MainForm.InstallOne)
            settings.Save();
            Io.DeleteFolder(target);   // an earlier, unfinished install
            foreach (var d in zipped) ZipDisks.Unpack(d, TempDir(settings), report);
            if (installDisc.Header == null) throw new InvalidDataException(installDisc.Name + " isn't a " + g.Name + " install disk.");
            Directory.CreateDirectory(target);
            var written = new HashSet<string>();
            var outsideWanted = new List<OutsideFile>();
            string exeRoot = "";

            using (var fs = installDisc.Open())
            {
                var cab = IsCab.FromImage(fs, installDisc.Header);
                var all = cab.ListFiles();

                // Only the game's own files: skip InstallShield's engine/support files and DirectX
                var files = all.Where(f => string.Equals(f.Name, g.Exe, StringComparison.OrdinalIgnoreCase)
                    || !Regex.IsMatch(f.Group ?? "", "^<(Engine|Support)>|directx|redist", RegexOptions.IgnoreCase)).ToList();

                // The game's root is wherever its .exe lives in the installer
                var exeEntry = files.FirstOrDefault(f => string.Equals(f.Name, g.Exe, StringComparison.OrdinalIgnoreCase));
                string root = exeEntry != null ? CleanCabDir(exeEntry.Directory) : "";

                int done = 0;
                foreach (var f in files)
                {
                    done++;
                    string rel = CleanCabDir(f.Directory);
                    if (root.Length > 0)
                    {
                        if (string.Equals(rel, root, StringComparison.OrdinalIgnoreCase)) rel = "";
                        else if (rel.StartsWith(root + "\\", StringComparison.OrdinalIgnoreCase)) rel = rel.Substring(root.Length + 1);
                    }
                    rel = WithGroupFolder(rel, f.Group);
                    string dest = rel.Length > 0 ? Path.Combine(target, rel, f.Name) : Path.Combine(target, f.Name);
                    if (!written.Add(dest.ToLowerInvariant()) && !Regex.IsMatch(f.Group ?? "", "english|american|default", RegexOptions.IgnoreCase))
                    {
                        continue;
                    }
                    report(string.Format("{0}: unpacking {1} ({2} MB)...", g.Name, f.Name, f.Size >> 20), (int)(100L * done / Math.Max(1, files.Count)));
                    cab.ExtractTo(f.Index, dest);
                    Copied++;
                }
                Copied += CopyLooseFolders(fs, target, written);

                // Files the installer copies from the disc itself instead of its archive
                // (e.g. a protected .exe), handled after the Play disc below
                outsideWanted = cab.ListFiles(true).Where(f => !f.InCabinet
                        && !Regex.IsMatch(f.Group ?? "", "^<(Engine|Support)>|directx|redist", RegexOptions.IgnoreCase)
                        && !IsInstallerFile(f.Name))
                    .Select(f => new OutsideFile { Name = f.Name, Dir = WithGroupFolder(CleanCabDir(f.Directory), f.Group), Group = f.Group }).ToList();
                if (!outsideWanted.Any(w => string.Equals(w.Name, g.Exe, StringComparison.OrdinalIgnoreCase)) && !files.Any(f => string.Equals(f.Name, g.Exe, StringComparison.OrdinalIgnoreCase)))
                    outsideWanted.Add(new OutsideFile { Name = g.Exe, Dir = root, Group = "(fallback)" });
                exeRoot = root;
                CopyOutside(fs, outsideWanted, target, exeRoot, g, written);
            }

            if (playDisc != null && playDisc != installDisc)
            {
                using (var fs = playDisc.Open())
                {
                    Copied += CopyLooseFolders(fs, target, written);
                    CopyOutside(fs, outsideWanted, target, exeRoot, g, written);
                }
            }
            var stillMissing = outsideWanted.Where(w => !outsideDone.Contains(w) && !File.Exists(OutsideDest(w, target, exeRoot))).Select(w => w.Name).ToList();
            if (stillMissing.Count > 0)
                Log.Write(stillMissing.Count + " files the installer expects from a disk weren't found: " + string.Join(", ", stillMissing.Take(15)) + (stillMissing.Count > 15 ? ", ..." : ""));

            string exe = Path.Combine(target, g.Exe);
            if (!File.Exists(exe))
            {
                var stray = Directory.GetFiles(target, g.Exe, SearchOption.AllDirectories).FirstOrDefault();
                Log.Write(g.Exe + " missing from the game folder" + (stray != null ? "; found at " + stray : "") + ". Top folders: " +
                    string.Join(", ", Directory.GetDirectories(target).Select(Path.GetFileName)));
                throw new FileNotFoundException("Install finished but " + g.Exe + " wasn't found on the disk image.");
            }
        }

    }

    public static class Pe
    {
        // One line about a .exe that can't start on today's Windows, null when there's nothing to say
        public static string ProtectionNote(GameDef g, string dir)
        {
            var p = Protection(Path.Combine(dir, g.Exe));
            return p.Count == 0 ? null : g.Exe + " still has its disk protection (" + string.Join(", ", p) + "), which Windows 10/11 doesn't run: put your own disk-free " + g.Exe + " in the game folder.";
        }

        // Looks for section names left by old disc copy protection.
        public static List<string> Protection(string exe)
        {
            var found = new List<string>();
            try
            {
                var buf = new byte[8192];
                int n;
                using (var fs = File.OpenRead(exe)) n = fs.Read(buf, 0, buf.Length);
                int pe = BitConverter.ToInt32(buf, 0x3C);
                if (pe <= 0 || pe + 24 >= n || buf[pe] != 'P' || buf[pe + 1] != 'E') return found;
                int count = BitConverter.ToUInt16(buf, pe + 6);
                int sec = pe + 24 + BitConverter.ToUInt16(buf, pe + 20);
                for (int i = 0; i < count; i++)
                {
                    int o = sec + i * 40;
                    if (o + 8 > n) break;
                    string name = Encoding.ASCII.GetString(buf, o, 8).TrimEnd('\0').ToLowerInvariant();
                    if ((name == "stxt371" || name == "stxt774") && !found.Contains("SafeDisc")) found.Add("SafeDisc");
                    if ((name == ".securom" || name == ".cms_t" || name == ".cms_d" || name == ".dsstext") && !found.Contains("SecuROM")) found.Add("SecuROM");
                }
            }
            catch (Exception e) { Log.Write("Could not inspect " + exe + ": " + e.Message); }
            return found;
        }
    }

    // ------------------------------------------------------------------
    // Mods: downloaded at install time from their authors' own GitHub releases
    // (SilentPatch by Silent; Widescreen Fix + Ultimate ASI Loader by ThirteenAG)
    // ------------------------------------------------------------------

    public static class Mods
    {
        // Pinned versions: every install gets exactly the tested files.
        // SilentPatch 2026 Update Hotfix #1 is downloaded from Silent's own fixed release (it contains edited
        // Rockstar map files, which we don't host) and checked against its SHA-256.
        // The Widescreen Fix files are frozen copies built into the launcher (see vendor/widescreenfix).
        private class Mod { public string Label, Url, Sha256, Resource; }

        private const string SP = "https://github.com/CookiePLMonster/SilentPatch/releases/download/1.1-BUILD34.1-SA/";

        private static List<Mod> For(string game)
        {
            var list = new List<Mod>();
            if (game == "gta3")
            {
                list.Add(new Mod { Label = "Widescreen Fix", Resource = "GTA3.WidescreenFix.zip", Sha256 = "46303a225d1b4b02354230ec507248491a99be8d09bdcaf0297c103c692f60d2" });
                list.Add(new Mod { Label = "SilentPatch", Resource = "SilentPatchIII.zip", Sha256 = "6d5ebab21126345a2b33e0aa5737a28eaa7c5822a45fa796690793c668a519f3" });
                list.Add(new Mod { Label = "SilentPatch DDraw", Resource = "SilentPatchDDraw.zip", Sha256 = "e41b3b84dc185789884588af56c9916d223c527fb495e355435e2e8e263f84e0" });
            }
            else if (game == "gtavc")
            {
                list.Add(new Mod { Label = "Widescreen Fix", Resource = "GTAVC.WidescreenFix.zip", Sha256 = "955391a35ddd58e27d313b4c04a9ac5de2b23ee64b2ba922f5b2d30f8657e9a1" });
                list.Add(new Mod { Label = "SilentPatch", Url = SP + "SilentPatchVC.zip", Sha256 = "37189b72835316ac1d20d13e686d5fe986ffde51755de5d730ba5795378840ab" });
                list.Add(new Mod { Label = "SilentPatch DDraw", Resource = "SilentPatchDDraw.zip", Sha256 = "e41b3b84dc185789884588af56c9916d223c527fb495e355435e2e8e263f84e0" });
            }
            else
            {
                list.Add(new Mod { Label = "Widescreen Fix", Resource = "GTASA.WidescreenFix.zip", Sha256 = "563078bfae5ad93be548d9378d4a97809762fb3a8dfdf0ef65e6023beadeb3ae" });
                list.Add(new Mod { Label = "SilentPatch", Resource = "SilentPatchSA.zip", Sha256 = "0837bbdc0548a4a952f924adefd2bb6eacc866407f153844fe1f56995668c42c" });
            }
            return list;
        }

        // Mods in place: "<game>.mods=1" in cte.ini (older versions: cte-mods.txt in the game folder, moved in once)
        public static bool Installed(GameDef g, string dir)
        {
            string old = Path.Combine(dir, "cte-mods.txt");
            if (File.Exists(old)) { Settings.Current.Set(g.Key + ".mods", "1"); Settings.Current.Save(); try { File.Delete(old); } catch { } }
            return Settings.Current.Get(g.Key + ".mods") == "1";
        }

        public static void Install(GameDef g, string dir, Action<string> status)
        {
            Exception failed = null;
            foreach (var m in For(g.Key))
            {
                Io.Cancel.ThrowIfCancellationRequested();
                status("Installing " + m.Label + "...");
                try
                {
                    using (var z = m.Resource != null ? Vendored.Zip(m.Resource, m.Sha256) : Pinned.Zip(m.Url, m.Sha256, m.Label, status)) Extract(z, dir);
                    Log.Write(m.Label + " installed for " + g.Name);
                }
                catch (Exception e) when (!(e is OperationCanceledException)) { failed = e; }   // the others still go in
            }
            Ready(g, dir, status);
            ApplySettings(g, dir);
            if (failed != null) throw failed;
            Settings.Current.Set(g.Key + ".mods", "1");
            Settings.Current.Save();
        }

        // Every switch's files in the game folder, switched off, so a switch is instant (owner, 2026-12-17)
        public static bool IsReady(GameDef g, string dir) { return Looks.IsReady(g, dir) && Lod.IsReady(g, dir) && BetterAudio.IsReady(dir) && MenuMap.IsReady(g, dir); }

        public static void Ready(GameDef g, string dir, Action<string> status)
        {
            foreach (var step in new Action[] { () => Looks.Ready(g, dir, status), () => Lod.Ready(g, dir), () => BetterAudio.Ready(g, dir), () => MenuMap.Ensure(g, dir, status), () => Borderless.Ensure(dir) })
            {
                Io.Cancel.ThrowIfCancellationRequested();
                try { step(); }
                catch (Exception e) when (!(e is OperationCanceledException)) { Log.Write("Couldn't get a mod ready for " + g.Name + ": " + e.Message); }
            }
        }

        // What still has to come from the mods' authors (see vendor/README.md), fetched in the background at start
        public static void Prefetch(Settings s)
        {
            foreach (var g in Games.All)
            {
                string dir = Installer.InstallDir(s, g);
                if (Installer.IsInstalled(s, g) && Installed(g, dir) && IsReady(g, dir)) continue;
                foreach (var m in For(g.Key).Where(m => m.Url != null)) Pinned.Fetch(m.Url, m.Sha256, m.Label);
                Looks.Prefetch(g);
                MenuMap.Prefetch(g);
            }
        }

        // Settings we choose for the mods, applied on install and before every Play
        // (so existing installs pick up changes). Only these keys are touched.
        private static IEnumerable<Tuple<string, string, string, string>> Overrides(string game)
        {
            if (game == "gtavc")
            {
                yield return Tuple.Create(@"scripts\GTAVC.WidescreenFix.ini", "MISC", "HQRadarDisc", "1");   // same as III and SA
                yield return Tuple.Create(@"scripts\MenuMapVC.ini", "MENUMAP", "BackgroundColor", "152 203 254 255");   // round the map: the blue of the map's own sea, measured on both sides of the seam in the owner's screenshot (2026-12-18: 149 200 241 was a little darker)
            }
            if (game != "gtasa")
            {
                // 8x MSAA by the Widescreen Fix (the game's own multisampling): it then also blacks out the MSAA edge lines
                // (HideAABug = 2, its default). Its SMAA doesn't work together with MSAA (its own note), so off.
                string wsf = game == "gta3" ? @"scripts\GTA3.WidescreenFix.ini" : @"scripts\GTAVC.WidescreenFix.ini";
                yield return Tuple.Create(wsf, "GRAPHICS", "ForceMultisamplingLevel", "8");
                yield return Tuple.Create(wsf, "GRAPHICS", "SMAA", "0");
                yield return Tuple.Create(wsf, "GRAPHICS", "HideAABug", "2");
            }
            // Detailed distance: streaming memory at the Limit Adjuster's maximum for a .exe without large address
            // awareness (512 MB; its "auto" gives III/VC 256, SA 384): room for Project2DFX's extra detail with the Widescreen
            // Fix loading all three islands at once (NoIslandLoading=1). v0.16.22; it didn't fix open #0 (that was fog, LodValues).
            yield return Tuple.Create(@"scripts\III.VC.SA.LimitAdjuster.ini", game == "gta3" ? "GTA3LIMITS" : game == "gtavc" ? "VCLIMITS" : "SALIMITS", "MemoryAvailable", "512");
            yield return Tuple.Create(@"scripts\III.VC.SA.LimitAdjuster.ini", "OPTIONS", "Log", "1");   // checked after exit (Lod.ReportLog)
            if (game == "gtasa")
            {
                // Alt-tab keeps the game running: the Widescreen Fix's own option (our plugin also hides the focus loss)
                yield return Tuple.Create(@"scripts\GTASA.WidescreenFix.ini", "MISC", "AllowAltTabbingWithoutPausing", "1");
                yield return Tuple.Create(@"scripts\skygfx.ini", "SkyGfx", "doRadiosity", "1");   // PS2 glow on (restores installs where an earlier version turned it off)
                // ... as strong as the PS2's (its default; 20 from v0.16.20 to v0.38.1; owner, 2027-01-01: "the exact ps2 ones")
                yield return Tuple.Create(@"scripts\skygfx.ini", "SkyGfx", "radiosityIntensity", "35");
                // Trees with a blue outline (owner, 2026-12-17): leaf edges more than half solid wrote depth, so the sky stayed round them.
                // 180 is what players settled on (gtaforums 898494); at 255 other see-through things break
                yield return Tuple.Create(@"scripts\skygfx.ini", "SkyGfx", "zwriteThreshold", "255");   // SA trees without the blue-green edges (owner's pick, 2026-12-18; 180 wasn't enough)
            }
            else
                // III/VC: SkyGfx's default Trails (0). v0.16.2-0.16.6 set 1 ("leeds"): that is the Liberty/Vice City Stories
                // filter, not the PS2 III/VC one (too bright and blue); this puts installs from those versions back
                yield return Tuple.Create(@"scripts\skygfx.ini", "SkyGfx", "trailsSwitch", "0");
        }

        // Project2DFX's distant light coronas at 0.6 of its size: at 1 they look too big far away (owner, v0.16.6).
        // Its settings are in scripts\<plugin>.cfg (ini format, [LIGHTS] DistantLightSize, 0.25..4), which it writes
        // itself on its first start; read at start and whenever the file changes.
        // III 0.4: at 0.6 its street-lamp coronas were still too big (owner, v0.16.16)
        // Distant street-lamp coronas: owner found 0.6, then 0.4 too big (SA screenshot, v0.16.36: big glowing balls down the
        // street). SA 0.25 (Project2DFX's minimum: SA's lamps are the biggest and the most), III/VC 0.3.
        static string DistantLightSize(GameDef g) { return g.Key == "gtasa" ? "0.25" : "0.3"; }

        // Project2DFX's view distance (DISTANCE.ViewDistance, default 1000 m: far clip and fog start pushed out by that much)
        // at 0 = the game's own fog and far clip, in all three. Classic keeps the original fog (goal). Open #0: in III's
        // overhead camera the ground and pedestrians came out solid fog colour (pale lilac at dawn, owner screenshot,
        // v0.16.22), while what skips the fog (newspapers, leaves, the El train) was fine: the fog start pushed past
        // that camera's view range fogs everything near. Its draw and detail distances (more detail far away) stay.
        static IEnumerable<Tuple<string, string, string>> LodValues(GameDef g)
        {
            yield return Tuple.Create("LIGHTS", "DistantLightSize", DistantLightSize(g));
            // The mod's stand-in cars far away, swapped for real ones on the way: they vanish in plain sight (owner, 2026-12-30: "ghost cars")
            yield return Tuple.Create("LIGHTS", "DistantTraffic", "0");
            yield return Tuple.Create("DISTANCE", "ViewDistance", "0");
            // Full-detail models to Project2DFX's default 600 m (DetailDistance 2). v0.16.26 set 1 on a misread video: the
            // z-fighting is there with Detailed distance off too (owner), and 1 only shortened the detail. This puts it back.
            // Maximum detail (owner: "maximum LOD every time"): DetailDistance below,
            // DrawDistance 5 = the city's low-detail models 5x farther (its max), ShadowDistance 8 (its max). Our 512 MB
            // streaming memory is what Project2DFX wants for full LOD distances. ViewDistance stays 0 (the game's own fog).
            // v0.23.4: 4 (1200 m) asks for far more than the 512 MB hold, so the game throws out what is close to the player and buildings and
            // textures went missing (owner, 2026-12-30). III and VC: 2 (600 m, Project2DFX's own); SA, many times bigger: 1 (300 m).
            yield return Tuple.Create("DISTANCE", "DetailDistance", g.Key == "gtasa" ? "1" : "2");
            yield return Tuple.Create("DISTANCE", "DrawDistance", "5");
            yield return Tuple.Create("DISTANCE", "ShadowDistance", "8");
        }

        static void LodLightSize(GameDef g, string dir)
        {
            string plugin = g.Key == "gta3" ? "IIILodLights" : g.Key == "gtavc" ? "VCLodLights" : "SALodLights";
            string scripts = Path.Combine(dir, "scripts"), cfg = Path.Combine(scripts, plugin + ".cfg");
            if (!File.Exists(Path.Combine(scripts, plugin + ".asi"))) return;
            foreach (var v in LodValues(g))
                try
                {
                    bool set;
                    string line = v.Item2 + " = " + v.Item3 + "\r\n";
                    if (!File.Exists(cfg)) { File.WriteAllText(cfg, "[" + v.Item1 + "]\r\n" + line); set = true; }
                    else if (!Regex.IsMatch(File.ReadAllText(cfg), @"^\s*\[" + v.Item1 + @"\]", RegexOptions.Multiline | RegexOptions.IgnoreCase))
                    { File.AppendAllText(cfg, "\r\n[" + v.Item1 + "]\r\n" + line); set = true; }
                    else set = Ini.Set(cfg, v.Item1, v.Item2, v.Item3);
                }
                catch (Exception e) { Log.Write("Couldn't update " + plugin + ".cfg: " + e.Message); }
        }

        public static void ApplySettings(GameDef g, string dir)
        {
            LodLightSize(g, dir);
            Looks.EnsureSharptrails(g, dir, null);
            MenuMap.Ensure(g, dir, null);
            // A ticked switch must really be on in the game (owner): any of its files missing is put back before Play
            try { Crt.RemoveReShade(dir); } catch (Exception e) { Log.Write("Couldn't remove ReShade's old files: " + e.Message); }
            try { Lod.Repair(g, dir); } catch (Exception e) { Log.Write("Detailed distance repair failed: " + e.Message); }
            foreach (var o in Overrides(g.Key))
            {
                string path = Path.Combine(dir, o.Item1);
                try { if (File.Exists(path)) Ini.Set(path, o.Item2, o.Item3, o.Item4); }
                catch (Exception e) { Log.Write("Couldn't update " + o.Item1 + ": " + e.Message); }
            }
            ModOptions.Apply(g, dir);
        }

        // Extracts a zip into the game folder, keeping the player's own settings files.
        private static int Extract(ZipArchive z, string dir)
        {
            int n = 0;
            {
                foreach (var e in z.Entries)
                {
                    if (e.Name.Length == 0) continue;
                    string rel = e.FullName.Replace('/', '\\');
                    if (rel.Contains("..")) continue;
                    string dest = Path.Combine(dir, rel);
                    if (File.Exists(dest) && rel.EndsWith(".ini", StringComparison.OrdinalIgnoreCase)) continue;
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    e.ExtractToFile(dest, true);
                    n++;
                }
            }
            return n;
        }
    }

    // ------------------------------------------------------------------
    // Self-update from the latest GitHub release
    // ------------------------------------------------------------------

    // Pause-menu map: Interactive Menu Map by gennariarmando, v0.120 (III gets a map in the pause menu, it has none; VC's
    // is replaced: zoom, waypoint, blips, zone names). No licence that allows redistribution, so downloaded from his
    // release (pinned + checksum) into scripts\ before every Play when missing; its .ini is kept once there.
    public static class MenuMap
    {
        const string Base = "https://github.com/gennariarmando/menu-map/releases/download/v0.120/";
        static string Name(GameDef g) { return g.Key == "gta3" ? "MenuMapIII" : "MenuMapVC"; }
        static string Sha(GameDef g) { return g.Key == "gta3" ? "eda103f3bb36aff52898df2b7bc03363a4c3ef88588bcfa97ac758bf4fabad3b" : "623c7e3d237891ab1057be11171a6cc42c9657d5234fd09a340f2ff715d2a5b5"; }

        public static bool IsReady(GameDef g, string dir) { return g.Key == "gtasa" || File.Exists(Path.Combine(dir, "scripts", Name(g) + ".asi")); }
        public static void Prefetch(GameDef g) { if (g.Key != "gtasa") Pinned.Fetch(Base + Name(g) + ".zip", Sha(g), "Menu map"); }

        public static void Ensure(GameDef g, string dir, Action<string> status)
        {
            if (g.Key == "gtasa") return;   // SA has its own map
            string scripts = Path.Combine(dir, "scripts");
            if (File.Exists(Path.Combine(scripts, Name(g) + ".asi"))) return;
            try
            {
                Directory.CreateDirectory(scripts);
                using (var z = Pinned.Zip(Base + Name(g) + ".zip", Sha(g), "Menu map", status))
                    foreach (var e in z.Entries.Where(x => x.Name.Length > 0 && x.FullName == x.Name))
                    {
                        string dest = Path.Combine(scripts, e.Name);
                        if (e.Name.EndsWith(".ini", StringComparison.OrdinalIgnoreCase) && File.Exists(dest)) continue;
                        e.ExtractToFile(dest, true);
                    }
                Log.Write("Menu map installed for " + g.Name);
            }
            catch (Exception e) when (!(e is OperationCanceledException)) { Log.Write("Menu map not installed: " + e.Message); }
        }
    }

    // Optional "PS2 graphics": SkyGfx by aap, downloaded from its author's release (pinned + checksum)
    // on first use. Switching off only renames the .asi so the game stops loading it.
    public static class Looks
    {
        // The graphics, one of three per game (owner, 2027-01-01: "graphics should be a toggle, so PC, PS2 or SHADER which makes the games realistic as possible").
        // PS2: SkyGfx, its Trails colours and, for San Andreas, the PS2's time cycle. PC: the game as it came for the PC. Shader: that with our own light, shadows,
        // soft shade and wet roads (cte.asi, CTE_REAL); none of the PS2's colour filters, which lay orange and brown over everything.
        public const string Pc = "pc", Ps2 = "ps2", Shader = "shader";
        public static string Of(Settings s, GameDef g) { string v = (s.Get(g.Key + ".graphics") ?? "").ToLowerInvariant(); return v == Pc || v == Ps2 ? v : Shader; }
        public static void Apply(GameDef g, string dir, string graphics, Action<string> status) { if (IsClassic(dir) != (graphics == Ps2)) SetClassic(g, dir, graphics == Ps2, status); }

        private const string SkyVcUrl = "https://github.com/aap/skygfx_vc/releases/download/v3.0b/SkyGfx_III_VC_3.0b.zip";
        private const string SkyVcSha = "c005c34ed8d6e838bcfd0c862e6ce3509473464f6eab2d32ea9a53c486b98970";
        private const string SkySaUrl = "https://github.com/aap/skygfx/releases/download/v4.2b/SkyGfx_SA_4.2b.zip";
        private const string SkySaSha = "317c21daa29d2a84e0ea4e835c8a997cf10bcd826b18249e3a1db21af685d28a";

        private static string Asi(string dir) { return Path.Combine(dir, "scripts", "skygfx.asi"); }

        public static bool IsClassic(string dir) { return File.Exists(Asi(dir)); }

        // III/VC Trails, the PS2 colour filter, without its blur: aap's Sharptrails 2.0a (MIT), pinned download from his
        // release (the same author's SkyGfx 3.0b chains to it on its default trailsSwitch=0). It draws the Trails colour on
        // the current frame only (a pixel shader; needs rwd3d9.dll, which SkyGfx brings), no blend with the last frame.
        // Part of the PS2 graphics; the game's Trails setting is on only when it is there (ClassicSettings).
        private const string SharpUrl = "https://github.com/aap/sharptrails/releases/download/v2.0a/sharptrails_2.0a.zip";
        private const string SharpSha = "778249ba115d8ad43612cbbdf5ec07e7bd999b83fa69f6302cb331189de95c65";
        private static string SharpAsi(string dir) { return Path.Combine(dir, "scripts", "sharptrails.asi"); }
        public static bool HasSharptrails(string dir) { return File.Exists(SharpAsi(dir)) && File.Exists(Path.Combine(dir, "rwd3d9.dll")); }

        public static bool IsReady(GameDef g, string dir)
        {
            return (File.Exists(Asi(dir)) || File.Exists(Asi(dir) + ".off")) && (g.Key == "gtasa" || File.Exists(SharpAsi(dir)) || File.Exists(SharpAsi(dir) + ".off"));
        }

        public static void Prefetch(GameDef g)
        {
            bool sa = g.Key == "gtasa";
            Pinned.Fetch(sa ? SkySaUrl : SkyVcUrl, sa ? SkySaSha : SkyVcSha, "SkyGfx");
            if (!sa) Pinned.Fetch(SharpUrl, SharpSha, "Sharptrails");
        }

        // Files in place, switched off (a switch then only renames them)
        public static void Ready(GameDef g, string dir, Action<string> status)
        {
            if (!File.Exists(Asi(dir)) && !File.Exists(Asi(dir) + ".off")) Download(g, dir, status, Asi(dir) + ".off");
            if (g.Key != "gtasa" && !File.Exists(SharpAsi(dir)) && !File.Exists(SharpAsi(dir) + ".off")) GetSharptrails(g, dir, SharpAsi(dir) + ".off", status);
        }

        static void GetSharptrails(GameDef g, string dir, string asi, Action<string> status)
        {
            using (var z = Pinned.Zip(SharpUrl, SharpSha, "Sharptrails", status))
            {
                Directory.CreateDirectory(Path.GetDirectoryName(asi));
                z.Entries.First(e => e.FullName == "sharptrails_2.0a/sharptrails.dll").ExtractToFile(asi, true);
                string rw = Path.Combine(dir, "rwd3d9.dll");
                if (!File.Exists(rw)) z.Entries.First(e => e.FullName == "sharptrails_2.0a/rwd3d9.dll").ExtractToFile(rw, true);
            }
            Log.Write("Sharptrails installed for " + g.Name);
        }

        // Before every Play (III/VC): on with the PS2 graphics, off without it
        public static void EnsureSharptrails(GameDef g, string dir, Action<string> status)
        {
            if (g.Key == "gtasa") return;
            string asi = SharpAsi(dir), off = asi + ".off";
            try
            {
                if (!IsClassic(dir))
                {
                    if (File.Exists(asi)) { if (File.Exists(off)) File.Delete(off); File.Move(asi, off); }
                    return;
                }
                if (File.Exists(asi)) return;
                if (File.Exists(off)) { File.Move(off, asi); return; }
                GetSharptrails(g, dir, asi, status);
            }
            catch (Exception e) { Log.Write("Sharptrails not installed: " + e.Message); }
        }

        public static void SetClassic(GameDef g, string dir, bool on, Action<string> status)
        {
            string asi = Asi(dir), off = asi + ".off";
            if (on)
            {
                if (File.Exists(asi)) return;
                if (File.Exists(off)) File.Move(off, asi);
                else Download(g, dir, status, asi);
                if (g.Key == "gtasa") UsePs2Timecycle(dir, true);
                EnsureSharptrails(g, dir, status);
            }
            else
            {
                if (File.Exists(asi)) { if (File.Exists(off)) File.Delete(off); File.Move(asi, off); }
                EnsureSharptrails(g, dir, status);
            }
        }

        // San Andreas' time cycle (data\timecyc.dat), before every launch: the PS2's, which ships with the PC game as timecycp.dat and SkyGfx's PS2
        // preset is made for, with PS2 graphics; the PC's own (kept as timecyc.cte-pc.dat) with PC and Shader.
        public static void Timecycle(string dir, bool ps2)
        {
            if (ps2) { EnsurePs2Timecycle(dir); return; }
            try { UsePs2Timecycle(dir, false); } catch (Exception e) { Log.Write("PC lighting not set: " + e.Message); }
        }
        private static void EnsurePs2Timecycle(string dir)
        {
            try
            {
                string tc = Path.Combine(dir, "data", "timecyc.dat"), ps2File = Path.Combine(dir, "data", "timecycp.dat");
                string ini = Path.Combine(dir, "scripts", "skygfx.ini");
                if (!File.Exists(ps2File)) { Log.Write("PS2 lighting: no timecycp.dat in this install"); return; }
                bool same = File.Exists(tc) && File.ReadAllBytes(tc).SequenceEqual(File.ReadAllBytes(ps2File));
                if (!same) { UsePs2Timecycle(dir, true); Log.Write("PS2 lighting: timecycp.dat now used as timecyc.dat"); }
                if (File.Exists(ini)) Ini.Set(ini, "SkyGfx", "usePCTimecyc", "0");
            }
            catch (Exception e) { Log.Write("PS2 lighting not set: " + e.Message); }
        }

        // SkyGfx for SA expects the PS2 time cycle; the PC game ships it as timecycp.dat
        private static void UsePs2Timecycle(string dir, bool ps2)
        {
            string tc = Path.Combine(dir, "data", "timecyc.dat");
            string pcBackup = Path.Combine(dir, "data", "timecyc.cte-pc.dat");
            string ps2File = Path.Combine(dir, "data", "timecycp.dat");
            if (ps2)
            {
                if (!File.Exists(ps2File))
                {
                    Ini.Set(Path.Combine(dir, "scripts", "skygfx.ini"), "SkyGfx", "usePCTimecyc", "1");
                    return;
                }
                if (!File.Exists(pcBackup) && File.Exists(tc)) File.Copy(tc, pcBackup);
                File.WriteAllBytes(tc, File.ReadAllBytes(ps2File));
            }
            else if (File.Exists(pcBackup))
            {
                File.Copy(pcBackup, tc, true);
                File.Delete(pcBackup);
            }
        }

        private static void Download(GameDef g, string dir, Action<string> status, string asi)
        {
            bool sa = g.Key == "gtasa";
            {
                string sub = g.Key == "gta3" ? "III/" : "VC/";
                using (var z = Pinned.Zip(sa ? SkySaUrl : SkyVcUrl, sa ? SkySaSha : SkyVcSha, "SkyGfx", status))
                {
                    foreach (var e in z.Entries)
                    {
                        if (e.Name.Length == 0) continue;
                        string name = e.FullName.Substring(e.FullName.IndexOf('/') + 1);   // drop the top folder
                        string dest = null;
                        if (name == "skygfx.asi") dest = @"scripts\" + Path.GetFileName(asi);
                        else if (sa && name == "skygfx1.ini") dest = @"scripts\skygfx.ini";          // the PS2 preset only
                        else if (sa && name.StartsWith("neo/")) dest = name.Replace('/', '\\');
                        else if (!sa && name == "rwd3d9.dll") dest = "rwd3d9.dll";
                        else if (!sa && name == sub + "skygfx.ini") dest = @"scripts\skygfx.ini";
                        else if (!sa && name.StartsWith(sub + "neo/")) dest = name.Substring(sub.Length).Replace('/', '\\');
                        if (dest == null || dest.Contains("..")) continue;
                        string full = Path.Combine(dir, dest);
                        if (File.Exists(full) && dest.EndsWith(".ini", StringComparison.OrdinalIgnoreCase)) continue;
                        Directory.CreateDirectory(Path.GetDirectoryName(full));
                        e.ExtractToFile(full, true);
                    }
                }
                Log.Write("SkyGfx installed for " + g.Name);
            }
        }
    }

    // Optional "Better audio": DSOAL + OpenAL Soft by kcat (LGPL), downloaded from its author's release
    // (pinned + checksum) on first use. Restores DirectSound3D + EAX (up to 4), headphone surround (HRTF),
    // and high-quality resampling. (It can't stand in for a missing device: DSOAL takes its device
    // list from Windows, so with nothing connected the games still find no sound card.)
    public static class BetterAudio
    {

        public static bool IsOn(string dir) { return File.Exists(Path.Combine(dir, "dsound.dll")) && File.Exists(Path.Combine(dir, "dsoal-aldrv.dll")); }

        public static bool IsReady(string dir) { return IsOn(dir) || (File.Exists(Path.Combine(dir, "dsound.dll.off")) && File.Exists(Path.Combine(dir, "dsoal-aldrv.dll"))); }
        public static void Ready(GameDef g, string dir) { if (!IsReady(dir)) Put(g, dir, Path.Combine(dir, "dsound.dll.off")); }

        static void Put(GameDef g, string dir, string ds)
        {
            using (var z = Vendored.Zip("DSOAL-Win32.zip", "57b81d3377c4c14b237d34b70b8f1cc52fe0d04caf999c74d7ff3faa04f2a295"))
            {
                z.Entries.First(e => e.FullName == "DSOAL/Win32/dsound.dll").ExtractToFile(ds, true);
                z.Entries.First(e => e.FullName == "DSOAL/Win32/dsoal-aldrv.dll").ExtractToFile(Path.Combine(dir, "dsoal-aldrv.dll"), true);
            }
            Log.Write("DSOAL installed for " + g.Name);
        }

        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            string ds = Path.Combine(dir, "dsound.dll"), off = ds + ".off", al = Path.Combine(dir, "dsoal-aldrv.dll");
            if (on)
            {
                if (File.Exists(off) && File.Exists(al) && !File.Exists(ds)) File.Move(off, ds);
                if (!IsOn(dir)) Put(g, dir, ds);
                if (File.Exists(off)) File.Delete(off);
                Configure(dir, AudioOut.Default());
            }
            else
            {
                if (File.Exists(ds)) { if (File.Exists(off)) File.Delete(off); File.Move(ds, off); }
            }
        }

        // GTA III's Miles Sound System (mss32.dll) loads DirectSound by its full System32 path, so DSOAL's dsound.dll in the
        // game folder was never used (v0.16.3 log: "C:\WINDOWS\SYSTEM32\DSOUND.DLL"): no EAX, "hardware not available".
        // Windows' DLL redirection fixes that without touching any file of the game: with a folder "<game>.exe.local"
        // next to the .exe, a DLL found in that folder is loaded from there whatever path the program asks for
        // (only for .exe files without a manifest, like these). The folder holds only DSOAL (dsound.dll + its
        // dsoal-aldrv.dll), so nothing else is redirected (a plain ".local" file would also send dxwrapper's System32
        // d3d9.dll back to its own stub). Kept in step before every launch; removed when Better audio is off.
        public static void Redirect(string exe, bool on)
        {
            string dir = Path.GetDirectoryName(exe), local = exe + ".local";
            var files = new[] { "dsound.dll", "dsoal-aldrv.dll" };
            try
            {
                if (File.Exists(local)) { Log.Write("Audio: " + Path.GetFileName(local) + " is a file, not changed"); return; }
                if (on && IsOn(dir))
                {
                    Directory.CreateDirectory(local);
                    foreach (var f in files)
                    {
                        string src = Path.Combine(dir, f), dst = Path.Combine(local, f);
                        if (!File.Exists(dst) || !File.ReadAllBytes(dst).SequenceEqual(File.ReadAllBytes(src))) File.Copy(src, dst, true);
                    }
                    Log.Write("Audio: DSOAL also in " + Path.GetFileName(local) + " (for games that load DirectSound from System32)");
                }
                else if (Directory.Exists(local))
                {
                    foreach (var f in files) { string p = Path.Combine(local, f); if (File.Exists(p)) File.Delete(p); }
                    if (!Directory.EnumerateFileSystemEntries(local).Any()) Directory.Delete(local);
                }
            }
            catch (Exception e) { Log.Write("Audio: redirection not set: " + e.Message); }
        }

        // DSOAL and OpenAL Soft write their own logs next to the game (they inherit these from the launcher);
        // after the game closes, their warnings and errors go into the launcher log
        public static void PrepareLogs(string dir)
        {
            bool on = IsOn(dir);
            foreach (var name in new[] { "dsoal.log", "alsoft.log" }) try { File.Delete(Path.Combine(dir, name)); } catch { }
            Environment.SetEnvironmentVariable("DSOAL_LOGLEVEL", on ? "2" : null);
            Environment.SetEnvironmentVariable("DSOAL_LOGFILE", on ? Path.Combine(dir, "dsoal.log") : null);
            Environment.SetEnvironmentVariable("ALSOFT_LOGLEVEL", on ? "2" : null);
            Environment.SetEnvironmentVariable("ALSOFT_LOGFILE", on ? Path.Combine(dir, "alsoft.log") : null);
            // OpenAL Soft output: WASAPI only (or nothing without a device), whatever alsoft.ini it finds. Its DirectSound
            // backend would load "dsound.dll", which our plugin sends to DSOAL (tweaks.cpp, RedirectDsound): a loop.
            Environment.SetEnvironmentVariable("ALSOFT_DRIVERS", on ? (AudioOut.Default() == null ? "null" : "wasapi") : null);
            Environment.SetEnvironmentVariable("ALSOFT_CONF", on ? Path.Combine(dir, "alsoft.ini") : null);
        }

        // Which sound libraries the game has loaded (and from where): logged whenever that changes, e.g. when the
        // player picks another audio device/provider in the menu. Answers "did the game load DSOAL's dsound.dll?"
        public static string Modules(Process p, string dir)
        {
            // short for the log (owner: readable, only what's needed): plugins by name ("scripts\\skygfx.asi" -> "skygfx"),
            // the sound path in one word (DSOAL / OpenAL / Miles), not the Miles plugins inside mss\\
            var files = Launch.ModulePaths(p)
                .Where(x => Regex.IsMatch(Path.GetFileName(x), @"^(dsound|dsoal-aldrv|openal32|soft_oal|mss32|eax|eax\d*|wrap_oal)\.dll$|\.(m3d|flt|asi)$", RegexOptions.IgnoreCase))
                .Select(x => x.StartsWith(dir, StringComparison.OrdinalIgnoreCase) ? x.Substring(dir.Length).TrimStart('\\') : x).ToList();
            Func<string, bool> has = n => files.Any(x => Path.GetFileName(x).Equals(n, StringComparison.OrdinalIgnoreCase));
            var hits = new List<string>();
            hits.Add(has("dsoal-aldrv.dll") && has("dsound.dll") ? "sound: DSOAL" : has("openal32.dll") || has("soft_oal.dll") ? "sound: OpenAL" : has("mss32.dll") ? "sound: Miles" : "sound: ?");
            hits.AddRange(files.Where(x => x.EndsWith(".asi", StringComparison.OrdinalIgnoreCase) && !x.StartsWith(@"mss\", StringComparison.OrdinalIgnoreCase))
                .Select(x => Path.GetFileNameWithoutExtension(x)).OrderBy(x => x, StringComparer.OrdinalIgnoreCase));
            return string.Join(", ", hits);
        }

        public static void ReportLogs(string dir)
        {
            if (!IsOn(dir)) return;
            foreach (var name in new[] { "dsoal.log", "alsoft.log" })
            {
                string f = Path.Combine(dir, name);
                try
                {
                    if (!File.Exists(f)) { Log.Write("Audio: no " + name + " (the game didn't load " + (name == "dsoal.log" ? "DSOAL's dsound.dll" : "OpenAL Soft") + ")"); continue; }
                    var all = File.ReadAllLines(f);
                    var lines = all.Where(x => Regex.IsMatch(x, @"\b(EE|WW)\b|rror|arning|EAX|ardware|Initializing|DirectSoundCreate|QuerySupport|GetCaps|backend|Opened|Loading config|dsound", RegexOptions.IgnoreCase))
                        .Select(x => x.Trim()).Distinct().Take(30).ToList();
                    // shown: real errors only; known harmless ones (the games' EAX "Environment Size" of 0, the speaker
                    // config query) and everything else go to the detail log
                    foreach (var x in lines)
                        if (Regex.IsMatch(x, @"\(EE\)|:err:") && !x.Contains("Environment Size") && !x.Contains("0x88890004"))   // 0x88890004: the headphones went off or away meanwhile
                            Log.Write("Audio error (" + name + "): " + x);
                }
                catch { }
            }
        }

        // Written before every launch, for whatever is connected right now
        public static void Configure(string dir, AudioOut.Device dev)
        {
            var sb = new StringBuilder();
            sb.Append("# Written by Classic Trilogy Enhanced before each launch\r\n[general]\r\n");
            if (dev == null) sb.Append("drivers = null\r\n");                      // no sound device: play silently instead of failing
            else sb.Append("drivers = wasapi\r\n");   // WASAPI only: its DirectSound backend would load DSOAL itself (see tweaks.cpp)
            sb.Append("resampler = bsinc48\r\n");                                  // highest quality
            if (dev != null && dev.Headphones) sb.Append("channels = stereo\r\nstereo-mode = headphones\r\nstereo-encoding = hrtf\r\n");
            sb.Append("\r\n[eax]\r\nenable = true\r\n");
            // EAX reverb (the games' "echo") 6 dB quieter: at full level it was too prominent and its tail was heard
            // in the pause menu (owner, v0.16.15). III 12 dB quieter: still too strong at -6 there (owner, v0.16.38).
            bool iii = File.Exists(Path.Combine(dir, "gta3.exe")), vc = File.Exists(Path.Combine(dir, "gta-vc.exe"));
            // III and VC 5 dB quieter overall (owner, 2026-12-18: too loud with every volume slider at its maximum; SA is the reference)
            if (iii || vc) sb.Insert(sb.ToString().IndexOf("resampler", StringComparison.Ordinal), "volume-adjust = -5\r\n");
            sb.Append("\r\n[reverb]\r\nboost = " + (iii ? "-12" : "-6") + "\r\n");
            File.WriteAllText(Path.Combine(dir, "alsoft.ini"), sb.ToString());
            Log.Write("Audio: " + (dev == null ? "no device, silent output" : dev.Name + (dev.Headphones ? " (headphones, HRTF)" : "")) + ", echo " + (iii ? "-12" : "-6") + " dB");
        }
    }

    // Optional detailed distance: Project2DFX by ThirteenAG (GPL-3.0, frozen in vendor/project2dfx and
    // built into the launcher): lights stay visible far away and more of the city is drawn at a distance.
    public static class Lod
    {
        private static readonly Dictionary<string, Tuple<string, string, string>> Packs = new Dictionary<string, Tuple<string, string, string>>
        {
            { "gta3",  Tuple.Create("III.Project2DFX.zip", "7b20773b1c9a70cf474c399088f6bdd95a6694837f8b8e8b930ad4a233d524d2", "IIILodLights.asi") },
            { "gtavc", Tuple.Create("VC.Project2DFX.zip",  "a0618b11ac0d9f82416f4f59198f59e6614fd61fca429fcffd3c8bb2e6a30649", "VCLodLights.asi") },
            { "gtasa", Tuple.Create("SA.Project2DFX.zip",  "7ea0e2656b4f61d6cfcf94c5a94e775ce77b36bfe44bd3793289ee7078b0adae", "SALodLights.asi") },
        };
        private const string Adjuster = "III.VC.SA.LimitAdjuster.asi";

        public static bool IsOn(GameDef g, string dir) { return File.Exists(Path.Combine(dir, "scripts", Packs[g.Key].Item3)); }

        public static bool IsReady(GameDef g, string dir)
        {
            string l = Path.Combine(dir, "scripts", Packs[g.Key].Item3), a = Path.Combine(dir, "scripts", Adjuster);
            return (File.Exists(l) && File.Exists(a)) || (File.Exists(l + ".off") && File.Exists(a + ".off"));
        }
        public static void Ready(GameDef g, string dir) { if (!IsReady(g, dir)) Put(g, dir, ".off"); }

        static void Put(GameDef g, string dir, string off)
        {
            string scripts = Path.Combine(dir, "scripts");
            Directory.CreateDirectory(scripts);
            using (var z = Vendored.Zip(Packs[g.Key].Item1, Packs[g.Key].Item2))
                foreach (var e in z.Entries)
                {
                    if (e.Name.Length == 0 || e.FullName.Contains("..")) continue;
                    string dest = Path.Combine(scripts, e.Name);
                    if (File.Exists(dest) && dest.EndsWith(".ini", StringComparison.OrdinalIgnoreCase)) continue;
                    if (dest.EndsWith(".asi", StringComparison.OrdinalIgnoreCase)) { if (off.Length > 0 && File.Exists(dest)) File.Delete(dest); dest += off; }
                    e.ExtractToFile(dest, true);
                }
            Log.Write("Project2DFX installed for " + g.Name);
        }

        public static void Repair(GameDef g, string dir)
        {
            if (!IsOn(g, dir) || File.Exists(Path.Combine(dir, "scripts", Adjuster))) return;
            Set(g, dir, true, x => { });
            Log.Write("Detailed distance: missing files put back");
        }

        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            var p = Packs[g.Key];
            string scripts = Path.Combine(dir, "scripts");
            string lights = Path.Combine(scripts, p.Item3), adj = Path.Combine(scripts, Adjuster);
            if (!on)
            {
                foreach (var f in new[] { lights, adj }) if (File.Exists(f)) { if (File.Exists(f + ".off")) File.Delete(f + ".off"); File.Move(f, f + ".off"); }
                return;
            }
            if (File.Exists(lights + ".off") && File.Exists(adj + ".off"))
            {
                File.Move(lights + ".off", lights);
                File.Move(adj + ".off", adj);
            }
            else Put(g, dir, "");
        }

        // A switch that is on must really be on: the Limit Adjuster's own log (scripts\III.VC.SA.LimitAdjuster.log,
        // Log = 1) is cleared before each launch, and its streaming-memory, error and warning lines go into
        // the log after the game closes ("Detailed distance (LimitAdjuster.log): ...").
        static string AdjusterLog(string dir) { return Path.Combine(dir, "scripts", "III.VC.SA.LimitAdjuster.log"); }

        public static void PrepareLog(string dir) { try { File.Delete(AdjusterLog(dir)); } catch { } }

        public static void ReportLog(string dir)
        {
            if (!File.Exists(Path.Combine(dir, "scripts", Adjuster))) return;
            string f = AdjusterLog(dir);
            if (!File.Exists(f)) { Log.Write("Detailed distance: no III.VC.SA.LimitAdjuster.log (the Limit Adjuster didn't start in the game)"); return; }
            try
            {
                string[] all;
                using (var st = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (var r = new StreamReader(st)) all = r.ReadToEnd().Replace("\r", "").Split('\n');
                var lines = all.Where(x => Regex.IsMatch(x, @"memory|stream|error|warn|fail|address|large", RegexOptions.IgnoreCase))
                    .Select(x => x.Trim()).Where(x => x.Length > 0).Distinct().Take(12).ToList();
                if (lines.Count == 0) lines = all.Select(x => x.Trim()).Where(x => x.Length > 0).Take(6).ToList();
                foreach (var x in lines)
                    if (Regex.IsMatch(x, @"error|fail", RegexOptions.IgnoreCase)) Log.Write("Detailed distance error: " + x);
            }
            catch (Exception e) { Log.Write("Detailed distance: couldn't read III.VC.SA.LimitAdjuster.log: " + e.Message); }
        }
    }

    // Optional CRT screen: drawn by our own plugin (cte.asi, plugin/src/crt.cpp + crt.hlsl: CRT-Lottes, public domain,
    // Timothy Lottes) over every frame. The switch lives in cte.ini only ("<game>.crt"); the launcher passes it to the
    // game as CTE_CRT=1. Up to v0.16.56 this was ReShade, whose start-up popup couldn't be turned off: its files are
    // removed from the game folder before every Play.
    public static class Crt
    {
        static readonly string[] ReShadeFiles = { @"scripts\ReShade.asi", @"scripts\ReShade.asi.off", @"scripts\ReShade.ini", @"scripts\ReShade.log", "ReShade.log", "ReShadePreset.ini", "ReShade.ini" };

        // Ticked in cte.ini; never stored yet (an install from before cte.ini had it): ReShade still in the folder
        public static bool IsOn(GameDef g, string dir)
        {
            string v = Settings.Current == null ? null : Settings.Current.Get(g.Key + ".crt");
            if (v != null) return v == "1";
            return File.Exists(Path.Combine(dir, "scripts", "ReShade.asi"));
        }

        // Nothing to put in the game folder: the plugin draws it. Only what ReShade left goes.
        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            RemoveReShade(dir);
        }

        public static void RemoveReShade(string dir)
        {
            bool any = false;
            foreach (var f in ReShadeFiles)
            {
                string p = Path.Combine(dir, f);
                if (File.Exists(p)) { File.Delete(p); any = true; }
            }
            string shaders = Path.Combine(dir, "reshade-shaders");
            if (Directory.Exists(shaders)) { Directory.Delete(shaders, true); any = true; }
            if (any) Log.Write("CRT screen: ReShade's old files removed");
        }
    }

    // Optional borderless window at the desktop resolution: dxwrapper by elishacloud (zlib licence),
    // downloaded from its author's release (pinned + checksum) on first use.
    // The game never switches the screen mode, so alt-tab is instant and nothing is left behind on exit.
    public static class Borderless
    {
        // dxwrapper's documented setup: its d3d9.dll stub loads dxwrapper.dll, which reads dxwrapper.ini
        private static string Stub(string dir) { return Path.Combine(dir, "d3d9.dll"); }
        private static string Ini(string dir) { return Path.Combine(dir, "dxwrapper.ini"); }

        public static bool IsOn(string dir)
        {
            try { return File.Exists(Ini(dir)) && File.ReadAllText(Ini(dir)).Contains("EnableWindowMode = 1"); } catch { return false; }
        }

        // Part of every install (borderless, depth, MSAA; the menus capped at 60 fps)
        public static void Ensure(string dir)
        {
            string stub = Stub(dir), core = Path.Combine(dir, "dxwrapper.dll");
            if (File.Exists(stub + ".off")) File.Delete(stub + ".off");   // from versions where borderless removed the stub
            if (File.Exists(stub) && File.Exists(core)) return;
            using (var z = Vendored.Zip("dxwrapper-files.zip", "dcb66535231529654bff110dd975ae42f4a958202ac02d5db15be9bc0d135eae"))
            {
                z.Entries.First(x => x.FullName == "dxwrapper.dll").ExtractToFile(core, true);
                z.Entries.First(x => x.FullName == "Stub/d3d9.dll").ExtractToFile(stub, true);
            }
            Log.Write("dxwrapper installed for " + Path.GetFileName(dir));
        }

        static bool IsSa(string dir) { return File.Exists(Path.Combine(dir, "gta_sa.exe")) || File.Exists(Path.Combine(dir, "gta-sa.exe")); }

        public static void Configure(string dir, bool borderless)
        {
            Ensure(dir);
            File.WriteAllText(Ini(dir),
                "; Written by Classic Trilogy Enhanced\r\n" +
                "[Compatibility]\r\nEnableD3d9Wrapper = 1\r\n\r\n" +
                "[d3d9]\r\n" +
                // The Widescreen Fix holds the games at 30 fps; this second limit at 30 could hold a finished frame back up to one more
                // frame (input lag, owner 2026-12-18). Now only a cap for the menus and loading screens, which the games don't limit.
                "LimitPerFrameFPS = 60\r\n" +
                // 24-bit depth buffer (D3DFMT_D24S8 = 75) for whatever the game asks: the RenderWare Direct3D 8 driver can
                // pick 16-bit depth, which z-fights far away (III's distant bridge, owner, v0.16.23). All three games.
                "OverrideStencilFormat = 75\r\n" +
                // Thin far lines (the bridges' cables and railings) broke into stair-steps and distant textures were blurry or
                // shimmered (owner video, v0.16.24): 8x MSAA (dxwrapper tries 8, then fewer, whatever the card takes) and 16x
                // anisotropic filtering, in all three. The Widescreen Fix's SMAA stays on for the alpha-tested edges (foliage).
                // III/VC: 8x MSAA comes from the Widescreen Fix instead (Mods.Overrides, ForceMultisamplingLevel), because the
                // game then knows it has MSAA and the fix covers the MSAA edge line (HideAABug); with dxwrapper's MSAA the game
                // didn't know, and a white line showed at the top of the screen (owner, VC menus, v0.16.32). SA keeps dxwrapper's.
                "AntiAliasing = " + (IsSa(dir) ? 8 : 0) + "\r\nAnisotropicFiltering = 16\r\n" +
                // No alpha to coverage (v0.16.29 had EnableMultisamplingATOC = 1): III's radar mask is drawn with zero alpha to
                // write depth only; with alpha to coverage zero alpha covers nothing, so the map came out square (owner).
                "EnableWindowMode = " + (borderless ? 1 : 0) + "\r\n" +
                "WindowModeBorder = 0\r\nFullscreenWindowMode = " + (borderless ? 1 : 0) + "\r\nEnableCursorClip = " + (borderless ? 1 : 0) + "\r\n");
        }

        // dxwrapper's own log (dxwrapper-<game exe>.log next to dxwrapper.dll), cleared before each launch; after exit its
        // multisampling, anisotropic filtering, depth format and error lines go into the log ("dxwrapper (log): ...")
        static IEnumerable<string> Logs(string dir)
        {
            try { return Directory.GetFiles(dir, "dxwrapper-*.log"); } catch { return new string[0]; }
        }

        public static void PrepareLog(string dir) { foreach (var f in Logs(dir)) try { File.Delete(f); } catch { } }

        public static void ReportLog(string dir)
        {
            foreach (var f in Logs(dir))
                try
                {
                    string[] all;
                    using (var st = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                    using (var r = new StreamReader(st)) all = r.ReadToEnd().Replace("\r", "").Split('\n');
                    // detail log only (the picture itself is reported by our plugin: "Picture: ..."); repeats counted
                    var lines = all.Where(x => Regex.IsMatch(x, @"MultiSample|Anisotrop|StencilFormat|ATOC|Error|Warning|fail", RegexOptions.IgnoreCase))
                        .Select(x => Regex.Replace(x.Trim(), @"^\d+ \d+:\d+:\d+\.\d+\s+|^\d+:\d+:\d+\.\d+\s+", ""))
                        .Select(x => Regex.Replace(x, @"bad=[0-9A-F]+ ", "")).Where(x => x.Length > 0)
                        .GroupBy(x => x).Take(12).ToList();
                    // shown: errors only (a crash shows here as "Error occurred in the application")
                    // not shown: the game exe's own exceptions that it catches and carries on from (VC 1.0 raises the same one
                    // about 15 times at start-up, from its .rsrc section, every run; owner 2026-12-13): repeated, in the exe
                    Func<IGrouping<string, string>, bool> handled = x => x.Count() > 1 && x.Key.Contains("Error occurred in the application") &&
                        Regex.IsMatch(x.Key, @"module=.*\\(gta3|gta-vc|gta_sa)\.exe ", RegexOptions.IgnoreCase);
                    foreach (var x in lines.Where(x => Regex.IsMatch(x.Key, @"Error|fail", RegexOptions.IgnoreCase) && !handled(x)).Take(3))
                        Log.Write("dxwrapper: " + x.Key + (x.Count() > 1 ? " (x" + x.Count() + ")" : ""));
                }
                catch { }
        }

        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            Configure(dir, on);
        }
    }

    // Files built into the launcher (vendor/), checked against the tested checksum before use
    // Our own game plugin (plugin/src, built by CI into the launcher as cte.asi inside "cte.zip"): put into scripts\ before every Play in
    // all three games; its log (scripts\cte.log) goes into the log after the game closes ("Plugin (cte.log): ...").
    public static class Plugin
    {
        static string Asi(string dir) { return Path.Combine(dir, "scripts", "cte.asi"); }
        static string LogFile(string dir) { return Path.Combine(dir, "scripts", "cte.log"); }

        public static void Install(string dir)
        {
            try
            {
                byte[] data;
                using (var st = typeof(Plugin).Assembly.GetManifestResourceStream("cte.zip"))
                {
                    if (st == null) { Log.Write("Plugin: not built into this launcher"); return; }
                    using (var z = new ZipArchive(st))
                    using (var e = z.GetEntry("cte.asi").Open())
                    using (var m = new MemoryStream()) { e.CopyTo(m); data = m.ToArray(); }
                }
                string asi = Asi(dir);
                Directory.CreateDirectory(Path.GetDirectoryName(asi));
                if (!File.Exists(asi) || !File.ReadAllBytes(asi).SequenceEqual(data)) File.WriteAllBytes(asi, data);
            }
            catch (Exception e) { Log.Write("Plugin: couldn't put cte.asi in place: " + e.Message); }
        }

        public static void PrepareLog(string dir) { try { File.Delete(LogFile(dir)); } catch { } }

        // "Keep: name=value" and "Frames: ..." lines: only the last one counts (read backwards)
        static Func<string, bool> OnlyLast()
        {
            var seen = new HashSet<string>();
            return l => !(l.StartsWith("Keep: ") || l.StartsWith("Frames: ")) || seen.Add(l.StartsWith("Keep: ") ? l.Split('=')[0] : "Frames");
        }

        // The last crash the plugin saw: "at 0x..., touching ..., while ...; calls: ...". Only for a game that ended in a crash (others are caught)
        public static string CrashLine(string dir)
        {
            try
            {
                using (var st = new FileStream(LogFile(dir), FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (var r = new StreamReader(st))
                    return r.ReadToEnd().Replace("\r", "").Split('\n').Select(l => Regex.Match(l, @"Crash (at 0x.*)$")).Where(m => m.Success).Select(m => m.Groups[1].Value.Trim()).LastOrDefault();
            }
            catch { return null; }
        }

        // Did the game get as far as its first picture?
        public static bool HadPicture(string dir) { return LogHas(dir, "(first frame)"); }
        public static bool QuickLoaded(string dir) { return LogHas(dir, "Quick load: loading slot"); }
        private static bool LogHas(string dir, string what)
        {
            try
            {
                using (var st = new FileStream(LogFile(dir), FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (var r = new StreamReader(st)) return r.ReadToEnd().Contains(what);
            }
            catch { return false; }
        }

        // Owner, 2026-12-31: only whether it ran well; the numbers when it didn't
        internal static string Smooth(string fps, string slow, string uneven)
        {
            var c = System.Globalization.CultureInfo.InvariantCulture;
            double f = double.Parse(fps, c), u = double.Parse(uneven, c);
            return f >= 29 && int.Parse(slow, c) <= 2 && u < 3 ? "ran smoothly" : "didn't always run smoothly (" + fps + " fps, " + slow + "% slow, uneven by " + uneven + " ms)";
        }

        // Shown: the picture the game really got, one line for the in-game changes, and problems; the rest only in the
        // detail log. The changes come from "Tweak list: a | b", "Tweak applied: name ...", "Tweak skipped: name (...)".
        public static void ReportLog(string dir, string game)
        {
            string f = LogFile(dir);
            if (!File.Exists(Asi(dir))) return;
            if (!File.Exists(f)) { Log.Write("Plugin: no cte.log (the plugin didn't start in the game, so no in-game changes)"); return; }
            try
            {
                string[] all;
                using (var st = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (var r = new StreamReader(st)) all = r.ReadToEnd().Replace("\r", "").Split('\n');
                var lines = all.Select(l => Regex.Replace(l.Trim(), @"^\d+:\d+:\d+\.\d+\s+", "")).Where(l => l.Length > 0).Reverse().Where(new Func<string, bool>(OnlyLast())).Reverse().Distinct().ToList();
                if (all.Any(l => l.Contains("Tweak list: ")) && !lines.Any(l => l.StartsWith("Saves: "))) Log.Write("Plugin error: the game didn't ask where to keep its saves");
                List<string> tweaks = null;
                var applied = new HashSet<string>();
                foreach (var x in lines)
                {
                    if (x.StartsWith("Tweak list: ")) tweaks = x.Substring(12).Split(new[] { " | " }, StringSplitOptions.RemoveEmptyEntries).ToList();
                    // names may have brackets ("Walk key (Left Alt)"): the name ends where the address or the reason begins
                    var m = Regex.Match(x, @"^Tweak (applied|skipped): (.+?)(?:, watching | at 0x| \((?:this \.exe|couldn't|no memory))");
                    if (m.Success && m.Groups[1].Value == "applied") applied.Add(m.Groups[2].Value);
                }
                // one summary line; errors on their own lines
                var summary = new List<string>();
                var fr = all.Select(l => Regex.Match(l, @"Frames: ([\d.]+) a second, (\d+)% slow, uneven by ([\d.]+) ms")).LastOrDefault(m => m.Success);
                string frames = fr == null ? null : Smooth(fr.Groups[1].Value, fr.Groups[2].Value, fr.Groups[3].Value);
                if (frames != null) Log.Write("Frames: " + frames);
                foreach (var x in lines.Where(l => !l.StartsWith("Tweak ")).Take(40))
                {
                    if (x.StartsWith("Frames: ") || x.StartsWith("Crash at ")) continue;
                    if (x.StartsWith("Keep: pedcam=")) { Settings.Current.Set(game + ".pedcam", x.Substring(13)); Settings.Current.Save(); continue; }
                    if (x.StartsWith("Saves: ")) { if (!x.StartsWith("Saves: kept in ")) Log.Write("Plugin error: " + x); }
                    else if (x.StartsWith("Heavier cars: still looking for")) Log.Write("Plugin error: " + x);
                    else if (x.StartsWith("Device (first frame): ")) Log.Write("Picture: " + x.Substring(22));
                    else if (Regex.IsMatch(x, @"fail|error|couldn't|not ", RegexOptions.IgnoreCase)) Log.Write("Plugin error: " + x);
                    else
                    {
                        var c = Regex.Match(x, @"^CRT screen: drawing at (\d+x\d+)");
                        var p = Regex.Match(x, @"^Restore defaults: menu page (0x\w+)");
                        if (c.Success) summary.Add("CRT " + c.Groups[1].Value);
                        else if (x.StartsWith("Alt-tab: the game keeps running")) summary.Add("alt-tab kept running");
                        else if (x.StartsWith("Radio: mouse wheel seen")) summary.Add("radio wheel");
                        else if (x.StartsWith("Audio: DirectSound loads go to")) summary.Add("DSOAL");
                        else if (p.Success) summary.Add("restore defaults used (page " + p.Groups[1].Value + ")");
                        else if (Regex.IsMatch(x, @"^Restore defaults: \d+ constants")) summary.Add("restore defaults ready");
                        else if (x.StartsWith("Locked rows: drawing")) { }
                        else if (x.StartsWith("Locked rows: not found") || x.StartsWith("Locked rows: the font")) summary.Add(x);
                        else if (x.StartsWith("Locked rows: ") && x.Contains("no grey")) summary.Add("locked menu rows (no grey)");
                        else if (x.StartsWith("Locked rows: ")) summary.Add("locked menu rows grey");
                        else if (Regex.IsMatch(x, @"^(Classic Trilogy Enhanced plugin|Hooks set|Present hooked|600 frames|Reset to|Alt-tab: watching|CRT screen: on|Restore defaults: \d+ sound)")) { }
                        else summary.Add(x);
                    }
                }
                if (summary.Count > 0) Log.Write("Plugin: " + string.Join(", ", summary.Distinct()));
                if (tweaks != null)
                {
                    var notApplied = tweaks.Where(t => !applied.Contains(t)).ToList();
                    Log.Write("In-game changes: " + (tweaks.Count - notApplied.Count) + " of " + tweaks.Count + " applied" + (notApplied.Count > 0 ? "; not applied: " + string.Join(", ", notApplied) : ""));
                }
            }
            catch (Exception e) { Log.Write("Plugin: couldn't read cte.log: " + e.Message); }
        }
    }

    public static class Vendored
    {
        public static byte[] Bytes(string resource, string sha256)
        {
            byte[] data;
            using (var st = typeof(Vendored).Assembly.GetManifestResourceStream(resource))
            {
                if (st == null) throw new FileNotFoundException("The built-in " + resource + " is missing.");
                using (var m = new MemoryStream()) { st.CopyTo(m); data = m.ToArray(); }
            }
            string got;
            using (var h = SHA256.Create()) got = BitConverter.ToString(h.ComputeHash(data)).Replace("-", "").ToLowerInvariant();
            if (got != sha256) throw new InvalidDataException("The built-in " + resource + " doesn't match the tested version.");
            return data;
        }

        public static ZipArchive Zip(string resource, string sha256) { return new ZipArchive(new MemoryStream(Bytes(resource, sha256))); }
    }

    // Downloads a pinned file and checks it against the tested checksum
    // (in memory only: nothing in %TEMP%). Fetched when the launcher starts (owner, 2026-12-17: installs and switches never wait
    // for a download), about 2 MB in all, and only while a game still needs one.
    public static class Pinned
    {
        private static readonly Dictionary<string, System.Threading.Tasks.Task<byte[]>> got = new Dictionary<string, System.Threading.Tasks.Task<byte[]>>();

        public static System.Threading.Tasks.Task<byte[]> Fetch(string url, string sha256, string label)
        {
            lock (got)
            {
                System.Threading.Tasks.Task<byte[]> t;
                if (got.TryGetValue(url, out t) && !t.IsFaulted && !t.IsCanceled) return t;
                return got[url] = System.Threading.Tasks.Task.Run(() =>
                {
                    ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
                    for (int attempt = 1; ; attempt++)
                        try
                        {
                            byte[] data;
                            using (var c = new WebClient())
                            {
                                c.Headers[HttpRequestHeader.UserAgent] = "ClassicTrilogyEnhanced/" + App.Version;
                                data = c.DownloadData(url);
                            }
                            string sum;
                            using (var h = SHA256.Create()) sum = BitConverter.ToString(h.ComputeHash(data)).Replace("-", "").ToLowerInvariant();
                            if (sum != sha256) throw new InvalidDataException(label + " doesn't match the tested version (checksum " + sum.Substring(0, 12) + "...).");
                            return data;
                        }
                        catch (WebException) when (attempt < 3) { Thread.Sleep(1000); }
                });
            }
        }

        public static ZipArchive Zip(string url, string sha256, string label, Action<string> status)
        {
            var t = Fetch(url, sha256, label);
            if (!t.IsCompleted && status != null) status("Downloading " + label + "...");
            try { t.Wait(Io.Cancel); }
            catch (AggregateException e) { throw new IOException(label + " couldn't be downloaded: " + e.GetBaseException().Message, e.GetBaseException()); }
            return new ZipArchive(new MemoryStream(t.Result));
        }
    }

    // Starts a game. The in-game changes (frame limiter, City life, menu locks, speed blur, the Better audio redirect) are
    // made from inside the game by our plugin (scripts\cte.asi, plugin/src/tweaks.cpp), which reads which game and which
    // City life level from CTE_GAME / CTE_CITYLIFE in the environment the game inherits. The launcher never writes into
    // the game's memory. The .exe file on disk is never modified.
    public static class Launch
    {
        public static Process Start(string exe, string dir, string key, int cityLife, int handling, bool crt, int quickSlot, bool tireless, bool retry, bool reload, bool fresh, string graphics, bool plain, string pedCam)
        {
            Environment.SetEnvironmentVariable("CTE_RELOAD", reload ? "1" : "0");
            Environment.SetEnvironmentVariable("CTE_FRESH", fresh ? "1" : "0");
            Environment.SetEnvironmentVariable("CTE_REAL", graphics == Looks.Shader ? "1" : graphics == Looks.Ps2 ? "2" : "0");
            Environment.SetEnvironmentVariable("CTE_PLAIN", plain ? "1" : "0");
            Environment.SetEnvironmentVariable("CTE_RETRY", retry ? "1" : "0");
            Environment.SetEnvironmentVariable("CTE_TIRELESS", tireless ? "1" : "0");
            Environment.SetEnvironmentVariable("CTE_PEDCAM", pedCam);
            Environment.SetEnvironmentVariable("CTE_HANDLING", handling.ToString(System.Globalization.CultureInfo.InvariantCulture));
            Environment.SetEnvironmentVariable("CTE_QUICKLOAD", quickSlot.ToString(System.Globalization.CultureInfo.InvariantCulture));
            Environment.SetEnvironmentVariable("CTE_CRT", crt ? "1" : "0");
            Environment.SetEnvironmentVariable("CTE_SAVES", UserFiles.Root);
            Environment.SetEnvironmentVariable("CTE_GAME", key);
            Environment.SetEnvironmentVariable("CTE_CITYLIFE", cityLife.ToString(System.Globalization.CultureInfo.InvariantCulture));
            Process p;
            try { p = Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = dir, UseShellExecute = false }); }
            catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 740)   // the .exe is set to run as administrator
            { p = Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = dir, UseShellExecute = true }); }
            Tie(p);
            return p;
        }

        // Launcher and game are tied (owner, 2026-12-14): the game goes into a job that ends everything in it when the
        // launcher's handle to the job closes, i.e. when the launcher ends in any way (closing it is refused while a game
        // runs; End task in Task Manager or a crash ends the game too). Windows' own job objects; nothing is written into
        // the game. An elevated game can't be put in our job: then it simply isn't tied.
        private static IntPtr job;
        private static void Tie(Process p)
        {
            if (p == null) return;
            try
            {
                if (job == IntPtr.Zero)
                {
                    IntPtr j = CreateJobObject(IntPtr.Zero, null);
                    if (j == IntPtr.Zero) return;
                    var info = new JOBOBJECT_EXTENDED_LIMIT_INFORMATION();
                    info.BasicLimitInformation.LimitFlags = 0x2000;   // JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
                    int size = Marshal.SizeOf(typeof(JOBOBJECT_EXTENDED_LIMIT_INFORMATION));
                    IntPtr ptr = Marshal.AllocHGlobal(size);
                    try
                    {
                        Marshal.StructureToPtr(info, ptr, false);
                        if (!SetInformationJobObject(j, 9 /* JobObjectExtendedLimitInformation */, ptr, (uint)size)) return;
                    }
                    finally { Marshal.FreeHGlobal(ptr); }
                    job = j;
                }
                if (!AssignProcessToJobObject(job, p.Handle)) Log.Write("Game not tied to the launcher (Windows refused: " + Marshal.GetLastWin32Error() + ")");
            }
            catch (Exception e) { Log.Write("Game not tied to the launcher: " + e.Message); }
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct JOBOBJECT_BASIC_LIMIT_INFORMATION
        {
            public long PerProcessUserTimeLimit, PerJobUserTimeLimit;
            public uint LimitFlags;
            public UIntPtr MinimumWorkingSetSize, MaximumWorkingSetSize;
            public uint ActiveProcessLimit;
            public UIntPtr Affinity;
            public uint PriorityClass, SchedulingClass;
        }
        [StructLayout(LayoutKind.Sequential)]
        private struct IO_COUNTERS { public ulong ReadOperationCount, WriteOperationCount, OtherOperationCount, ReadTransferCount, WriteTransferCount, OtherTransferCount; }
        [StructLayout(LayoutKind.Sequential)]
        private struct JOBOBJECT_EXTENDED_LIMIT_INFORMATION
        {
            public JOBOBJECT_BASIC_LIMIT_INFORMATION BasicLimitInformation;
            public IO_COUNTERS IoInfo;
            public UIntPtr ProcessMemoryLimit, JobMemoryLimit, PeakProcessMemoryUsed, PeakJobMemoryUsed;
        }
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] private static extern IntPtr CreateJobObject(IntPtr attr, string name);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool SetInformationJobObject(IntPtr job, int cls, IntPtr info, uint len);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);

        [DllImport("psapi.dll", SetLastError = true)] private static extern bool EnumProcessModulesEx(IntPtr h, [Out] IntPtr[] mods, int cb, out int needed, uint filter);
        [DllImport("psapi.dll", CharSet = CharSet.Unicode)] private static extern uint GetModuleFileNameEx(IntPtr h, IntPtr mod, StringBuilder name, uint size);

        // Full paths of every module the game has loaded right now (Switch check, sound libraries)
        public static List<string> ModulePaths(Process p)
        {
            var list = new List<string>();
            try
            {
                if (p.HasExited) return list;
                var mods = new IntPtr[1024]; int needed;
                if (!EnumProcessModulesEx(p.Handle, mods, mods.Length * IntPtr.Size, out needed, 0x03 /* LIST_MODULES_ALL */)) return list;
                var name = new StringBuilder(520);
                for (int i = 0; i < Math.Min(mods.Length, needed / IntPtr.Size); i++)
                {
                    name.Length = 0;
                    if (GetModuleFileNameEx(p.Handle, mods[i], name, (uint)name.Capacity) > 0) list.Add(name.ToString());
                }
            }
            catch { }
            return list;
        }
    }

    // San Andreas' gta_sa.set (Documents), edited before each launch, only when its whole layout checks out
    // (CMenuManager::Load/SaveSettings): version 6, the key bindings (4 controller types x N actions x
    // {action id, key, order}), then the menu settings with their 'T', 0x1D and '_' markers.
    // - Every launch: video mode 0 = "none saved", so the game takes its default mode, which the Widescreen Fix makes
    //   the desktop resolution (32-bit, best refresh rate); Frame Limiter on.
    // - Once per install ("bright"): Brightness 192 (8 of 16 steps); players adjust it as they like (owner, 2026-12-12).
    // - Once per install ("gtasa.done" in cte.ini): Sprint on Left Shift and Jump on Space when they are still
    //   the PC defaults the other way round; the control schemes (controls2, controls3); radio on the mouse wheel
    //   down = next, up = previous (radiowheel, like III/VC).
    // No file yet (new install or Reset settings): the owner's complete file (assets/defaults/gta_sa.set) is written first.
    public static class SaSettings
    {
        const int PedJumping = 12, PedSprint = 13, Space = 0x20;

        public static void Prepare(string userFolder, string gameDir)
        {
            string path = Path.Combine(userFolder, "gta_sa.set");
            try
            {
                if (!File.Exists(path))
                {
                    // not saved yet (new install or reset): the owner's complete file (assets/defaults), like III/VC
                    Directory.CreateDirectory(userFolder);
                    using (var st = typeof(SaSettings).Assembly.GetManifestResourceStream("defaults.gta_sa.set"))
                    using (var m = new MemoryStream()) { st.CopyTo(m); File.WriteAllBytes(path, m.ToArray()); }
                    Settings.Current.SetDone("gtasa", new string[0]);   // a new file: the once-only defaults apply to it again
                    Log.Write("gta_sa.set: default settings written");
                }
                var d = File.ReadAllBytes(path);
                if (d.Length < 64 || BitConverter.ToInt32(d, 0) < 6) { Log.Write("gta_sa.set: unknown layout, not changed"); return; }
                int n = 0;
                while (4 + n * 12 + 12 <= d.Length && BitConverter.ToInt32(d, 4 + n * 12) == n) n++;
                if (n < 40 || n > 100) { Log.Write("gta_sa.set: unknown layout, not changed"); return; }
                for (int type = 1; type < 4; type++)
                    for (int a = 0; a < n; a++)
                    {
                        int at = 4 + (type * n + a) * 12;
                        if (at + 12 > d.Length || BitConverter.ToInt32(d, at) != a) { Log.Write("gta_sa.set: unknown layout, not changed"); return; }
                    }
                int bri = 4 + 4 * n * 12 + 4 + 8;          // after the bindings: mouse accel (4), 8 one-byte settings
                int tMark = bri + 14, vm = bri + 22, fl = bri + 21, gs = bri + 35, under = gs + 16;
                if (under >= d.Length || d[tMark] != (byte)'T' || d[gs] != 0x1D || d[under] != (byte)'_') { Log.Write("gta_sa.set: unknown layout, not changed"); return; }

                bool changed = false;
                var notes = new List<string>();
                if (BitConverter.ToInt32(d, vm) != 0) { Put(d, vm, 0); changed = true; notes.Add("resolution: desktop"); }
                if (d[fl] != 1) { d[fl] = 1; changed = true; notes.Add("frame limiter on"); }

                var done = Settings.Current.Done("gtasa", gameDir);
                done.Add("bright");   // up to v0.18
                if (done.Add("bright2") && BitConverter.ToInt32(d, bri) != 192) { Put(d, bri, 192); changed = true; notes.Add("brightness 8/16 (once)"); }
                if (!done.Contains("mouse"))
                {
                    // CCamera::m_fMouseAccelHorzntl (just before the one-byte settings): 1/640 = 5 of 16 slider steps
                    // (the slider shows it / 0.005)
                    float acc = BitConverter.ToSingle(d, bri - 12);
                    if (acc > 0.0001f && acc < 0.01f) { Buffer.BlockCopy(BitConverter.GetBytes(1f / 640f), 0, d, bri - 12, 4); changed = true; notes.Add("mouse 5/16 (once)"); }
                    done.Add("mouse");
                }
                if (!done.Contains("volume"))
                {
                    d[bri - 5] = 64; d[bri - 4] = 64; changed = true; done.Add("volume"); notes.Add("sound effects and radio 64 (full, once)");   // m_nSfxVolume, m_nRadioVolume: 0..64
                }
                if (!done.Contains("controls"))
                {
                    int jump = 4 + PedJumping * 12 + 4, sprint = 4 + PedSprint * 12 + 4;   // keyboard keys
                    int jumpKey = BitConverter.ToInt32(d, jump), sprintKey = BitConverter.ToInt32(d, sprint);
                    if (sprintKey == Space && jumpKey > 0xFF)   // a special key (Left Shift), not a letter
                    {
                        Put(d, jump, Space); Put(d, sprint, jumpKey); changed = true; notes.Add("sprint Shift, jump Space (once)");
                    }
                    done.Add("controls");
                }
                if (!done.Contains("radiowheel"))
                {
                    // like III/VC (owner, 2026-12-12): mouse wheel down = next station (VEHICLE_RADIO_STATION_UP, 26), up =
                    // previous (27); SA's PC default is the other way round (mouse buttons: 4 wheel up, 5 wheel down)
                    int up = 4 + (2 * n + 26) * 12 + 4, down = 4 + (2 * n + 27) * 12 + 4;
                    if (BitConverter.ToInt32(d, up) == 4 && BitConverter.ToInt32(d, down) == 5)
                    { Put(d, up, 5); Put(d, down, 4); changed = true; notes.Add("radio: wheel down next, up previous (once)"); }
                    done.Add("radiowheel");
                }
                if (!done.Contains("controls2"))
                {
                    // same PC scheme as III/VC (Controls); SA's "no key" for the keyboard: the value most of its empty
                    // keyboard slots hold (rsNULL 1056 when it's there)
                    int At(int t, int a) => 4 + (t * n + a) * 12;
                    var counts = new Dictionary<int, int>();
                    for (int t = 0; t < 2; t++) for (int a = 0; a < n; a++) { int k = BitConverter.ToInt32(d, At(t, a) + 4); counts[k] = counts.TryGetValue(k, out int c) ? c + 1 : 1; }
                    int nul = counts.ContainsKey(1056) ? 1056 : counts.OrderByDescending(x => x.Value).First().Key;
                    if (n >= 59 && Controls.Apply(Controls.Sa, n,
                        (t, a) => BitConverter.ToInt32(d, At(t, a) + 4), (t, a) => BitConverter.ToInt32(d, At(t, a) + 8),
                        (t, a, k, o) => { Put(d, At(t, a) + 4, k); Put(d, At(t, a) + 8, o); }, nul))
                    { changed = true; notes.Add("controls: V changes the camera, arrows instead of the numpad, no spare duplicates (once)"); }
                    done.Add("controls2");
                }
                if (done.Add("controls3"))
                {
                    int At(int t, int a) => 4 + (t * n + a) * 12;
                    if (n >= 59 && Controls.ApplyOne(Controls.SaOne, n,
                        (t, a) => BitConverter.ToInt32(d, At(t, a) + 4), (t, a) => BitConverter.ToInt32(d, At(t, a) + 8),
                        (t, a, k, o) => { Put(d, At(t, a) + 4, k); Put(d, At(t, a) + 8, o); }))
                    { changed = true; notes.Add("controls: one key per action (once)"); }
                }
                if (changed) File.WriteAllBytes(path, d);
                Settings.Current.SetDone("gtasa", done);
                if (notes.Count > 0) Log.Write("Set in gta_sa.set: " + string.Join(", ", notes));
            }
            catch (Exception e) { Log.Write("gta_sa.set not changed: " + e.Message); }
        }

        static void Put(byte[] d, int at, int v) { Buffer.BlockCopy(BitConverter.GetBytes(v), 0, d, at, 4); }
    }

    // GTA III's gta3.set and Vice City's gta_vc.set (Documents), edited before each launch when the layout checks out
    // (exact size, the "stuffmorestuff..." filler at its place, a sane draw distance). Layout (from the owner's files and
    // re3/reVC CMenuManager::SaveSettings): [VC: version (4)] key bindings (4 types x 41/44 actions x {key, order}),
    // filler (51/50), then one-byte settings, the draw distance (float), the skin name (256) and a few more.
    // The games write these files in text mode (fopen "w"): on disk every 0x0A byte is 0x0D 0x0A, so the size varies;
    // the layout below is the file as the game reads it back.
    // - Every launch: video mode 0 (the game then takes its default, which the Widescreen Fix makes the desktop size),
    //   Frame Limiter on, III Frame Sync off, Trails off (its frame blending doubles the picture when the camera moves;
    //   the PS2 colour filter without the blur needs Sharptrails-style code: open).
    //   Brightness once per install ("bright"; III middle 256, VC 12/16); players adjust it as they like (owner, 2026-12-12).
    // - Once per install ("<game>.done" in cte.ini, cleared when the file is new): music and sound effects at full (127),
    //   Sprint on Left Shift and Jump on Space (III binds Sprint to Right Shift only), the control schemes.
    // - No settings file yet: a complete default one (assets/defaults) is written first, so the first start already has them.
    // One PC key scheme for all three (owner): V changes the camera (III has one camera action for on foot and vehicles,
    // like the others); no numpad keys: the actions that used the numpad as directions (first-person look, turrets,
    // SA's aircraft pitch) get the arrow keys, and the arrows come off everything else (walking/driving stay on WASD);
    // the right-hand/navigation duplicates (Right Ctrl/Shift, Insert, Delete, Home, End, Page Up/Down, Enter) go where the
    // action still has another keyboard key; unused actions (network talk, debug camera, screenshot, d-pad toggle, mouse
    // pointer toggle) and every joystick slot are cleared. Mouse buttons stay. Same RsKeyCodes in all three.
    // Action numbers per game: III/VC from their own files (jump 11, sprint 12; VC adds duck 14 = C and phone 15 = Tab),
    // SA from gta-reversed's eControllerAction (jump 12, sprint 13, as SaSettings already uses).
    public static class Controls
    {
        public const int Up = 1019, Down = 1020, Left = 1021, Right = 1022, V = 'V';
        public class Map { public int Camera; public int[] Arrows; public int[] Unused; }   // Arrows: {action, key} pairs
        public static readonly Map Iii = new Map { Camera = 10, Arrows = new[] { 20, Left, 21, Right, 34, Up, 35, Down, 25, Left, 26, Right, 27, Up, 28, Down }, Unused = new[] { 33, 36, 37, 38, 39, 40 } };
        public static readonly Map Vc = new Map { Camera = 10, Arrows = new[] { 22, Left, 23, Right, 36, Up, 37, Down, 27, Left, 28, Right, 29, Up, 30, Down }, Unused = new[] { 35, 38, 39, 40, 41, 42, 43 } };
        public static readonly Map Sa = new Map { Camera = 11, Arrows = new[] { 32, Left, 33, Right, 51, Up, 52, Down, 38, Left, 39, Right, 40, Up, 41, Down, 22, Up, 23, Down }, Unused = new[] { 46, 53, 54, 55, 56, 57, 58 } };

        // Owner's scheme (v0.16.40, marker "controls3"): ONE binding per action, keyboard or mouse, never both. Keys are
        // RsKeyCodes / characters; mouse buttons are negative here (-1 left, -2 middle, -3 right, -4 wheel up, -5 wheel down,
        // stored in the mouse slot as 1..5). Tilde key = '`' (96). Actions not listed keep only their first binding.
        public const int LMB = -1, MMB = -2, RMB = -3, WheelUp = -4, WheelDown = -5, Tilde = '`', LCtrl = 1049, Backspace = 1042;
        public static readonly Dictionary<int, int> IiiOne = new Dictionary<int, int>
        {   // fire, sniper zoom in/out, look behind (on foot), radio, horn, sub-mission, handbrake, target
            { 0, LMB }, { 7, WheelUp }, { 8, WheelDown }, { 13, MMB }, { 16, WheelUp }, { 17, 'H' }, { 18, Tilde }, { 19, ' ' }, { 32, RMB },
        };
        public static readonly Dictionary<int, int> VcOne = new Dictionary<int, int>
        {   // as III, plus crouch on Left Ctrl
            { 0, LMB }, { 7, WheelUp }, { 8, WheelDown }, { 13, MMB }, { 14, LCtrl }, { 18, WheelUp }, { 19, 'H' }, { 20, Tilde }, { 21, ' ' }, { 34, RMB },
        };
        public static readonly Dictionary<int, int> SaOne = new Dictionary<int, int>
        {   // fire, next/previous weapon, zoom in/out, crouch, vehicle fire (secondary fire stays Left Ctrl), next/previous radio,
            // user track skip, horn, sub-mission, aim. SA's menu shows action 41 as "Special ctrl up" and 40 as "down": Up arrow
            // = the row that says up, like III/VC.
            { 0, LMB }, { 2, WheelDown }, { 3, WheelUp }, { 8, WheelUp }, { 9, WheelDown }, { 15, LCtrl }, { 18, LMB }, { 26, WheelUp }, { 27, WheelDown },
            { 28, Backspace }, { 29, 'H' }, { 30, Tilde }, { 40, Down }, { 41, Up }, { 45, RMB },
        };

        // get(type, action) -> key; set(type, action, key, order). Types: 0/1 keyboard (empty = nullKey), 2 mouse, 3 joystick (empty 0).
        public static bool ApplyOne(Dictionary<int, int> table, int actions, Func<int, int, int> get, Func<int, int, int> getOrder, Action<int, int, int, int> set, int nullKey = 1056)
        {
            bool changed = false;
            for (int a = 0; a < actions; a++)
            {
                var key = new int[4]; var ord = new int[4];
                for (int t = 0; t < 4; t++) { key[t] = get(t, a); ord[t] = getOrder(t, a); }
                var want = new[] { nullKey, nullKey, 0, 0 };
                int target;
                if (table.TryGetValue(a, out target))
                {
                    if (target < 0) want[2] = -target;
                    else want[key[1] == target ? 1 : 0] = target;
                }
                else
                {
                    // keep the first binding (lowest order) only
                    int best = -1;
                    for (int t = 0; t < 4; t++)
                    {
                        bool bound = t < 2 ? key[t] != nullKey && key[t] != 0 : key[t] != 0;
                        if (bound && (best < 0 || (ord[t] > 0 && (ord[best] <= 0 || ord[t] < ord[best])))) best = t;
                    }
                    if (best >= 0) want[best] = key[best];
                }
                bool same = true;
                for (int t = 0; t < 4; t++) if (want[t] != key[t] || (IsBound(want, t, nullKey) ? ord[t] != 1 : ord[t] != 0)) same = false;
                if (same) continue;
                for (int t = 0; t < 4; t++) set(t, a, want[t], IsBound(want, t, nullKey) ? 1 : 0);
                changed = true;
            }
            return changed;
        }

        static bool IsBound(int[] k, int t, int nullKey) { return t < 2 ? k[t] != nullKey && k[t] != 0 : k[t] != 0; }

        static bool Numpad(int k) { return k >= 1023 && k <= 1039; }
        static bool Arrow(int k) { return k >= Up && k <= Right; }
        // Insert, Delete, Home, End, Page Up/Down, Enter, Right Shift, Right Ctrl
        static bool Spare(int k) { return (k >= 1013 && k <= 1018) || k == 1045 || k == 1047 || k == 1050; }

        // get(type, action) -> key; set(type, action, key, order). Mouse (type 2) is left alone; orders are renumbered 1..n
        // per action in their old order. Returns whether anything changed.
        public static bool Apply(Map m, int actions, Func<int, int, int> get, Func<int, int, int> getOrder, Action<int, int, int, int> set, int nullKey = 1056)
        {
            int Null = nullKey;
            bool changed = false;
            var arrowFor = new Dictionary<int, int>();
            for (int i = 0; i + 1 < m.Arrows.Length; i += 2) arrowFor[m.Arrows[i]] = m.Arrows[i + 1];
            for (int a = 0; a < actions; a++)
            {
                var key = new int[4]; var ord = new int[4];
                for (int t = 0; t < 4; t++) { key[t] = get(t, a); ord[t] = getOrder(t, a); }
                var old = (int[])key.Clone();
                bool unused = Array.IndexOf(m.Unused, a) >= 0;
                for (int t = 0; t < 2; t++)
                    if (unused || Numpad(key[t]) || (Arrow(key[t]) && !arrowFor.ContainsKey(a))) key[t] = Null;
                if (a == m.Camera) { key[0] = V; key[1] = Null; }
                int arrow;
                // only where the numpad was used: a wrong action number (or the player's own key) is never overwritten
                if (arrowFor.TryGetValue(a, out arrow) && (Numpad(old[0]) || Numpad(old[1]))) { key[0] = arrow; if (key[1] == arrow || Numpad(key[1])) key[1] = Null; }
                for (int t = 0; t < 2; t++)
                    if (Spare(key[t]) && key[1 - t] != Null && !Spare(key[1 - t])) key[t] = Null;
                key[3] = 0;   // joystick: none
                if (unused) key[2] = 0;
                bool same = true;
                for (int t = 0; t < 4; t++) if (key[t] != old[t]) same = false;
                if (same) continue;
                // orders: bound slots numbered 1..n, keeping their old relative order (new keyboard keys first)
                var bound = new List<int>();
                for (int t = 0; t < 4; t++) if (key[t] != Null && key[t] != 0) bound.Add(t);
                bound.Sort((x, y) => (key[x] == old[x] && ord[x] > 0 ? ord[x] : 0).CompareTo(key[y] == old[y] && ord[y] > 0 ? ord[y] : 0));
                for (int t = 0; t < 4; t++) set(t, a, key[t] == 0 && t >= 2 ? 0 : key[t], 0);
                for (int i = 0; i < bound.Count; i++) set(bound[i], a, key[bound[i]], i + 1);
                changed = true;
            }
            return changed;
        }
    }

    public static class ClassicSettings
    {
        // The C runtime's text mode: CR LF read as LF; LF written as CR LF
        static byte[] FromText(byte[] raw)
        {
            var o = new List<byte>(raw.Length);
            for (int i = 0; i < raw.Length; i++) { if (raw[i] == 0x0D && i + 1 < raw.Length && raw[i + 1] == 0x0A) continue; o.Add(raw[i]); }
            return o.ToArray();
        }

        static byte[] ToText(byte[] data)
        {
            var o = new List<byte>(data.Length + 8);
            foreach (var b in data) { if (b == 0x0A) o.Add(0x0D); o.Add(b); }
            return o.ToArray();
        }

        class Layout { public string File; public int Size, Head, Actions, Filler; public int Sfx, Music, Bright, Lod, Vsync, Limiter, Video, Trails; }

        // Offsets from the start of the filler
        static readonly Layout Iii = new Layout { File = "gta3.set", Size = 1649, Head = 0, Actions = 41, Filler = 51, Sfx = 62, Music = 63, Bright = 68, Lod = 69, Vsync = 75, Limiter = 76, Video = 77, Trails = 78 };
        static readonly Layout Vc = new Layout { File = "gta_vc.set", Size = 1748, Head = 4, Actions = 44, Filler = 50, Sfx = 58, Music = 59, Bright = 65, Trails = -1, Lod = 67, Vsync = -1, Limiter = 73, Video = 74 };
        const int Jump = 11, Sprint = 12, LShift = 1046, Space = 0x20, NoKey = 1056;

        // III and VC read gta3.ini from the game folder at start (both: CIniFile::LoadIniFile): line 1 the pedestrian
        // number multiplier, line 2 the car one, each 0.5..3.0; the most peds and cars at once is 25 and 12 (VC: cars
        // 12, interior peds 40) times those. City life sets them before every launch: normal 1 (the game's own), lively
        // 2, metropolis 3 (the most the game takes), on top of the traffic density x1.5/x2 our plugin sets.
        public static void Population(string gameDir, int cityLife)
        {
            string m = cityLife >= 2 ? "4.0" : cityLife == 1 ? "2.5" : "1.0";   // above 3.0 only with our plugin's higher clamp (Metropolis: 100 peds, 48 cars)
            string f = Path.Combine(gameDir, "gta3.ini");
            try
            {
                string people = cityLife >= 2 ? "2.0" : cityLife == 1 ? "1.5" : "1.0";   // fewer people than cars since v0.20 (owner, 2026-12-17)
                string want = people + "\r\n" + m + "\r\n";
                if (!File.Exists(f) || File.ReadAllText(f) != want) { File.WriteAllText(f, want); Log.Write("Set in gta3.ini: people x" + people + ", cars x" + m); }
            }
            catch (Exception e) { Log.Write("Couldn't write gta3.ini: " + e.Message); }
        }

        public static void Prepare(GameDef g, string userFolder, string gameDir)
        {
            var l = g.Key == "gta3" ? Iii : g.Key == "gtavc" ? Vc : null;
            if (l == null) return;
            string path = Path.Combine(userFolder, l.File);
            try
            {
                if (!File.Exists(path))
                {
                    Directory.CreateDirectory(userFolder);
                    using (var st = typeof(ClassicSettings).Assembly.GetManifestResourceStream("defaults." + l.File))
                    using (var m = new MemoryStream()) { st.CopyTo(m); File.WriteAllBytes(path, ToText(m.ToArray())); }
                    Settings.Current.SetDone(g.Key, new string[0]);   // a new file: the once-only defaults apply to it again
                    Log.Write(l.File + ": default settings written");
                }
                // The games write this file in text mode: every 0x0A byte is stored as 0x0D 0x0A
                var d = FromText(File.ReadAllBytes(path));
                int s = l.Head + 4 * l.Actions * 8;
                float lod = d.Length == l.Size ? BitConverter.ToSingle(d, s + l.Lod) : 0;
                if (d.Length != l.Size || Encoding.ASCII.GetString(d, s, 14) != "stuffmorestuff" || !(lod > 0.5f && lod < 4f))
                { Log.Write(l.File + ": unknown layout, not changed"); return; }

                var notes = new List<string>();
                Action<int, byte, string> put = (at, v, note) => { if (d[s + at] != v) { d[s + at] = v; notes.Add(note); } };
                put(l.Video, 0, "resolution: desktop");
                put(l.Limiter, 1, "frame limiter on");
// Trails (the PS2 colour filter) on only with Sharptrails, which draws it without the blur and frame blend;
                // the PC game's own Trails blends with the last frame (ghosting)
                bool sharp = Looks.HasSharptrails(gameDir);
                if (l.Trails >= 0) put(l.Trails, (byte)(sharp ? 1 : 0), sharp ? "trails on (Sharptrails: PS2 colour, no blur)" : "trails off");

                var done = Settings.Current.Done(g.Key, gameDir);
                if (l.Vsync >= 0) put(l.Vsync, 0, "frame sync off");   // vertical sync: only adds input delay (dxwrapper paces at 30)
                if (done.Add("mouse"))
                {
                    // mouse sensitivity floats after the filler (III: +52 horizontal, +56 vertical; VC: +52): 1/640 = 5 of 16 steps
                    foreach (int at in g.Key == "gta3" ? new[] { 52, 56 } : new[] { 52 })
                    {
                        float acc = BitConverter.ToSingle(d, s + at);
                        if (acc > 0.0001f && acc < 0.01f && acc != 1f / 640f) { Buffer.BlockCopy(BitConverter.GetBytes(1f / 640f), 0, d, s + at, 4); if (!notes.Contains("mouse 5/16 (once)")) notes.Add("mouse 5/16 (once)"); }
                    }
                }
                if (done.Add("volume")) { put(l.Sfx, 127, "sound effects 127 (once)"); put(l.Music, 127, "music 127 (once)"); }
                // Audio hardware: "Creative Labs EAX 3 (TM)" (index 3 in the game's provider list with DSOAL, owner's III,
                // v0.16.15), once per install and only with Better audio on (without DSOAL there is no EAX hardware)
                int prov = g.Key == "gta3" ? 66 : 63;
                if (BetterAudio.IsOn(gameDir) && done.Add("eax")) put(prov, 3, "audio hardware EAX 3 (once)");
                // brightness: the slider is 0..384 (24 per step, 16 steps); the file keeps one byte, read into the default 256,
                // so b here is 256 + b (128 showed full in VC, v0.16.42). Once per install (owner's picks; not locked since 2026-12-12): III 0 (= 256,
                // the game's default), Vice City 12/16 = 288 = 32 (at the default it's too dim, full is too bright)
                // VC keeps brightness in 2 bytes (256 + 24 per step): 288 = 12/16. Up to v0.16.68 only the low byte (32) was written
                // and VC's "Trails" offset (66) was really the high byte, set to 1 by Sharptrails: with Classic look off
                // the brightness came out as 32, nearly black. VC has no trails setting.
                // v0.19: the middle of the slider in all three (III's goes to 512 in steps of 32: 256; VC's to 384: 192); our plugin draws the
                // brightness itself and makes the middle look right (play.inl)
                done.Add("bright");   // up to v0.18
                if (done.Add("bright2"))
                {
                    if (g.Key == "gtavc") { put(l.Bright, 0xC0, "brightness 8/16 (once)"); put(l.Bright + 1, 0x00, "brightness 8/16 (once)"); }
                    else put(l.Bright, 0, "brightness 8/16 (once)");
                }
                if (done.Add("controls"))
                {
                    int Key(int type, int action) => BitConverter.ToInt32(d, l.Head + (type * l.Actions + action) * 8);
                    void Bind(int type, int action, int key) { Buffer.BlockCopy(BitConverter.GetBytes(key), 0, d, l.Head + (type * l.Actions + action) * 8, 4); Buffer.BlockCopy(BitConverter.GetBytes(1), 0, d, l.Head + (type * l.Actions + action) * 8 + 4, 4); }
                    if (Key(0, Sprint) != LShift && Key(1, Sprint) != LShift)
                    {
                        if (Key(0, Jump) == LShift) Bind(0, Jump, NoKey);
                        if (Key(1, Jump) == LShift) Bind(1, Jump, NoKey);
                        Bind(0, Sprint, LShift); notes.Add("sprint Left Shift (once)");
                    }
                    if (Key(0, Jump) != Space && Key(1, Jump) != Space)
                    {
                        if (Key(0, Sprint) == Space) Bind(0, Sprint, NoKey);
                        if (Key(1, Sprint) == Space) Bind(1, Sprint, NoKey);
                        Bind(1, Jump, Space); notes.Add("jump Space (once)");
                    }
                }
                if (done.Add("controls2"))
                {
                    int At(int t, int a) => l.Head + (t * l.Actions + a) * 8;
                    if (Controls.Apply(g.Key == "gta3" ? Controls.Iii : Controls.Vc, l.Actions,
                        (t, a) => BitConverter.ToInt32(d, At(t, a)), (t, a) => BitConverter.ToInt32(d, At(t, a) + 4),
                        (t, a, k, o) => { Buffer.BlockCopy(BitConverter.GetBytes(k), 0, d, At(t, a), 4); Buffer.BlockCopy(BitConverter.GetBytes(o), 0, d, At(t, a) + 4, 4); }))
                        notes.Add("controls: V changes the camera, arrows instead of the numpad, no spare duplicates (once)");
                }
                if (done.Add("controls3"))
                {
                    int At(int t, int a) => l.Head + (t * l.Actions + a) * 8;
                    if (Controls.ApplyOne(g.Key == "gta3" ? Controls.IiiOne : Controls.VcOne, l.Actions,
                        (t, a) => BitConverter.ToInt32(d, At(t, a)), (t, a) => BitConverter.ToInt32(d, At(t, a) + 4),
                        (t, a, k, o) => { Buffer.BlockCopy(BitConverter.GetBytes(k), 0, d, At(t, a), 4); Buffer.BlockCopy(BitConverter.GetBytes(o), 0, d, At(t, a) + 4, 4); }))
                        notes.Add("controls: one key per action (once)");
                }
                if (notes.Count > 0) File.WriteAllBytes(path, ToText(d));
                Settings.Current.SetDone(g.Key, done);
                if (notes.Count > 0) Log.Write("Set in " + l.File + ": " + string.Join(", ", notes));
            }
            catch (Exception e) { Log.Write(l.File + " not changed: " + e.Message); }
        }
    }

    // The games' own files in Documents: saved games and the settings file.
    // User Tracks and the photo Gallery are the player's own media and are never touched.
    public static class UserFiles
    {
        public static string Folder(GameDef g)
        {
            return Path.Combine(Root, Name(g));
        }

        // Saves and settings live in the launcher's folder too (owner, 2026-12-17: nothing spread over the system): "Saves" next to
        // the games. Our plugin gives the games that folder instead of Documents (CTE_SAVES).
        public static string Root { get { return Path.Combine(Settings.Current.InstallRoot, "Saves"); } }
        static string Name(GameDef g) { return g.Key == "gta3" ? "GTA3 User Files" : g.Key == "gtavc" ? "GTA Vice City User Files" : "GTA San Andreas User Files"; }

        // Once: what the game had in Documents is copied over (the originals stay: another copy of the game may use them)
        public static void Import(GameDef g)
        {
            string to = Folder(g), from = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), Name(g));
            if (Directory.Exists(to)) return;
            string tmp = to + ".tmp";
            try
            {
                Io.DeleteFolder(tmp);
                Directory.CreateDirectory(tmp);
                if (Directory.Exists(from))
                    foreach (var f in Directory.GetFiles(from, "*", SearchOption.AllDirectories))
                    {
                        string dest = Path.Combine(tmp, f.Substring(from.Length).TrimStart('\\'));
                        Directory.CreateDirectory(Path.GetDirectoryName(dest));
                        File.Copy(f, dest);
                    }
                Directory.Move(tmp, to);
            }
            catch (Exception e)
            {
                try { Io.DeleteFolder(tmp); } catch { }
                throw new IOException("Couldn't copy your " + g.Name + " saves from " + from + ": " + e.Message, e);
            }
        }

        // A save the game crashed on while loading it: quick load leaves it alone until it is written again (owner's Vice City crashed on
        // every start, 2026-12-17: each one loaded the same broken autosave). A new launcher version tries it again (v0.22's SA crash
        // wasn't the save's fault).
        private static string Mark(string file) { return Path.GetFileName(file) + " " + File.GetLastWriteTimeUtc(file).Ticks + " " + App.Version; }
        public static void Blame(GameDef g, int slot)
        {
            var f = Find(g, true, false).FirstOrDefault(x => Regex.IsMatch(x, "sf" + slot + @"\.b$", RegexOptions.IgnoreCase));
            if (f == null) return;
            Settings.Current.Set(g.Key + ".badsave", Mark(f));
            Settings.Current.Save();
        }

        // The slot (1..8) of the newest save, 0 when there is none
        public static int NewestSaveSlot(GameDef g)
        {
            try
            {
                var best = Find(g, true, false).Select(f => new { f, m = Regex.Match(Path.GetFileName(f), @"sf(\d)\.b$", RegexOptions.IgnoreCase) })
                    .Where(x => x.m.Success && Mark(x.f) != Settings.Current.Get(g.Key + ".badsave") && x.m.Groups[1].Value != "0" && x.m.Groups[1].Value != "9" && new FileInfo(x.f).Length > 1000)
                    .OrderByDescending(x => File.GetLastWriteTimeUtc(x.f)).FirstOrDefault();
                return best == null ? 0 : int.Parse(best.m.Groups[1].Value);
            }
            catch { return 0; }
        }

        // The autosave is slot 1 (owner, 2026-12-14), in all three: a save of the player's in slot 1 moves to the highest free slot
        // before the launch (nothing lost, only its number changes); the plugin then autosaves into slot 1. A save is ours
        // when its name is "Autosave": III/VC in the header after the 4-byte block size, UTF-16; SA after "BLOCK" and a 4-byte
        // version, 8-bit (since v0.19).
        public static void FreeSlotOne(GameDef g)
        {
            try
            {
                string dir = Folder(g), prefix = g.Key == "gta3" ? "GTA3sf" : g.Key == "gtavc" ? "GTAVCsf" : "GTASAsf";
                string one = Path.Combine(dir, prefix + "1.b");
                if (!File.Exists(one)) return;
                var head = new byte[52];
                using (var f = File.OpenRead(one)) if (f.Read(head, 0, head.Length) < head.Length) return;
                string name = Encoding.Unicode.GetString(head, 4, 48).Split('\0')[0];
                if (g.Key == "gtasa")
                {
                    if (Encoding.ASCII.GetString(head, 0, 5) != "BLOCK") return;   // not a layout we know: left alone
                    name = Encoding.ASCII.GetString(head, 9, 40).Split('\0')[0];   // after "BLOCK" and the version
                }
                if (name == "Autosave") return;
                for (int n = 8; n >= 2; n--)
                {
                    string to = Path.Combine(dir, prefix + n + ".b");
                    if (File.Exists(to)) continue;
                    File.Move(one, to);
                    Log.Write(g.Name + ": your save in slot 1 moved to slot " + n + " (slot 1 is the autosave's)");
                    return;
                }
            }
            catch (Exception e) { Log.Write(g.Name + ": couldn't free slot 1 for the autosave: " + e.Message); }
        }

        public static bool IsSave(string file) { return Regex.IsMatch(Path.GetFileName(file), @"^GTA(3|VC|SA)sf\d+\.b$", RegexOptions.IgnoreCase); }

        private static string SettingsName(GameDef g) { return g.Key == "gta3" ? "gta3.set" : g.Key == "gtavc" ? "gta_vc.set" : "gta_sa.set"; }

        public static List<string> Find(GameDef g, bool saves, bool settingsFile)
        {
            var list = new List<string>();
            string dir = Folder(g);
            if (!Directory.Exists(dir)) return list;
            foreach (var f in Directory.GetFiles(dir))
            {
                if (saves && IsSave(f)) list.Add(f);
                else if (settingsFile && string.Equals(Path.GetFileName(f), SettingsName(g), StringComparison.OrdinalIgnoreCase)) list.Add(f);
            }
            return list;
        }

        public static void Delete(IEnumerable<string> files)
        {
            foreach (var f in files)
            {
                File.Delete(f);
                if (Regex.IsMatch(f, @"sf1\.b$", RegexOptions.IgnoreCase)) File.Delete(Path.Combine(Path.GetDirectoryName(f), "autosave.cte"));   // the autosave's car and radio (plugin, state.inl)
            }
        }
    }

    // Windows' default sound output (Core Audio), or null when there is none
    public static class AudioOut
    {
        public class Device { public string Name; public int SampleRate; public bool Headphones; }

        [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")]
        private class MMDeviceEnumerator { }

        [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"),
         System.Runtime.InteropServices.InterfaceType(System.Runtime.InteropServices.ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDeviceEnumerator
        {
            [System.Runtime.InteropServices.PreserveSig] int EnumAudioEndpoints(int dataFlow, int stateMask, out IntPtr devices);
            [System.Runtime.InteropServices.PreserveSig] int GetDefaultAudioEndpoint(int dataFlow, int role, out IMMDevice device);
        }

        [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("D666063F-1587-4E43-81F1-B948E807363F"),
         System.Runtime.InteropServices.InterfaceType(System.Runtime.InteropServices.ComInterfaceType.InterfaceIsIUnknown)]
        private interface IMMDevice
        {
            [System.Runtime.InteropServices.PreserveSig] int Activate(ref Guid iid, int clsCtx, IntPtr activationParams,
                [System.Runtime.InteropServices.MarshalAs(System.Runtime.InteropServices.UnmanagedType.IUnknown)] out object iface);
            [System.Runtime.InteropServices.PreserveSig] int OpenPropertyStore(int access, out IPropertyStore store);
        }

        [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"),
         System.Runtime.InteropServices.InterfaceType(System.Runtime.InteropServices.ComInterfaceType.InterfaceIsIUnknown)]
        private interface IPropertyStore
        {
            [System.Runtime.InteropServices.PreserveSig] int GetCount(out int count);
            [System.Runtime.InteropServices.PreserveSig] int GetAt(int index, out PropertyKey key);
            [System.Runtime.InteropServices.PreserveSig] int GetValue(ref PropertyKey key, out PropVariant value);
        }

        [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
        private struct PropertyKey { public Guid fmtid; public int pid; }

        [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Explicit)]
        private struct PropVariant
        {
            [System.Runtime.InteropServices.FieldOffset(0)] public short vt;
            [System.Runtime.InteropServices.FieldOffset(8)] public IntPtr pointer;
            [System.Runtime.InteropServices.FieldOffset(8)] public long padding;   // PROPVARIANT is 16 bytes on x86, 24 on x64
            [System.Runtime.InteropServices.FieldOffset(16)] public IntPtr padding2;
        }

        [System.Runtime.InteropServices.ComImport, System.Runtime.InteropServices.Guid("1CB9AD4C-DBFA-4c32-B178-C2F568A703B2"),
         System.Runtime.InteropServices.InterfaceType(System.Runtime.InteropServices.ComInterfaceType.InterfaceIsIUnknown)]
        private interface IAudioClient
        {
            [System.Runtime.InteropServices.PreserveSig] int Initialize(int shareMode, int flags, long bufferDuration, long periodicity, IntPtr format, IntPtr sessionGuid);
            [System.Runtime.InteropServices.PreserveSig] int GetBufferSize(out uint frames);
            [System.Runtime.InteropServices.PreserveSig] int GetStreamLatency(out long latency);
            [System.Runtime.InteropServices.PreserveSig] int GetCurrentPadding(out uint frames);
            [System.Runtime.InteropServices.PreserveSig] int IsFormatSupported(int shareMode, IntPtr format, out IntPtr closest);
            [System.Runtime.InteropServices.PreserveSig] int GetMixFormat(out IntPtr format);
        }

        public static string LastResult = "";

        public static Device Default()
        {
            try
            {
                var en = (IMMDeviceEnumerator)new MMDeviceEnumerator();
                IMMDevice dev;
                int hr = en.GetDefaultAudioEndpoint(0 /* render */, 0 /* console */, out dev);
                if (hr != 0 || dev == null)
                {
                    // also try the multimedia role before giving up
                    hr = en.GetDefaultAudioEndpoint(0, 1 /* multimedia */, out dev);
                    LastResult = "0x" + hr.ToString("X8");
                    if (hr != 0 || dev == null) return null;
                }
                var d = new Device { Name = "your sound device", SampleRate = 0 };

                // Friendly name (PKEY_Device_FriendlyName)
                try
                {
                    IPropertyStore store;
                    if (dev.OpenPropertyStore(0, out store) == 0)
                    {
                        var key = new PropertyKey { fmtid = new Guid("a45c254e-df1c-4efd-8020-67d146a850e0"), pid = 14 };
                        PropVariant v;
                        if (store.GetValue(ref key, out v) == 0 && v.vt == 31 /* VT_LPWSTR */ && v.pointer != IntPtr.Zero)
                        {
                            d.Name = System.Runtime.InteropServices.Marshal.PtrToStringUni(v.pointer);
                            System.Runtime.InteropServices.Marshal.FreeCoTaskMem(v.pointer);
                        }
                        // PKEY_AudioEndpoint_FormFactor: 3 = headphones, 5 = headset
                        var ff = new PropertyKey { fmtid = new Guid("1da5d803-d492-4edd-8c23-e0c0ffee7f0e"), pid = 0 };
                        PropVariant f;
                        if (store.GetValue(ref ff, out f) == 0 && f.vt == 19 /* VT_UI4 */)
                        {
                            int form = (int)(f.padding & 0xFFFFFFFF);
                            d.Headphones = form == 3 || form == 5;
                        }
                    }
                }
                catch { }

                // Shared-mode format
                var iid = typeof(IAudioClient).GUID;
                object o;
                if (dev.Activate(ref iid, 23 /* CLSCTX_ALL */, IntPtr.Zero, out o) == 0)
                {
                    IntPtr fmt;
                    if (((IAudioClient)o).GetMixFormat(out fmt) == 0 && fmt != IntPtr.Zero)
                    {
                        d.SampleRate = System.Runtime.InteropServices.Marshal.ReadInt32(fmt, 4);   // WAVEFORMATEX.nSamplesPerSec
                        System.Runtime.InteropServices.Marshal.FreeCoTaskMem(fmt);
                    }
                }
                return d;
            }
            catch (Exception e)
            {
                Log.Write("Couldn't read the sound output: " + e.Message);
                return new Device { Name = "your sound device" };   // unknown: don't block the game
            }
        }
    }

    // Edits one key in an .ini file, keeping its comments, layout and line endings
    public static class Ini
    {
        public static bool Set(string path, string section, string key, string value)
        {
            string text = File.ReadAllText(path);
            string nl = text.Contains("\r\n") ? "\r\n" : "\n";
            var lines = text.Replace("\r\n", "\n").Split('\n').ToList();
            bool inSection = false;
            int sectionEnd = -1;
            for (int i = 0; i < lines.Count; i++)
            {
                string t = lines[i].Trim();
                if (t.StartsWith("[") && t.EndsWith("]"))
                {
                    if (inSection) { sectionEnd = i; break; }
                    inSection = string.Equals(t.Substring(1, t.Length - 2).Trim(), section, StringComparison.OrdinalIgnoreCase);
                    continue;
                }
                if (!inSection || t.StartsWith(";")) continue;
                int eq = lines[i].IndexOf('=');
                if (eq <= 0 || !string.Equals(lines[i].Substring(0, eq).Trim(), key, StringComparison.OrdinalIgnoreCase)) continue;
                string rest = lines[i].Substring(eq + 1);
                int semi = rest.IndexOf(';');
                string oldValue = (semi >= 0 ? rest.Substring(0, semi) : rest).Trim();
                if (oldValue == value) return false;
                string lead = rest.Substring(0, rest.Length - rest.TrimStart().Length);
                string comment = semi >= 0 ? rest.Substring(semi) : "";
                string pad = semi >= 0 ? new string(' ', Math.Max(1, semi - lead.Length - value.Length)) : "";
                lines[i] = lines[i].Substring(0, eq + 1) + lead + value + (semi >= 0 ? pad + comment : "");
                File.WriteAllText(path, string.Join(nl, lines));
                return true;
            }
            if (!inSection && sectionEnd < 0) return false;   // section missing: leave the file alone
            lines.Insert(sectionEnd >= 0 ? sectionEnd : lines.Count, key + " = " + value);
            File.WriteAllText(path, string.Join(nl, lines));
            return true;
        }
    }

    public static class Updater
    {
        private const string VersionUrl = "https://raw.githubusercontent.com/cosminflrn/classic-trilogy-enhanced/main/version.txt";
        private const string ExeUrl = "https://github.com/cosminflrn/classic-trilogy-enhanced/releases/latest/download/ClassicTrilogyEnhanced.exe";

        // A WebClient that gives up after 15 s without an answer (the default waits up to 100 s, then 5 min between reads)
        sealed class QuickClient : WebClient
        {
            protected override WebRequest GetWebRequest(Uri address)
            {
                var r = base.GetWebRequest(address);
                r.Timeout = 15000;
                var h = r as HttpWebRequest;
                if (h != null) h.ReadWriteTimeout = 15000;
                return r;
            }
        }

        private static WebClient Client()
        {
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            var c = new QuickClient();
            c.Headers[HttpRequestHeader.UserAgent] = "ClassicTrilogyEnhanced/" + App.Version;
            return c;
        }

        public static void CleanupOld()
        {
            try { string old = App.ExePath + ".old"; if (File.Exists(old)) { File.SetAttributes(old, FileAttributes.Normal); File.Delete(old); } } catch { }
            try { string tmp = App.ExePath + ".new"; if (File.Exists(tmp)) File.Delete(tmp); } catch { }
            try { string old = Path.Combine(App.Dir, "ClassicTrilogyEnhanced.exe.old"); if (File.Exists(old)) File.Delete(old); } catch { }   // from before the name had spaces
        }

        private const string LatestReleaseApi = "https://api.github.com/repos/cosminflrn/classic-trilogy-enhanced/releases/latest";

        // The published release's version (GitHub's API answers instantly, unlike the cached raw file)
        public static Version Remote()
        {
            Version parsed;
            try
            {
                using (var c = Client())
                {
                    c.Headers[HttpRequestHeader.Accept] = "application/vnd.github+json";
                    c.Headers[HttpRequestHeader.CacheControl] = "no-cache";
                    var m = Regex.Match(c.DownloadString(LatestReleaseApi), "\"tag_name\"\\s*:\\s*\"v?([0-9.]+)\"");
                    if (m.Success && Version.TryParse(m.Groups[1].Value, out parsed)) return parsed;
                }
            }
            catch { }   // then the version file
            try
            {
                using (var c = Client())
                {
                    c.Headers[HttpRequestHeader.CacheControl] = "no-cache";
                    string v = c.DownloadString(VersionUrl + "?t=" + DateTime.UtcNow.Ticks).Trim();
                    if (Version.TryParse(v, out parsed)) return parsed;
                }
            }
            catch (Exception e) { Log.Write("No update check: " + e.Message); }
            return null;
        }

        // Downloads the new exe and swaps it in. Returns true if the launcher should restart.
        // Downloads with short timeouts (a dropped Wi-Fi connection used to stall one attempt for up to 5 minutes, with the
        // launcher showing only "Updating to ..."), reports the percentage, and stops when cancelled (the Cancel update button)
        static bool Download(string url, string path, Action<int> progress, CancellationToken ct)
        {
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            var req = (HttpWebRequest)WebRequest.Create(url);
            req.UserAgent = "ClassicTrilogyEnhanced/" + App.Version;
            req.Timeout = 15000;            // connecting and the first answer
            req.ReadWriteTimeout = 15000;   // no data for 15 s: give up this attempt
            req.AllowAutoRedirect = true;
            using (ct.Register(() => { try { req.Abort(); } catch { } }))
            using (var resp = (HttpWebResponse)req.GetResponse())
            using (var src = resp.GetResponseStream())
            using (var dst = File.Create(path))
            {
                long total = resp.ContentLength, done = 0;
                var buf = new byte[65536];
                int n, last = -1;
                while ((n = src.Read(buf, 0, buf.Length)) > 0)
                {
                    ct.ThrowIfCancellationRequested();
                    dst.Write(buf, 0, n);
                    done += n;
                    if (total > 0 && progress != null) { int pct = (int)(done * 100 / total); if (pct != last) { last = pct; progress(pct); } }
                }
                return total <= 0 || done == total;
            }
        }

        public static bool Apply(Version remote) { return Apply(remote, null, CancellationToken.None); }

        public static bool Apply(Version remote, Action<int> progress, CancellationToken ct)
        {
            string exe = App.ExePath;
            string tmp = exe + ".new";   // next to the launcher; nothing elsewhere
            try
            {
                // The exact version's own link first ("latest" can serve the previous file for a while)
                string tagged = "https://github.com/cosminflrn/classic-trilogy-enhanced/releases/download/v" + remote + "/ClassicTrilogyEnhanced.exe";
                Version got = null;
                var started = DateTime.Now;
                for (int attempt = 0; attempt < 6; attempt++)
                {
                    if (ct.IsCancellationRequested) break;
                    // after 3 minutes in all: keep the version we have, try again next start
                    if ((DateTime.Now - started).TotalMinutes > 3) { Log.Write("Update taking too long, trying again next start"); break; }
                    if (attempt > 0 && ct.WaitHandle.WaitOne(3000)) break;
                    try { if (!Download(attempt % 2 == 0 ? tagged : ExeUrl, tmp, progress, ct)) { Log.Write("Download attempt " + (attempt + 1) + " was cut short"); continue; } }
                    catch (Exception e) when (e is WebException || e is IOException || e is OperationCanceledException)
                    {
                        if (ct.IsCancellationRequested) break;
                        Log.Write("Download attempt " + (attempt + 1) + " failed: " + e.Message);
                        continue;
                    }
                    var info = FileVersionInfo.GetVersionInfo(tmp);
                    if (!Version.TryParse(info.FileVersion ?? "", out got)) throw new InvalidDataException("The download is not the launcher.");
                    got = new Version(got.Major, got.Minor, Math.Max(0, got.Build));
                    if (got > App.Version) break;
                    Log.Write("Download was still " + got + ", retrying");
                    got = null;
                }
                if (got == null || ct.IsCancellationRequested)
                {
                    if (ct.IsCancellationRequested) Log.Write("Update to " + remote + " cancelled");
                    try { if (File.Exists(tmp)) File.Delete(tmp); } catch { }
                    return false;
                }
                // The running exe can only be renamed, not deleted: cte.exe.old next to it, deleted at the next start
                string old = exe + ".old";
                if (File.Exists(old)) { File.SetAttributes(old, FileAttributes.Normal); File.Delete(old); }
                File.Move(exe, old);
                File.Move(tmp, exe);
                Log.Write("Updated from " + App.Version + " to " + got);
                return true;
            }
            catch (Exception e)
            {
                Log.Write("Update failed: " + e.Message);
                try { if (File.Exists(tmp)) File.Delete(tmp); } catch { }
                return false;
            }
        }
    }
}
