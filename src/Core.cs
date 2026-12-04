// Classic Trilogy Enhanced - launcher logic: settings, log, discs, install, play, update.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Management;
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
        public static readonly string DataDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ClassicTrilogyEnhanced");
        public static readonly string LogPath = Path.Combine(DataDir, "launcher.log");
        public static readonly string DiscCache = Path.Combine(DataDir, "discs");

        public static Version Version
        {
            get
            {
                var v = Assembly.GetExecutingAssembly().GetName().Version;
                return new Version(v.Major, v.Minor, Math.Max(0, v.Build));
            }
        }

        public static string ExePath { get { return Assembly.GetExecutingAssembly().Location; } }
    }

    public static class Log
    {
        private static readonly object Gate = new object();

        // launcher.log holds this session only; the one before is kept as launcher.prev.log
        public static void StartSession()
        {
            try
            {
                Directory.CreateDirectory(App.DataDir);
                if (File.Exists(App.LogPath)) File.Copy(App.LogPath, Path.Combine(App.DataDir, "launcher.prev.log"), true);
                File.WriteAllText(App.LogPath, "");
                Write(App.Name + " " + App.Version + " started");
            }
            catch { }
        }

        public static void Write(string message)
        {
            try
            {
                Directory.CreateDirectory(App.DataDir);
                lock (Gate)
                    File.AppendAllText(App.LogPath, DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss") + "  " + message + Environment.NewLine, Encoding.UTF8);
            }
            catch { }
        }
    }

    // Simple key=value settings file.
    public class Settings
    {
        private static readonly string IniPath = Path.Combine(App.DataDir, "settings.ini");
        private static readonly string OldJsonPath = Path.Combine(App.DataDir, "settings.json");

        public string DiscFolder = "";
        public string InstallRoot = Path.Combine(Path.GetPathRoot(Environment.SystemDirectory) ?? "C:\\", "Games", "Classic Trilogy Enhanced");
        public bool InstallRootChosen;
        public bool SafeDiscShimInstalled;
        public bool MountOnPlay;
        public int CityLife = 2;   // all three: 0 normal, 1 busy, 2 packed (default packed since v0.16.36: owner wants the city full)

        public static Settings Load()
        {
            var s = new Settings();
            try
            {
                if (File.Exists(IniPath))
                {
                    foreach (var line in File.ReadAllLines(IniPath))
                    {
                        int eq = line.IndexOf('=');
                        if (eq <= 0) continue;
                        string k = line.Substring(0, eq).Trim(), v = line.Substring(eq + 1).Trim();
                        if (k == "discFolder") s.DiscFolder = v;
                        else if (k == "installRoot" && v.Length > 0) s.InstallRoot = v;
                        else if (k == "installRootChosen") s.InstallRootChosen = v == "1";
                        else if (k == "safeDiscShim") s.SafeDiscShimInstalled = v == "1";
                        else if (k == "mountOnPlay") s.MountOnPlay = v == "1";
                        else if (k == "cityLife2") { int n; if (int.TryParse(v, out n)) s.CityLife = Math.Max(0, Math.Min(2, n)); }   // "cityLife" (before v0.16.36, default normal) is not read: everyone starts packed once
                    }
                }
                else if (File.Exists(OldJsonPath))
                {
                    // Settings from the earlier PowerShell launcher
                    string json = File.ReadAllText(OldJsonPath);
                    s.DiscFolder = JsonString(json, "discFolder") ?? s.DiscFolder;
                    s.InstallRoot = JsonString(json, "installRoot") ?? s.InstallRoot;
                    s.InstallRootChosen = Regex.IsMatch(json, "\"installRootChosen\"\\s*:\\s*true");
                    s.Save();
                }
            }
            catch (Exception e) { Log.Write("Settings unreadable, using defaults: " + e.Message); }
            return s;
        }

        private static string JsonString(string json, string key)
        {
            var m = Regex.Match(json, "\"" + key + "\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"");
            return m.Success ? Regex.Unescape(m.Groups[1].Value) : null;
        }

        public void Save()
        {
            Directory.CreateDirectory(App.DataDir);
            File.WriteAllLines(IniPath, new[]
            {
                "discFolder=" + DiscFolder,
                "installRoot=" + InstallRoot,
                "installRootChosen=" + (InstallRootChosen ? "1" : "0"),
                "safeDiscShim=" + (SafeDiscShimInstalled ? "1" : "0"),
                "mountOnPlay=" + (MountOnPlay ? "1" : "0"),
                "cityLife2=" + CityLife,
            });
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

        public IsoFs Open()
        {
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
            var tracks = new List<Dictionary<string, object>>();
            string file = null;
            Dictionary<string, object> cur = null;
            foreach (var raw in File.ReadAllLines(cuePath))
            {
                string t = raw.Trim();
                Match m;
                if ((m = Regex.Match(t, "^FILE\\s+\"(.+)\"\\s+\\S+$")).Success || (m = Regex.Match(t, "^FILE\\s+(\\S+)\\s+\\S+$")).Success)
                    file = System.IO.Path.Combine(dir, m.Groups[1].Value);
                else if ((m = Regex.Match(t, "^TRACK\\s+(\\d+)\\s+(\\S+)")).Success)
                {
                    cur = new Dictionary<string, object> { { "n", int.Parse(m.Groups[1].Value) }, { "mode", m.Groups[2].Value.ToUpperInvariant() }, { "file", file } };
                    tracks.Add(cur);
                }
                else if (cur != null && (m = Regex.Match(t, "^INDEX\\s+(\\d+)\\s+(\\d+:\\d+:\\d+)")).Success)
                    cur["i" + int.Parse(m.Groups[1].Value)] = Msf(m.Groups[2].Value);
            }
            var data = tracks.FirstOrDefault(x => ((string)x["mode"]).StartsWith("MODE"));
            if (data == null || data["file"] == null || !File.Exists((string)data["file"])) return null;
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
                if (ext != ".iso" && ext != ".cue") continue;
                var d = new Disc { Name = System.IO.Path.GetFileName(f), Path = f, Kind = ext.TrimStart('.') };
                if (d.Kind == "cue")
                {
                    try { d.Track = ReadCue(f); } catch (Exception e) { Log.Write("Bad cue " + d.Name + ": " + e.Message); }
                    if (d.Track == null) { Log.Write("Skipping " + d.Name + ": no readable data track"); continue; }
                }
                Identify(d);
                Log.Write(string.Format("Disc: {0} -> {1} / {2} (label {3})", d.Name, d.Game, d.Role, d.Label));
                found.Add(d);
            }
            return found;
        }

        private static void Identify(Disc d)
        {
            try
            {
                using (var fs = d.Open())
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
            catch (Exception e) { Log.Write("Could not read " + d.Name + ": " + e.Message); }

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

        // A mountable .iso for a disc (converts .bin/.cue once, kept for playing).
        public static string MountableIso(Disc d, Action<string> status)
        {
            if (d.Kind == "iso") return d.Path;
            Directory.CreateDirectory(App.DiscCache);
            string iso = System.IO.Path.Combine(App.DiscCache, System.IO.Path.GetFileNameWithoutExtension(d.Name) + ".iso");
            if (!File.Exists(iso))
            {
                status("Preparing " + d.Name + " for playing (one time only)...");
                string tmp = iso + ".part";
                BinImage.ToIso(d.Track.Bin, tmp, d.Track.Start, d.Track.Count, d.Track.SectorSize, d.Track.Offset);
                File.Move(tmp, iso);
                Log.Write("Converted " + d.Name + " to " + iso);
            }
            return iso;
        }
    }

    // ------------------------------------------------------------------
    // Mounting disc images (Windows storage API, same as Mount-DiskImage)
    // ------------------------------------------------------------------

    public static class Mounter
    {
        private static ManagementObject Image(string iso)
        {
            var scope = new ManagementScope(@"\\.\root\Microsoft\Windows\Storage");
            var path = new ManagementPath("MSFT_DiskImage.ImagePath=\"" + iso.Replace("\\", "\\\\") + "\",StorageType=1");
            return new ManagementObject(scope, path, null);
        }

        public static bool IsMounted(string iso)
        {
            try { var o = Image(iso); o.Get(); return (bool)o["Attached"]; }
            catch { return false; }
        }

        public static void Mount(string iso)
        {
            try
            {
                var o = Image(iso);
                var p = o.GetMethodParameters("Mount");
                p["Access"] = (ushort)3; // read-only
                p["NoDriveLetter"] = false;
                var r = o.InvokeMethod("Mount", p, null);
                uint rc = Convert.ToUInt32(r["ReturnValue"]);
                if (rc != 0) throw new IOException("Windows refused to mount it (code " + rc + ").");
            }
            catch (Exception e)
            {
                Log.Write("Storage API mount failed (" + e.Message + "), trying PowerShell");
                RunPowerShell("Mount-DiskImage -ImagePath '" + iso.Replace("'", "''") + "' -Access ReadOnly -StorageType ISO | Out-Null");
            }
            for (int i = 0; i < 20 && !IsMounted(iso); i++) Thread.Sleep(250);
            Thread.Sleep(500); // let the drive letter appear
        }

        public static void Dismount(string iso)
        {
            try
            {
                var r = Image(iso).InvokeMethod("Dismount", null, null);
                uint rc = r != null ? Convert.ToUInt32(r["ReturnValue"]) : 0;
                if (rc != 0) throw new IOException("code " + rc);
            }
            catch (Exception e)
            {
                Log.Write("Storage API dismount failed (" + e.Message + "), trying PowerShell");
                try { RunPowerShell("Dismount-DiskImage -ImagePath '" + iso.Replace("'", "''") + "' | Out-Null"); } catch { }
            }
        }

        private static void RunPowerShell(string command)
        {
            var psi = new ProcessStartInfo("powershell.exe", "-NoProfile -NonInteractive -Command \"" + command.Replace("\"", "\\\"") + "\"")
            {
                CreateNoWindow = true,
                UseShellExecute = false,
                RedirectStandardError = true,
            };
            using (var p = Process.Start(psi))
            {
                string err = p.StandardError.ReadToEnd();
                p.WaitForExit();
                if (p.ExitCode != 0) throw new IOException(err.Trim());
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

        public Installer(Settings settings, List<Disc> discs, Action<string, int> report)
        {
            this.settings = settings; this.discs = discs; this.report = report;
        }

        public static string InstallDir(Settings s, GameDef g) { return Path.Combine(s.InstallRoot, g.Folder); }
        public static bool IsInstalled(Settings s, GameDef g) { return File.Exists(Path.Combine(InstallDir(s, g), "cte-install.json")); }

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
            string dir = Path.GetFullPath(InstallDir(s, g));
            string root = Path.GetFullPath(s.InstallRoot).TrimEnd('\\') + "\\";
            if (!dir.StartsWith(root, StringComparison.OrdinalIgnoreCase) || !File.Exists(Path.Combine(dir, "cte-install.json")))
                throw new InvalidOperationException("That folder wasn't created by the launcher, so it was left alone.");
            Log.Write("Uninstalling " + g.Name + " from " + dir);
            // Remove the marker first, so a half-finished uninstall shows as not installed
            File.Delete(Path.Combine(dir, "cte-install.json"));
            foreach (var f in Directory.GetFiles(dir, "*", SearchOption.AllDirectories)) File.SetAttributes(f, FileAttributes.Normal);
            Directory.Delete(dir, true);
            Log.Write(g.Name + " uninstalled");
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
                written.Add(dest.ToLowerInvariant());
                outsideDone.Add(w);
                Log.Write("Copied from the disc: " + key);
                // A SafeDisc loader needs its .icd next to it
                if (string.Equals(w.Name, g.Exe, StringComparison.OrdinalIgnoreCase))
                {
                    string stem = Path.GetFileNameWithoutExtension(w.Name);
                    foreach (var sib in fs.Files.Keys.Where(k => k.IndexOf('/') < 0 && k.EndsWith(".icd", StringComparison.OrdinalIgnoreCase)
                                                                 && Path.GetFileNameWithoutExtension(k).Equals(stem, StringComparison.OrdinalIgnoreCase)).ToList())
                    {
                        string sdest = Path.Combine(Path.GetDirectoryName(dest), sib);
                        if (!File.Exists(sdest)) { fs.CopyTo(sib, sdest); Log.Write("Copied from the disc: " + sib); }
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
            if (installDisc == null || installDisc.Header == null) throw new InvalidOperationException("No " + g.Name + " install disc found in your disc folder.");

            Directory.CreateDirectory(settings.InstallRoot);
            var drive = new DriveInfo(Path.GetPathRoot(Path.GetFullPath(settings.InstallRoot)));
            if (drive.AvailableFreeSpace < (6L << 30))
                throw new IOException(string.Format("Not enough free space on {0} ({1:0.0} GB free, about 6 GB needed).", drive.Name, drive.AvailableFreeSpace / (double)(1L << 30)));

            if (IsRunning(settings, g)) throw new InvalidOperationException(g.Name + " is still running. Close it first (or end " + g.Exe + " in Task Manager), then try again.");
            Log.Write("Installing " + g.Name + " to " + target);
            // A folder left by an earlier failed attempt is ours to clear
            if (Directory.Exists(target) && !IsInstalled(settings, g))
            {
                Log.Write("Clearing unfinished install in " + target);
                Directory.Delete(target, true);
            }
            Directory.CreateDirectory(target);
            var written = new HashSet<string>();
            var outsideWanted = new List<OutsideFile>();
            string exeRoot = "";

            using (var fs = installDisc.Open())
            {
                var cab = IsCab.FromImage(fs, installDisc.Header);
                var all = cab.ListFiles();
                Log.Write(string.Format("{0}: InstallShield v{1}, {2} files, groups: {3}", installDisc.Name, cab.MajorVersion, all.Count,
                    string.Join(", ", all.Select(f => f.Group).Distinct())));

                // Only the game's own files: skip InstallShield's engine/support files and DirectX
                var files = all.Where(f => string.Equals(f.Name, g.Exe, StringComparison.OrdinalIgnoreCase)
                    || !Regex.IsMatch(f.Group ?? "", "^<(Engine|Support)>|directx|redist", RegexOptions.IgnoreCase)).ToList();
                foreach (var grp in all.Except(files).GroupBy(f => f.Group))
                    Log.Write(string.Format("Skipped {0} installer files from group '{1}'", grp.Count(), grp.Key));

                // The game's root is wherever its .exe lives in the installer
                var exeEntry = files.FirstOrDefault(f => string.Equals(f.Name, g.Exe, StringComparison.OrdinalIgnoreCase));
                string root = exeEntry != null ? CleanCabDir(exeEntry.Directory) : "";
                if (exeEntry != null) Log.Write(string.Format("{0} found in installer folder '{1}' (group '{2}')", g.Exe, exeEntry.Directory, exeEntry.Group));
                else Log.Write(g.Exe + " not in the installer's game groups. Folders: " + string.Join(" | ", files.Select(f => f.Directory).Distinct().Take(30)));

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
                        Log.Write("Skipped duplicate " + rel + "\\" + f.Name + " from group '" + f.Group + "'");
                        continue;
                    }
                    report(string.Format("{0}: unpacking {1} ({2} MB)...", g.Name, f.Name, f.Size >> 20), (int)(100L * done / Math.Max(1, files.Count)));
                    cab.ExtractTo(f.Index, dest);
                }
                int loose = CopyLooseFolders(fs, target, written);
                Log.Write(installDisc.Name + ": unpacked " + files.Count + " game files (skipped " + (all.Count - files.Count) + " installer files), copied " + loose + " loose files");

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
                    int n = CopyLooseFolders(fs, target, written);
                    Log.Write(playDisc.Name + ": copied " + n + " files");
                    CopyOutside(fs, outsideWanted, target, exeRoot, g, written);
                }
            }
            var stillMissing = outsideWanted.Where(w => !outsideDone.Contains(w) && !File.Exists(OutsideDest(w, target, exeRoot))).Select(w => w.Name).ToList();
            if (stillMissing.Count > 0)
                Log.Write(stillMissing.Count + " files the installer expects from a disc weren't found: " + string.Join(", ", stillMissing.Take(15)) + (stillMissing.Count > 15 ? ", ..." : ""));

            string exe = Path.Combine(target, g.Exe);
            if (!File.Exists(exe))
            {
                var stray = Directory.GetFiles(target, g.Exe, SearchOption.AllDirectories).FirstOrDefault();
                Log.Write(g.Exe + " missing from the game folder" + (stray != null ? "; found at " + stray : "") + ". Top folders: " +
                    string.Join(", ", Directory.GetDirectories(target).Select(Path.GetFileName)));
                throw new FileNotFoundException("Install finished but " + g.Exe + " wasn't found on the disc image.");
            }
            var protection = Pe.Protection(exe);
            string sha1;
            using (var s = File.OpenRead(exe)) using (var h = SHA1.Create())
                sha1 = BitConverter.ToString(h.ComputeHash(s)).Replace("-", "").ToLowerInvariant();
            Log.Write(string.Format("{0}: sha1 {1}, protection: {2}", g.Exe, sha1, protection.Count > 0 ? string.Join(", ", protection) : "none found"));

            File.WriteAllText(Path.Combine(target, "cte-install.json"), string.Format(
                "{{\r\n  \"game\": \"{0}\",\r\n  \"launcher\": \"{1}\",\r\n  \"installed\": \"{2:s}\",\r\n  \"installDisc\": \"{3}\",\r\n  \"playDisc\": \"{4}\",\r\n  \"exeSha1\": \"{5}\",\r\n  \"protection\": \"{6}\",\r\n  \"files\": {7}\r\n}}\r\n",
                g.Key, App.Version, DateTime.Now, Esc(installDisc.Name), Esc(playDisc != null ? playDisc.Name : ""), sha1, string.Join(",", protection), written.Count));
            // (the protection type is in the log line above; no popup)
        }

        public string LastWarning;

        private static string Esc(string s) { return (s ?? "").Replace("\\", "\\\\").Replace("\"", "\\\""); }
    }

    public static class Pe
    {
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

        private static string Sha256Of(string file)
        {
            using (var s = File.OpenRead(file)) using (var h = SHA256.Create())
                return BitConverter.ToString(h.ComputeHash(s)).Replace("-", "").ToLowerInvariant();
        }

        public static bool Installed(string dir) { return File.Exists(Path.Combine(dir, "cte-mods.txt")); }

        public static void Install(GameDef g, string dir, Action<string> status)
        {
            var record = new List<string>();
            foreach (var m in For(g.Key))
            {
                string zip = Path.Combine(Path.GetTempPath(), "cte-" + Guid.NewGuid().ToString("N").Substring(0, 8) + ".zip");
                try
                {
                    if (m.Resource != null)
                    {
                        using (var r = typeof(Mods).Assembly.GetManifestResourceStream(m.Resource))
                        using (var o = File.Create(zip))
                        {
                            if (r == null) throw new FileNotFoundException(m.Label + " is missing from the launcher.");
                            r.CopyTo(o);
                        }
                    }
                    else
                    {
                        status("Downloading " + m.Label + "...");
                        ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
                        using (var c = new WebClient())
                        {
                            c.Headers[HttpRequestHeader.UserAgent] = "ClassicTrilogyEnhanced/" + App.Version;
                            c.DownloadFile(m.Url, zip);
                        }
                    }
                    string got = Sha256Of(zip);
                    if (got != m.Sha256) throw new InvalidDataException(m.Label + " doesn't match the tested version (checksum " + got.Substring(0, 12) + "...).");
                    status("Installing " + m.Label + "...");
                    int n = Extract(zip, dir);
                    Log.Write(m.Label + " installed for " + g.Name + " (" + n + " files, sha256 " + m.Sha256.Substring(0, 12) + ")");
                    record.Add(m.Label + " | " + (m.Url ?? m.Resource) + " | " + m.Sha256);
                }
                finally { try { File.Delete(zip); } catch { } }
            }
            File.WriteAllLines(Path.Combine(dir, "cte-mods.txt"), record);
            ApplySettings(g, dir);
        }

        // Settings we choose for the mods, applied on install and before every Play
        // (so existing installs pick up changes). Only these keys are touched.
        private static IEnumerable<Tuple<string, string, string, string>> Overrides(string game)
        {
            if (game == "gtavc")
                yield return Tuple.Create(@"scripts\GTAVC.WidescreenFix.ini", "MISC", "HQRadarDisc", "1");   // same as III and SA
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
                yield return Tuple.Create(@"scripts\skygfx.ini", "SkyGfx", "doRadiosity", "1");   // PS2 glow on (restores installs where an earlier version turned it off)
                // ... but softer: at its default 35 it bloomed bright surfaces, interior furniture most (owner, v0.16.20)
                yield return Tuple.Create(@"scripts\skygfx.ini", "SkyGfx", "radiosityIntensity", "20");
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
        static string DistantLightSize(GameDef g) { return "0.4"; }   // all three at 0.4 (owner: III, VC, then SA too big at 0.6)

        // Project2DFX's view distance (DISTANCE.ViewDistance, default 1000 m: far clip and fog start pushed out by that much)
        // at 0 = the game's own fog and far clip, in all three. PLAN: Classic keeps the original fog. Open #0: in III's
        // overhead camera the ground and pedestrians came out solid fog colour (pale lilac at dawn, owner screenshot,
        // v0.16.22), while what skips the fog (newspapers, leaves, the El train) was fine: the fog start pushed past
        // that camera's view range fogs everything near. Its draw and detail distances (more detail far away) stay.
        static IEnumerable<Tuple<string, string, string>> LodValues(GameDef g)
        {
            yield return Tuple.Create("LIGHTS", "DistantLightSize", DistantLightSize(g));
            yield return Tuple.Create("DISTANCE", "ViewDistance", "0");
            // Full-detail models to Project2DFX's default 600 m (DetailDistance 2). v0.16.26 set 1 on a misread video: the
            // z-fighting is there with Detailed distance off too (owner), and 1 only shortened the detail. This puts it back.
            // Maximum detail (owner: "maximum LOD every time"): DetailDistance 4 = full-detail objects to 1200 m (its max),
            // DrawDistance 5 = the city's low-detail models 5x farther (its max), ShadowDistance 8 (its max). Our 512 MB
            // streaming memory is what Project2DFX wants for full LOD distances. ViewDistance stays 0 (the game's own fog).
            yield return Tuple.Create("DISTANCE", "DetailDistance", "4");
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
                    if (set) Log.Write("Set " + v.Item2 + "=" + v.Item3 + " in scripts\\" + plugin + ".cfg");
                }
                catch (Exception e) { Log.Write("Couldn't update " + plugin + ".cfg: " + e.Message); }
        }

        public static void ApplySettings(GameDef g, string dir)
        {
            LodLightSize(g, dir);
            Looks.EnsureSharptrails(g, dir, null);
            foreach (var o in Overrides(g.Key))
            {
                string path = Path.Combine(dir, o.Item1);
                try { if (File.Exists(path) && Ini.Set(path, o.Item2, o.Item3, o.Item4)) Log.Write("Set " + o.Item3 + "=" + o.Item4 + " in " + o.Item1); }
                catch (Exception e) { Log.Write("Couldn't update " + o.Item1 + ": " + e.Message); }
            }
        }

        // Extracts a zip into the game folder, keeping the player's own settings files.
        private static int Extract(string zip, string dir)
        {
            int n = 0;
            using (var z = ZipFile.OpenRead(zip))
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
    // SafeDiscShim (RibShark, https://github.com/RibShark/SafeDiscShim):
    // lets SafeDisc games run on Windows 10/11 without the removed driver.
    // Downloaded from its author's own releases; the original disc is still required.
    // ------------------------------------------------------------------

    public static class SafeDiscShim
    {
        private const string ReleasesApi = "https://api.github.com/repos/RibShark/SafeDiscShim/releases";
        public const string Page = "https://github.com/RibShark/SafeDiscShim";

        // Downloads the newest installer (pre-releases included) and runs it. Returns true when it finished.
        public static bool Install(Action<string> status)
        {
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            string json;
            using (var c = new WebClient())
            {
                c.Headers[HttpRequestHeader.UserAgent] = "ClassicTrilogyEnhanced/" + App.Version;
                c.Headers[HttpRequestHeader.Accept] = "application/vnd.github+json";
                json = c.DownloadString(ReleasesApi);
            }
            // First release in the list is the newest; take its installer asset
            var urls = Regex.Matches(json, "\"browser_download_url\"\\s*:\\s*\"([^\"]+)\"").Cast<Match>().Select(m => m.Groups[1].Value).ToList();
            string url = urls.FirstOrDefault(u => Regex.IsMatch(u, "(setup|install)[^/]*\\.(exe|msi)$", RegexOptions.IgnoreCase))
                      ?? urls.FirstOrDefault(u => Regex.IsMatch(u, "\\.(exe|msi)$", RegexOptions.IgnoreCase));
            if (url == null) throw new InvalidDataException("Couldn't find the SafeDiscShim installer on its release page.");
            string file = Path.Combine(Path.GetTempPath(), Path.GetFileName(new Uri(url).LocalPath));
            status("Downloading SafeDiscShim...");
            using (var c = new WebClient())
            {
                c.Headers[HttpRequestHeader.UserAgent] = "ClassicTrilogyEnhanced/" + App.Version;
                c.DownloadFile(url, file);
            }
            Log.Write("Downloaded SafeDiscShim installer: " + url);
            status("Installing SafeDiscShim...");
            var psi = file.EndsWith(".msi", StringComparison.OrdinalIgnoreCase)
                ? new ProcessStartInfo("msiexec.exe", "/i \"" + file + "\"") { UseShellExecute = true }
                : new ProcessStartInfo(file) { UseShellExecute = true };
            using (var p = Process.Start(psi))
            {
                p.WaitForExit();
                Log.Write("SafeDiscShim installer exited with code " + p.ExitCode);
                return p.ExitCode == 0;
            }
        }
    }

    // ------------------------------------------------------------------
    // Self-update from the latest GitHub release
    // ------------------------------------------------------------------

    // Optional "Classic PS2 look": SkyGfx by aap, downloaded from its author's release (pinned + checksum)
    // on first use. Switching off only renames the .asi so the game stops loading it.
    public static class Looks
    {
        private const string SkyVcUrl = "https://github.com/aap/skygfx_vc/releases/download/v3.0b/SkyGfx_III_VC_3.0b.zip";
        private const string SkyVcSha = "c005c34ed8d6e838bcfd0c862e6ce3509473464f6eab2d32ea9a53c486b98970";
        private const string SkySaUrl = "https://github.com/aap/skygfx/releases/download/v4.2b/SkyGfx_SA_4.2b.zip";
        private const string SkySaSha = "317c21daa29d2a84e0ea4e835c8a997cf10bcd826b18249e3a1db21af685d28a";

        private static string Asi(string dir) { return Path.Combine(dir, "scripts", "skygfx.asi"); }

        public static bool IsClassic(string dir) { return File.Exists(Asi(dir)); }

        // III/VC Trails, the PS2 colour filter, without its blur: aap's Sharptrails 2.0a (MIT), pinned download from his
        // release (the same author's SkyGfx 3.0b chains to it on its default trailsSwitch=0). It draws the Trails colour on
        // the current frame only (a pixel shader; needs rwd3d9.dll, which SkyGfx brings), no blend with the last frame.
        // Part of the Classic PS2 look; the game's Trails setting is on only when it is there (ClassicSettings).
        private const string SharpUrl = "https://github.com/aap/sharptrails/releases/download/v2.0a/sharptrails_2.0a.zip";
        private const string SharpSha = "778249ba115d8ad43612cbbdf5ec07e7bd999b83fa69f6302cb331189de95c65";
        private static string SharpAsi(string dir) { return Path.Combine(dir, "scripts", "sharptrails.asi"); }
        public static bool HasSharptrails(string dir) { return File.Exists(SharpAsi(dir)) && File.Exists(Path.Combine(dir, "rwd3d9.dll")); }

        // Before every Play (III/VC): on with the Classic PS2 look, off without it
        public static void EnsureSharptrails(GameDef g, string dir, Action<string> status)
        {
            if (g.Key == "gtasa") return;
            string asi = SharpAsi(dir), off = asi + ".off";
            try
            {
                if (!IsClassic(dir))
                {
                    if (File.Exists(asi)) { if (File.Exists(off)) File.Delete(off); File.Move(asi, off); Log.Write("Sharptrails off for " + g.Name); }
                    return;
                }
                if (File.Exists(asi)) return;
                if (File.Exists(off)) { File.Move(off, asi); Log.Write("Sharptrails on for " + g.Name); return; }
                string zip = Pinned.Download(SharpUrl, SharpSha, "Sharptrails", status ?? (x => { }));
                try
                {
                    using (var z = ZipFile.OpenRead(zip))
                    {
                        Directory.CreateDirectory(Path.GetDirectoryName(asi));
                        z.Entries.First(e => e.FullName == "sharptrails_2.0a/sharptrails.dll").ExtractToFile(asi, true);
                        string rw = Path.Combine(dir, "rwd3d9.dll");
                        if (!File.Exists(rw)) z.Entries.First(e => e.FullName == "sharptrails_2.0a/rwd3d9.dll").ExtractToFile(rw, true);
                    }
                }
                finally { try { File.Delete(zip); } catch { } }
                Log.Write("Sharptrails 2.0a installed for " + g.Name + " (sha256 " + SharpSha.Substring(0, 12) + ")");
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
                else Download(g, dir, status);
                if (g.Key == "gtasa") UsePs2Timecycle(dir, true);
                EnsureSharptrails(g, dir, status);
                Log.Write("Classic PS2 look on for " + g.Name);
            }
            else
            {
                if (File.Exists(asi)) { if (File.Exists(off)) File.Delete(off); File.Move(asi, off); }
                EnsureSharptrails(g, dir, status);
                Log.Write("Classic PS2 look off for " + g.Name);
            }
        }

        // San Andreas' PC time cycle (data\timecyc.dat) has the reworked PC lighting values: props, peds and moving
        // objects come out flat and over-bright, most visibly indoors. The PS2 one ships with the PC game as
        // timecycp.dat, and SkyGfx's PS2 preset is made for it (with the PC file SkyGfx can't fix the values).
        // Checked before every San Andreas launch, whatever the switches (the PC file is kept as timecyc.cte-pc.dat).
        public static void EnsurePs2Timecycle(string dir)
        {
            try
            {
                string tc = Path.Combine(dir, "data", "timecyc.dat"), ps2File = Path.Combine(dir, "data", "timecycp.dat");
                string ini = Path.Combine(dir, "scripts", "skygfx.ini");
                if (!File.Exists(ps2File)) { Log.Write("PS2 lighting: no timecycp.dat in this install"); return; }
                bool same = File.Exists(tc) && File.ReadAllBytes(tc).SequenceEqual(File.ReadAllBytes(ps2File));
                if (!same) { UsePs2Timecycle(dir, true); Log.Write("PS2 lighting: timecycp.dat now used as timecyc.dat"); }
                if (File.Exists(ini) && Ini.Set(ini, "SkyGfx", "usePCTimecyc", "0")) Log.Write("Set usePCTimecyc=0 in skygfx.ini");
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
                File.Copy(ps2File, tc, true);
            }
            else if (File.Exists(pcBackup))
            {
                File.Copy(pcBackup, tc, true);
                File.Delete(pcBackup);
            }
        }

        private static void Download(GameDef g, string dir, Action<string> status)
        {
            bool sa = g.Key == "gtasa";
            string url = sa ? SkySaUrl : SkyVcUrl, sha = sa ? SkySaSha : SkyVcSha;
            string zip = Path.Combine(Path.GetTempPath(), "cte-skygfx-" + Guid.NewGuid().ToString("N").Substring(0, 8) + ".zip");
            try
            {
                status("Downloading SkyGfx...");
                ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
                using (var c = new WebClient())
                {
                    c.Headers[HttpRequestHeader.UserAgent] = "ClassicTrilogyEnhanced/" + App.Version;
                    c.DownloadFile(url, zip);
                }
                string got;
                using (var f = File.OpenRead(zip)) using (var h = SHA256.Create())
                    got = BitConverter.ToString(h.ComputeHash(f)).Replace("-", "").ToLowerInvariant();
                if (got != sha) throw new InvalidDataException("SkyGfx doesn't match the tested version (checksum " + got.Substring(0, 12) + "...).");

                status("Installing SkyGfx...");
                string sub = g.Key == "gta3" ? "III/" : "VC/";
                int n = 0;
                using (var z = ZipFile.OpenRead(zip))
                {
                    foreach (var e in z.Entries)
                    {
                        if (e.Name.Length == 0) continue;
                        string name = e.FullName.Substring(e.FullName.IndexOf('/') + 1);   // drop the top folder
                        string dest = null;
                        if (name == "skygfx.asi") dest = @"scripts\skygfx.asi";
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
                        n++;
                    }
                }
                Log.Write("SkyGfx installed for " + g.Name + " (" + n + " files, sha256 " + sha.Substring(0, 12) + ")");
            }
            finally { try { File.Delete(zip); } catch { } }
        }
    }

    // Optional "Better audio": DSOAL + OpenAL Soft by kcat (LGPL), downloaded from its author's release
    // (pinned + checksum) on first use. Restores DirectSound3D + EAX (up to 4), headphone surround (HRTF),
    // and high-quality resampling. (It can't stand in for a missing device: DSOAL takes its device
    // list from Windows, so with nothing connected the games still find no sound card.)
    public static class BetterAudio
    {

        public static bool IsOn(string dir) { return File.Exists(Path.Combine(dir, "dsound.dll")) && File.Exists(Path.Combine(dir, "dsoal-aldrv.dll")); }

        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            string ds = Path.Combine(dir, "dsound.dll"), off = ds + ".off", al = Path.Combine(dir, "dsoal-aldrv.dll");
            if (on)
            {
                if (File.Exists(off) && File.Exists(al) && !File.Exists(ds)) File.Move(off, ds);
                if (!IsOn(dir))
                {
                    status("Installing better audio...");
                    using (var z = Vendored.Zip("DSOAL-Win32.zip", "57b81d3377c4c14b237d34b70b8f1cc52fe0d04caf999c74d7ff3faa04f2a295"))
                    {
                        z.Entries.First(e => e.FullName == "DSOAL/Win32/dsound.dll").ExtractToFile(ds, true);
                        z.Entries.First(e => e.FullName == "DSOAL/Win32/dsoal-aldrv.dll").ExtractToFile(al, true);
                    }
                    if (File.Exists(off)) File.Delete(off);
                    Log.Write("DSOAL r697 installed for " + g.Name);
                }
                Configure(dir, AudioOut.Default());
                Log.Write("Better audio on for " + g.Name);
            }
            else
            {
                if (File.Exists(ds)) { if (File.Exists(off)) File.Delete(off); File.Move(ds, off); }
                Log.Write("Better audio off for " + g.Name);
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
            // backend would load "dsound.dll", which the launcher sends to DSOAL itself (Launch.HookDsound): a loop.
            Environment.SetEnvironmentVariable("ALSOFT_DRIVERS", on ? (AudioOut.Default() == null ? "null" : "wasapi") : null);
            Environment.SetEnvironmentVariable("ALSOFT_CONF", on ? Path.Combine(dir, "alsoft.ini") : null);
        }

        // Which sound libraries the game has loaded (and from where): logged whenever that changes, e.g. when the
        // player picks another audio device/provider in the menu. Answers "did the game load DSOAL's dsound.dll?"
        public static string Modules(Process p, string dir)
        {
            var hits = Launch.ModulePaths(p)
                .Where(x => Regex.IsMatch(Path.GetFileName(x), @"^(dsound|dsoal-aldrv|openal32|soft_oal|mss32|eax|eax\d*|wrap_oal)\.dll$|\.(m3d|flt|asi)$", RegexOptions.IgnoreCase))
                .Select(x => x.StartsWith(dir, StringComparison.OrdinalIgnoreCase) ? x.Substring(dir.Length).TrimStart('\\') : x)
                .OrderBy(x => x, StringComparer.OrdinalIgnoreCase).ToList();
            return hits.Count == 0 ? "" : string.Join(", ", hits);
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
                    if (lines.Count == 0) lines = all.Where(x => x.Trim().Length > 0).Take(6).ToList();   // nothing notable: show how it started
                    if (lines.Count == 0) Log.Write("Audio (" + name + "): empty");
                    foreach (var x in lines) Log.Write("Audio (" + name + "): " + x.Trim());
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
            else sb.Append("drivers = wasapi\r\n");   // WASAPI only: its DirectSound backend would load DSOAL itself (see Launch.HookDsound)
            sb.Append("resampler = bsinc48\r\n");                                  // highest quality
            if (dev != null && dev.Headphones) sb.Append("channels = stereo\r\nstereo-mode = headphones\r\nstereo-encoding = hrtf\r\n");
            sb.Append("\r\n[eax]\r\nenable = true\r\n");
            // EAX reverb (the games' "echo") 6 dB quieter: at full level it was too prominent and its tail was heard
            // in the pause menu (owner, v0.16.15)
            sb.Append("\r\n[reverb]\r\nboost = -6\r\n");
            File.WriteAllText(Path.Combine(dir, "alsoft.ini"), sb.ToString());
            Log.Write("Audio: " + (dev == null ? "no device, silent output" : dev.Name + (dev.Headphones ? " (headphones, HRTF)" : "")));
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

        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            var p = Packs[g.Key];
            string scripts = Path.Combine(dir, "scripts");
            string lights = Path.Combine(scripts, p.Item3), adj = Path.Combine(scripts, Adjuster);
            if (!on)
            {
                foreach (var f in new[] { lights, adj }) if (File.Exists(f)) { if (File.Exists(f + ".off")) File.Delete(f + ".off"); File.Move(f, f + ".off"); }
                Log.Write("Detailed distance off for " + g.Name);
                return;
            }
            if (File.Exists(lights + ".off") && File.Exists(adj + ".off"))
            {
                File.Move(lights + ".off", lights);
                File.Move(adj + ".off", adj);
            }
            else
            {
                status("Installing Project2DFX...");
                byte[] data;
                using (var st = typeof(Lod).Assembly.GetManifestResourceStream(p.Item1))
                using (var m = new MemoryStream()) { st.CopyTo(m); data = m.ToArray(); }
                string got;
                using (var h = SHA256.Create()) got = BitConverter.ToString(h.ComputeHash(data)).Replace("-", "").ToLowerInvariant();
                if (got != p.Item2) throw new InvalidDataException("The built-in Project2DFX doesn't match the tested version.");
                Directory.CreateDirectory(scripts);
                using (var z = new ZipArchive(new MemoryStream(data)))
                    foreach (var e in z.Entries)
                    {
                        if (e.Name.Length == 0 || e.FullName.Contains("..")) continue;
                        string dest = Path.Combine(scripts, e.Name);
                        if (File.Exists(dest) && dest.EndsWith(".ini", StringComparison.OrdinalIgnoreCase)) continue;
                        e.ExtractToFile(dest, true);
                    }
                Log.Write("Project2DFX installed for " + g.Name + " (sha256 " + p.Item2.Substring(0, 12) + ")");
            }
            Log.Write("Detailed distance on for " + g.Name);
        }

        // A switch that is on must really be on: the Limit Adjuster's own log (scripts\III.VC.SA.LimitAdjuster.log,
        // Log = 1) is cleared before each launch, and its streaming-memory, error and warning lines go into
        // launcher.log after the game closes ("Detailed distance (LimitAdjuster.log): ...").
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
                foreach (var x in lines) Log.Write("Detailed distance (LimitAdjuster.log): " + x);
            }
            catch (Exception e) { Log.Write("Detailed distance: couldn't read III.VC.SA.LimitAdjuster.log: " + e.Message); }
        }
    }

    // Optional CRT mode: ReShade (crosire) loaded as a plugin by the ASI loader, with the public-domain
    // CRT-Lottes shader (Matsilagi's ReShade port). Everything downloaded from its author's source,
    // pinned + checksum, on first use. Tuned to PS2-like 480 lines at the screen's aspect ratio.
    public static class Crt
    {
        private const string ShaderSha = "7447ea47d6deaef734c5056ae554f6a1ab7e624084a76fcc8c1c6c1244423af5";
        private const string FxhSha = "6dabfbbaf968c3871905d2ea17f96572ff7b1cec01310b5d0e5252b66b30174f";

        private static string Asi(string dir) { return Path.Combine(dir, "scripts", "ReShade.asi"); }

        public static bool IsOn(string dir) { return File.Exists(Asi(dir)); }

        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            string asi = Asi(dir), off = asi + ".off";
            string shaders = Path.Combine(dir, "reshade-shaders", "Shaders");
            if (!on)
            {
                if (File.Exists(asi)) { if (File.Exists(off)) File.Delete(off); File.Move(asi, off); }
                Log.Write("CRT mode off for " + g.Name);
                return;
            }
            if (!File.Exists(asi))
            {
                if (File.Exists(off)) File.Move(off, asi);
                else
                {
                    status("Installing CRT screen...");
                    using (var z = Vendored.Zip("ReShade32.zip", "912c9bea6e7e5636c619a2cda4a17715b1095901b49a61139d706c6629a0a72c"))
                    {
                        Directory.CreateDirectory(Path.GetDirectoryName(asi));
                        z.Entries.First(e => e.FullName == "ReShade32.dll").ExtractToFile(asi, true);
                    }
                    Log.Write("ReShade 6.8.0 installed for " + g.Name);
                }
            }
            Directory.CreateDirectory(shaders);
            foreach (var f in new[] { Tuple.Create("CRTLottes.fx", ShaderSha), Tuple.Create("ReShade.fxh", FxhSha) })
                File.WriteAllBytes(Path.Combine(shaders, f.Item1), Vendored.Bytes(f.Item1, f.Item2));
            WriteConfig(dir);
            Log.Write("CRT mode on for " + g.Name);
        }

        // A switch that is on must really be on: ReShade's own log (scripts\ReShade.log) is cleared before each launch and
        // what matters in it (errors, warnings, the effect being compiled/loaded, the API it hooked) goes into launcher.log
        // after the game closes. VC with CRT on showed no CRT picture (owner, v0.16.17) while ReShade.asi was loaded.
        public static void PrepareLog(string dir)
        {
            foreach (var f in new[] { Path.Combine(dir, "scripts", "ReShade.log"), Path.Combine(dir, "ReShade.log") })
                try { File.Delete(f); } catch { }
        }

        public static void ReportLog(string dir)
        {
            if (!IsOn(dir)) return;
            string f = new[] { Path.Combine(dir, "scripts", "ReShade.log"), Path.Combine(dir, "ReShade.log") }.FirstOrDefault(File.Exists);
            if (f == null) { Log.Write("CRT: no ReShade.log (ReShade didn't start in the game)"); return; }
            try
            {
                string[] all;
                using (var st = new FileStream(f, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                using (var r = new StreamReader(st)) all = r.ReadToEnd().Replace("\r", "").Split('\n');
                var lines = all.Where(x => Regex.IsMatch(x, @"\| (ERROR|WARN) \||CRTLottes|effect|technique|Initializing|Installing|Hooking|D3D|Direct3D|swap ?chain|runtime|DepthStencil", RegexOptions.IgnoreCase))
                    .Select(x => x.Trim()).Where(x => x.Length > 0).Distinct().Take(15).ToList();
                if (lines.Count == 0) lines = all.Where(x => x.Trim().Length > 0).Take(8).ToList();
                // the depth buffer format the game's device really got (dxwrapper's OverrideStencilFormat): always shown
                foreach (var d in all.Where(x => x.Contains("AutoDepthStencilFormat") || x.Contains("MultiSampleType")).Select(x => x.Trim()).Distinct())
                    if (!lines.Contains(d)) lines.Add(d);
                foreach (var x in lines) Log.Write("CRT (ReShade.log): " + x);
            }
            catch (Exception e) { Log.Write("CRT: couldn't read ReShade.log: " + e.Message); }
        }

        // Written on every launch. No menu, no hotkeys, no messages: it just looks right.
        public static void WriteConfig(string dir, string game = null)
        {
            var screen = System.Windows.Forms.Screen.PrimaryScreen.Bounds;
            // Scanlines at half the screen height (720 on a 1440p screen, at least the PS2's 480). Across, every screen pixel
            // is kept: halving the columns too made each image pixel a visible 2x2 block.
            int lines = Math.Max(480, screen.Height / 2);
            int cols = screen.Width;
            string inv(double v) { return v.ToString(System.Globalization.CultureInfo.InvariantCulture); }
            string preset = Path.Combine(dir, "ReShadePreset.ini");
            File.WriteAllText(Path.Combine(dir, "scripts", "ReShade.ini"),
                "[GENERAL]\r\n" +
                "EffectSearchPaths=" + Path.Combine(dir, "reshade-shaders", "Shaders") + "\r\n" +
                "TextureSearchPaths=" + Path.Combine(dir, "reshade-shaders", "Textures") + "\r\n" +
                "PresetPath=" + preset + "\r\n" +
                "PerformanceMode=1\r\nNoDebugInfo=1\r\n\r\n" +
                "[INPUT]\r\nKeyOverlay=0,0,0,0\r\nKeyEffects=0,0,0,0\r\nKeyScreenshot=0,0,0,0\r\nKeyReload=0,0,0,0\r\nKeyNextPreset=0,0,0,0\r\nKeyPreviousPreset=0,0,0,0\r\nKeyPerformanceMode=0,0,0,0\r\nKeyFPS=0,0,0,0\r\nKeyFrameTime=0,0,0,0\r\n\r\n" +
                "[OVERLAY]\r\nTutorialProgress=4\r\nShowFPS=0\r\nShowFrameTime=0\r\nShowClock=0\r\nShowForceLoadEffectsButton=0\r\nShowPresetName=0\r\nShowScreenshotMessage=0\r\nShowPresetTransitionMessage=0\r\n");
            File.WriteAllText(preset,
                "Techniques=LottesCRT@CRTLottes.fx\r\nTechniqueSorting=LottesCRT@CRTLottes.fx\r\n\r\n[CRTLottes.fx]\r\n" +
                "resX=" + cols + "\r\nresY=" + lines + "\r\nvideo_sizeX=" + cols + "\r\nvideo_sizeY=" + lines + "\r\n" +
                "warpX=" + inv(0.008) + "\r\nwarpY=" + inv(0.018) + "\r\nhardPix=" + inv(-3.0) + "\r\n" +
                // aperture grille, milder than the default mask; brightBoost makes up for what the scanlines and mask take
                // away (the games' brightness at its middle step is the reference). Vice City 1.05: its bright PS2 Trails tint
                // with 1.25 blew out the sky (owner video, v0.16.18)
                "shadowMask=2\r\nmaskDark=" + inv(0.7) + "\r\nmaskLight=" + inv(1.3) + "\r\nbrightBoost=" + inv(game == "gtavc" ? 1.05 : game == "gtasa" ? 1.1 : 1.25) + "\r\n");
        }

        private static int IndexOf(byte[] hay, byte[] needle)
        {
            for (int i = 0; i <= hay.Length - needle.Length; i++)
            {
                int j = 0;
                while (j < needle.Length && hay[i + j] == needle[j]) j++;
                if (j == needle.Length) return i;
            }
            return -1;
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

        // Part of every install: dxwrapper also holds the games at their intended 30 fps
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
            Log.Write("dxwrapper installed in " + dir);
        }

        static bool IsSa(string dir) { return File.Exists(Path.Combine(dir, "gta_sa.exe")) || File.Exists(Path.Combine(dir, "gta-sa.exe")); }

        public static void Configure(string dir, bool borderless)
        {
            Ensure(dir);
            File.WriteAllText(Ini(dir),
                "; Written by Classic Trilogy Enhanced\r\n" +
                "[Compatibility]\r\nEnableD3d9Wrapper = 1\r\n\r\n" +
                "[d3d9]\r\n" +
                "LimitPerFrameFPS = 30\r\n" +                      // the games' logic is built for 30 fps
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
        // multisampling, anisotropic filtering, depth format and error lines go into launcher.log ("dxwrapper (log): ...")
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
                    var lines = all.Where(x => Regex.IsMatch(x, @"MultiSample|Anisotrop|StencilFormat|ATOC|Error|Warning|fail", RegexOptions.IgnoreCase))
                        .Select(x => Regex.Replace(x.Trim(), @"^\d+:\d+:\d+\.\d+\s+", "")).Where(x => x.Length > 0).Distinct().Take(12).ToList();
                    foreach (var x in lines) Log.Write("dxwrapper (log): " + x);
                }
                catch { }
        }

        public static void Set(GameDef g, string dir, bool on, Action<string> status)
        {
            Configure(dir, on);
            Log.Write("Borderless window " + (on ? "on" : "off") + " for " + g.Name);
        }
    }

    // Files built into the launcher (vendor/), checked against the tested checksum before use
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
    public static class Pinned
    {
        public static string Download(string url, string sha256, string label, Action<string> status)
        {
            string file = Path.Combine(Path.GetTempPath(), "cte-" + Guid.NewGuid().ToString("N").Substring(0, 8) + ".zip");
            status("Downloading " + label + "...");
            ServicePointManager.SecurityProtocol |= SecurityProtocolType.Tls12;
            using (var c = new WebClient())
            {
                c.Headers[HttpRequestHeader.UserAgent] = "ClassicTrilogyEnhanced/" + App.Version;
                c.DownloadFile(url, file);
            }
            string got;
            using (var f = File.OpenRead(file)) using (var h = SHA256.Create())
                got = BitConverter.ToString(h.ComputeHash(f)).Replace("-", "").ToLowerInvariant();
            if (got != sha256)
            {
                try { File.Delete(file); } catch { }
                throw new InvalidDataException(label + " doesn't match the tested version (checksum " + got.Substring(0, 12) + "...).");
            }
            return file;
        }
    }

    // A copy of the game's memory, searched by code pattern so the changes work on any .exe
    // that has the same code (any v1.0 build, other regions or no-disc builds), wherever it sits.
    public class GameImage
    {
        public uint Base; public byte[] Data;
        public IntPtr Process;   // the game, for tweaks that also look at its other modules (Launch.Module)
        public bool Has(uint a, int n) { return a >= Base && a - Base + (uint)n <= (uint)Data.Length; }
        public uint U32(uint a) { return BitConverter.ToUInt32(Data, (int)(a - Base)); }
        public byte[] At(uint a, int n) { var b = new byte[n]; Buffer.BlockCopy(Data, (int)(a - Base), b, 0, n); return b; }

        // "8A 45 ?? E9" -> every address where it matches
        public List<uint> Find(string pattern)
        {
            var toks = pattern.Split(' ');
            var want = toks.Select(t => t == "??" ? -1 : Convert.ToInt32(t, 16)).ToArray();
            var hits = new List<uint>();
            int first = want[0];
            for (int i = 0; i <= Data.Length - want.Length; i++)
            {
                if (first >= 0) { i = Array.IndexOf(Data, (byte)first, i, Data.Length - want.Length - i + 1); if (i < 0) break; }
                int k = 1;
                while (k < want.Length && (want[k] < 0 || Data[i + k] == want[k])) k++;
                if (k == want.Length) hits.Add(Base + (uint)i);
            }
            return hits;
        }

        // Exactly one match, or 0
        public uint One(string pattern) { var h = Find(pattern); return h.Count == 1 ? h[0] : 0; }
    }

    // Starts a game paused, applies small in-memory changes, then lets it run.
    // Each change finds its place by the game's own code pattern and is skipped when that isn't there.
    // Changes that can't be found at start (a packed .exe unpacks itself first) are tried again for a minute.
    // The .exe file on disk is never modified.
    public static class Launch
    {
        public class Tweak
        {
            public string Name; public uint Address; public byte[] Write;
            public Func<GameImage, bool> Locate;   // finds the place, sets Address/Write (or Cave/WriteFor) and Hold
            public Func<uint, byte[]> Cave;         // optional: code placed in new memory; gets that memory's address
            public Func<uint, byte[]> WriteFor;     // with Cave: the bytes for Address, given the cave's address
            public uint Hold;                       // optional: a byte kept at 1 while the game runs
            public Action<Process> Keep;            // optional: run every 50 ms while the game runs (once found)
            public bool Late;                       // code changes: only once the game and its mods have started
            public bool Fast;                       // Keep also runs about every millisecond (KeepFast), not only every 50 ms
            public bool Applied, GaveUp;
        }

        // rel32 for a 5-byte jmp/call at 'at' that goes to 'to'
        public static byte[] Rel(uint at, uint to) { return BitConverter.GetBytes(unchecked((int)(to - (at + 5)))); }
        public static byte[] Hex(string hex) { hex = hex.Replace(" ", ""); return Enumerable.Range(0, hex.Length / 2).Select(i => Convert.ToByte(hex.Substring(i * 2, 2), 16)).ToArray(); }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct STARTUPINFO
        {
            public int cb; public string lpReserved, lpDesktop, lpTitle;
            public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
            public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
        }
        [StructLayout(LayoutKind.Sequential)]
        private struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern bool CreateProcess(string app, string cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags, IntPtr env, string dir, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool ReadProcessMemory(IntPtr h, IntPtr addr, byte[] buf, int size, out IntPtr read);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool WriteProcessMemory(IntPtr h, IntPtr addr, byte[] buf, int size, out IntPtr written);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool VirtualProtectEx(IntPtr h, IntPtr addr, UIntPtr size, uint prot, out uint old);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr VirtualAllocEx(IntPtr h, IntPtr addr, UIntPtr size, uint type, uint prot);
        [DllImport("kernel32.dll")] private static extern bool FlushInstructionCache(IntPtr h, IntPtr addr, UIntPtr size);
        [DllImport("kernel32.dll")] private static extern uint ResumeThread(IntPtr thread);
        [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr h);

        // Write into a running game; false once it has closed
        public static bool Poke(Process p, uint address, byte[] value)
        {
            try { IntPtr n; return !p.HasExited && WriteProcessMemory(p.Handle, new IntPtr(address), value, value.Length, out n); }
            catch { return false; }
        }

        public static byte[] Peek(Process p, uint address, int size)
        {
            try { var b = new byte[size]; IntPtr n; return !p.HasExited && ReadProcessMemory(p.Handle, new IntPtr(address), b, size, out n) ? b : null; }
            catch { return null; }
        }

        [DllImport("psapi.dll", SetLastError = true)] private static extern bool EnumProcessModulesEx(IntPtr h, [Out] IntPtr[] mods, int cb, out int needed, uint filter);
        [DllImport("psapi.dll", CharSet = CharSet.Unicode)] private static extern uint GetModuleBaseName(IntPtr h, IntPtr mod, StringBuilder name, uint size);

        // The main module (these games always load at 0x400000)
        [DllImport("ntdll.dll")] private static extern int NtQueryInformationProcess(IntPtr h, int cls, IntPtr info, int size, out int ret);

        // Where the game's .exe is loaded: from its PEB (ImageBaseAddress), else 0x400000 (where these games normally are)
        public static uint ImageBase(IntPtr h)
        {
            try
            {
                int size = IntPtr.Size * 6, ret;
                IntPtr pbi = Marshal.AllocHGlobal(size);
                try
                {
                    if (NtQueryInformationProcess(h, 0 /* ProcessBasicInformation */, pbi, size, out ret) == 0)
                    {
                        IntPtr peb = Marshal.ReadIntPtr(pbi, IntPtr.Size);   // PebBaseAddress
                        // our own bitness' PEB: ImageBaseAddress at +0x10 (64-bit) or +0x08 (32-bit); same value as the game's PEB32
                        var b = new byte[IntPtr.Size]; IntPtr n;
                        if (peb != IntPtr.Zero && ReadProcessMemory(h, peb + (IntPtr.Size == 8 ? 0x10 : 0x08), b, b.Length, out n))
                        {
                            long v = IntPtr.Size == 8 ? BitConverter.ToInt64(b, 0) : BitConverter.ToUInt32(b, 0);
                            if (v > 0 && v <= 0xFFFFFFFFL) return (uint)v;
                        }
                    }
                }
                finally { Marshal.FreeHGlobal(pbi); }
            }
            catch { }
            return 0x400000;
        }

        private static uint lastBase;
        private static GameImage Snapshot(IntPtr h)
        {
            uint b = ImageBase(h);
            var img = Read(h, b);
            if (img == null && b != lastBase) Log.Write("Couldn't read the game's .exe in memory at 0x" + b.ToString("X") + " (error " + Marshal.GetLastWin32Error() + ")");
            if (b != 0x400000 && b != lastBase) Log.Write("The game's .exe is loaded at 0x" + b.ToString("X") + " (not 0x400000)");
            lastBase = b;
            return img;
        }

        // Another module loaded by the game (a mod's .asi or .dll), by file name; null when it isn't loaded
        public static GameImage Module(IntPtr h, string fileName)
        {
            var mods = new IntPtr[1024]; int needed;
            if (h == IntPtr.Zero || !EnumProcessModulesEx(h, mods, mods.Length * IntPtr.Size, out needed, 0x03 /* LIST_MODULES_ALL */)) return null;
            var name = new StringBuilder(260);
            for (int i = 0; i < Math.Min(mods.Length, needed / IntPtr.Size); i++)
            {
                name.Length = 0;
                if (GetModuleBaseName(h, mods[i], name, (uint)name.Capacity) == 0) continue;
                long b = mods[i].ToInt64();
                if (string.Equals(name.ToString(), fileName, StringComparison.OrdinalIgnoreCase) && b > 0 && b <= 0xFFFFFFFFL) return Read(h, (uint)b);
            }
            return null;
        }

        [DllImport("psapi.dll", CharSet = CharSet.Unicode)] private static extern uint GetModuleFileNameEx(IntPtr h, IntPtr mod, StringBuilder name, uint size);

        // Full paths of every module the game has loaded right now
        public static List<string> ModulePaths(Process p)
        {
            try { return p.HasExited ? new List<string>() : ModulePaths(p.Handle); } catch { return new List<string>(); }
        }

        static List<string> ModulePaths(IntPtr h)
        {
            var list = new List<string>();
            try
            {
                var mods = new IntPtr[1024]; int needed;
                if (!EnumProcessModulesEx(h, mods, mods.Length * IntPtr.Size, out needed, 0x03)) return list;
                var name = new StringBuilder(520);
                for (int i = 0; i < Math.Min(mods.Length, needed / IntPtr.Size); i++)
                {
                    name.Length = 0;
                    if (GetModuleFileNameEx(h, mods[i], name, (uint)name.Capacity) > 0) list.Add(name.ToString());
                }
            }
            catch { }
            return list;
        }

        // A module's image as loaded; unreadable pages read as zeros
        private static GameImage Read(IntPtr h, uint baseAddr)
        {
            var head = new byte[0x1000]; IntPtr n;
            if (!ReadProcessMemory(h, new IntPtr(baseAddr), head, head.Length, out n) || head[0] != 'M' || head[1] != 'Z') return null;
            int pe = BitConverter.ToInt32(head, 0x3C);
            if (pe <= 0 || pe > 0xF00) { Log.Write("Module at 0x" + baseAddr.ToString("X") + ": PE header at 0x" + pe.ToString("X") + ", not read"); return null; }
            int size = BitConverter.ToInt32(head, pe + 0x50);   // SizeOfImage
            if (size <= 0 || size > 0x8000000) { Log.Write("Module at 0x" + baseAddr.ToString("X") + ": size 0x" + size.ToString("X") + ", not read"); return null; }
            var data = new byte[size];
            var page = new byte[0x10000];
            for (int off = 0; off < size; off += page.Length)
            {
                int len = Math.Min(page.Length, size - off);
                if (ReadProcessMemory(h, new IntPtr(baseAddr + off), page, len, out n)) Buffer.BlockCopy(page, 0, data, off, len);
                else
                    for (int p4 = 0; p4 < len; p4 += 0x1000)   // a partly unreadable block: page by page
                    {
                        var small = new byte[Math.Min(0x1000, len - p4)];
                        if (ReadProcessMemory(h, new IntPtr(baseAddr + off + p4), small, small.Length, out n)) Buffer.BlockCopy(small, 0, data, off + p4, small.Length);
                    }
            }
            return new GameImage { Base = baseAddr, Data = data, Process = h };
        }

        // Find and apply every tweak not applied yet. live = the game is already running.
        private static void ApplyAll(IntPtr h, IList<Tweak> tweaks, bool live, bool lastTry)
        {
            var todo = tweaks.Where(t => !t.Applied && !t.GaveUp && (live || !t.Late)).ToList();
            if (todo.Count == 0) return;
            var img = Snapshot(h);
            foreach (var t in todo)
            {
                bool found = false;
                try { found = img != null && t.Locate(img); } catch (Exception e) { Log.Write(t.Name + ": " + e.Message); }
                if (!found)
                {
                    if (lastTry) { t.GaveUp = true; Log.Write(t.Name + ": not changed (this .exe doesn't have that code)"); }
                    continue;
                }
                IntPtr n;
                if (t.Cave == null && (t.Write == null || t.Write.Length == 0))
                {
                    t.Applied = true;   // nothing to write: it only watches (Keep)
                    Log.Write(t.Name + ": on at 0x" + t.Address.ToString("X") + (live ? " (after start)" : ""));
                    continue;
                }
                if (t.Cave != null)
                {
                    var mem = VirtualAllocEx(h, IntPtr.Zero, new UIntPtr(256), 0x3000 /* COMMIT|RESERVE */, 0x40 /* EXECUTE_READWRITE */);
                    if (mem == IntPtr.Zero) { t.GaveUp = true; Log.Write(t.Name + ": no memory for it"); continue; }
                    uint at = (uint)mem.ToInt64();
                    var code = t.Cave(at);
                    if (!WriteProcessMemory(h, mem, code, code.Length, out n)) { t.GaveUp = true; Log.Write(t.Name + ": couldn't write"); continue; }
                    t.Write = t.WriteFor(at);
                }
                uint old;
                VirtualProtectEx(h, new IntPtr(t.Address), new UIntPtr((uint)t.Write.Length), 0x40 /* EXECUTE_READWRITE */, out old);
                bool ok = WriteProcessMemory(h, new IntPtr(t.Address), t.Write, t.Write.Length, out n);
                VirtualProtectEx(h, new IntPtr(t.Address), new UIntPtr((uint)t.Write.Length), old, out old);
                FlushInstructionCache(h, new IntPtr(t.Address), new UIntPtr((uint)t.Write.Length));
                t.Applied = ok;
                if (!ok) t.GaveUp = true;
                Log.Write(t.Name + (ok ? ": applied at 0x" + t.Address.ToString("X") + (live ? " (after start)" : "") : ": couldn't write (error " + Marshal.GetLastWin32Error() + ")"));
            }
        }

        // For a game already running: try what's left again (a packed .exe has unpacked by now)
        public static void Retry(Process p, IList<Tweak> tweaks, bool lastTry)
        {
            try { if (!p.HasExited) ApplyAll(p.Handle, tweaks, true, lastTry); } catch { }
        }

        // GTA III's Miles Sound System loads DirectSound by its full System32 path, so DSOAL's dsound.dll in the game
        // folder was never used (log: "C:\WINDOWS\SYSTEM32\DSOUND.DLL"; .local redirection is ignored on Windows 11).
        // So, with Better audio on: the game is held at its entry point (after Windows has loaded its DLLs, before any of
        // the game's code runs: a few bytes there jump to a wait loop), then the game's own NTDLL!LdrLoadDll
        // gets a hook (see HookDsound) in its hot-patch space: any "...\dsound.dll" is loaded from the
        // game folder instead (DSOAL). Then the entry point is put back and the game goes on. Nothing on disk changes.
        sealed class DsGate { public uint Mem, Ep; public byte[] Orig; public string Dsoal; public int PathBytes; }

        static bool WriteCode(IntPtr h, uint at, byte[] b)
        {
            uint old; IntPtr n;
            VirtualProtectEx(h, new IntPtr(at), new UIntPtr((uint)b.Length), 0x40, out old);
            bool ok = WriteProcessMemory(h, new IntPtr(at), b, b.Length, out n);
            VirtualProtectEx(h, new IntPtr(at), new UIntPtr((uint)b.Length), old, out old);
            FlushInstructionCache(h, new IntPtr(at), new UIntPtr((uint)b.Length));
            return ok;
        }

        static byte[] ReadAt(IntPtr h, uint at, int size) { var b = new byte[size]; IntPtr n; return ReadProcessMemory(h, new IntPtr(at), b, size, out n) ? b : null; }

        static DsGate ArmGate(IntPtr h, string dsoal)
        {
            uint baseAddr = ImageBase(h);
            var head = ReadAt(h, baseAddr, 0x1000);
            if (head == null || head[0] != 'M' || head[1] != 'Z') { Log.Write("Audio: the game's .exe can't be read at 0x" + baseAddr.ToString("X") + " (error " + Marshal.GetLastWin32Error() + ")"); return null; }
            int pe = BitConverter.ToInt32(head, 0x3C);
            if (pe <= 0 || pe > 0xF00) { Log.Write("Audio: the game's .exe has its PE header at 0x" + pe.ToString("X")); return null; }
            uint ep = baseAddr + BitConverter.ToUInt32(head, pe + 0x28);
            var orig = ReadAt(h, ep, 5);
            var path = Encoding.Unicode.GetBytes(dsoal + "\0");
            if (orig == null || path.Length > 0xE00) return null;
            var mem = VirtualAllocEx(h, IntPtr.Zero, new UIntPtr(0x1000), 0x3000, 0x40);
            if (mem == IntPtr.Zero) return null;
            uint m = (uint)mem.ToInt64();
            // m+0: reached, m+1: go. At m+0x10: mov byte [reached],1 / wait: pause / cmp byte [go],0 / je wait / jmp entry
            var c = new List<byte> { 0xC6, 0x05 }; c.AddRange(BitConverter.GetBytes(m)); c.Add(1);
            c.AddRange(new byte[] { 0xF3, 0x90, 0x80, 0x3D }); c.AddRange(BitConverter.GetBytes(m + 1)); c.AddRange(new byte[] { 0x00, 0x74, 0xF5 });
            c.Add(0xE9); c.AddRange(Rel(m + 0x10 + (uint)c.Count - 1, ep));
            IntPtr n;
            if (!WriteProcessMemory(h, new IntPtr(m + 0x10), c.ToArray(), c.Count, out n)) return null;
            // the "\dsound.dll" to look for (each character OR 0x20, as the hook compares) and DSOAL's full path
            var tail = Encoding.Unicode.GetBytes("dsound.dll").Select(x => x == 0 ? (byte)0 : (byte)(x | 0x20)).ToArray();
            WriteProcessMemory(h, new IntPtr(m + 0x100), tail, tail.Length, out n);
            WriteProcessMemory(h, new IntPtr(m + 0x120), path, path.Length, out n);
            var jmp = new List<byte> { 0xE9 }; jmp.AddRange(Rel(ep, m + 0x10));
            if (!WriteCode(h, ep, jmp.ToArray())) return null;
            return new DsGate { Mem = m, Ep = ep, Orig = orig, Dsoal = dsoal, PathBytes = path.Length };
        }

        // Waits (up to 15 s) for the game to reach its entry point, hooks LdrLoadDll, then lets it go on
        static void FinishGate(IntPtr h, DsGate g)
        {
            bool reached = false;
            var until = DateTime.Now.AddSeconds(15);
            while (DateTime.Now < until)
            {
                var f = ReadAt(h, g.Mem, 1);
                if (f == null) break;
                if (f[0] == 1) { reached = true; break; }
                Thread.Sleep(2);
            }
            try
            {
                if (!reached) Log.Write("Audio: the game didn't reach its start point in time; DirectSound not redirected");
                else
                {
                    // what was loaded before any game code ran (by Windows, for the .exe's and its DLLs' imports and DllMains)
                    var early = ModulePaths(h).Where(x => Regex.IsMatch(Path.GetFileName(x), @"^(dsound|mss32|dsoal-aldrv|d3d8|d3d9|dxwrapper|eax.*)\.dll$", RegexOptions.IgnoreCase)).ToList();
                    Log.Write("Audio: at the game's start: " + (early.Count == 0 ? "none of dsound/mss32/d3d8/d3d9 loaded" : string.Join(", ", early)));
                    HookDsound(h, g);
                }
            }
            catch (Exception e) { Log.Write("Audio: DirectSound not redirected: " + e.Message); }
            // Put the entry point back, unless something else has changed those bytes meanwhile (then theirs stay)
            var now = ReadAt(h, g.Ep, 5);
            var ours = new List<byte> { 0xE9 }; ours.AddRange(Rel(g.Ep, g.Mem + 0x10));
            if (now != null && now.SequenceEqual(ours)) WriteCode(h, g.Ep, g.Orig);
            else if (now != null) Log.Write("Audio: the game's start code was changed by another mod meanwhile; left as it is");
            IntPtr n; WriteProcessMemory(h, new IntPtr(g.Mem + 1), new byte[] { 1 }, 1, out n);
        }

        // The hook sits in the game's own (32-bit) NTDLL!LdrLoadDll(path, flags, UNICODE_STRING* name, handle*), which every
        // DLL load ends in. (v0.16.7-0.16.10 hooked KERNELBASE!LoadLibraryExW: DSOAL got loaded, but mss32's own load of
        // System32 DSOUND.DLL went past it, and the game kept using that one: DSOAL never saw DirectSoundCreate.)
        // A name that is "dsound.dll" or ends in "\dsound.dll" or "/dsound.dll" (any case) is swapped for a UNICODE_STRING
        // with DSOAL's full path. Full paths alone (v0.16.11) weren't enough: the System32 copy also came in by its bare
        // name with a system-only search. OpenAL Soft must then never use its DirectSound backend (ALSOFT_DRIVERS=wasapi).
        static void HookDsound(IntPtr h, DsGate g)
        {
            var nt = Module(h, "ntdll.dll");
            if (nt == null) { Log.Write("Audio: NTDLL not found; DirectSound not redirected"); return; }
            uint f = GameTweaks.Export(nt, "LdrLoadDll");
            if (f == 0 || !nt.Has(f - 5, 7)) { Log.Write("Audio: LdrLoadDll not found; DirectSound not redirected"); return; }
            var pad = nt.At(f - 5, 5); var head = nt.At(f, 2);
            if (head[0] != 0x8B || head[1] != 0xFF || pad.Any(x => x != 0xCC && x != 0x90))
            { Log.Write("Audio: LdrLoadDll has no hot-patch space (" + BitConverter.ToString(nt.At(f - 5, 7)) + "); DirectSound not redirected"); return; }
            uint hook = g.Mem + 0x40, tail = g.Mem + 0x100, ustr = g.Mem + 0x118, path = g.Mem + 0x120;
            IntPtr n;
            // UNICODE_STRING { Length (bytes, no terminator), MaximumLength, Buffer }
            var us = new List<byte>(); us.AddRange(BitConverter.GetBytes((ushort)(g.PathBytes - 2))); us.AddRange(BitConverter.GetBytes((ushort)g.PathBytes)); us.AddRange(BitConverter.GetBytes(path));
            if (!WriteProcessMemory(h, new IntPtr(ustr), us.ToArray(), us.Count, out n)) { Log.Write("Audio: couldn't write the DirectSound hook"); return; }
            // push esi / push edi / mov eax,[esp+14h] (name) / test / jz done / movzx ecx,word [eax] (length, bytes) / cmp ecx,20 / jb done
            // (length >= 20) / mov esi,[eax+4] (buffer) / test / jz done / lea edi,[esi+ecx-20] (last 10 characters)
            // cmp ecx,20 / je compare (the bare name) / movzx eax,word [edi-2] / cmp ax,'\\' / je compare / cmp ax,'/' / jne done
            var c = new List<byte>(Hex("56 57 8B 44 24 14 85 C0 74 4B 0F B7 08 83 F9 14 72 43 8B 70 04 85 F6 74 3C 8D 7C 0E EC 83 F9 14 74 10 0F B7 47 FE 66 3D 5C 00 74 06 66 3D 2F 00 75 23 33 C9"));
            // L2: movzx eax,word [edi+ecx*2] / or eax,20h / movzx edx,word [tail+ecx*2] / cmp / jne done / inc ecx / cmp ecx,10 / jb L2
            c.AddRange(Hex("0F B7 04 4F 83 C8 20 0F B7 14 4D")); c.AddRange(BitConverter.GetBytes(tail));
            c.AddRange(Hex("3B C2 75 0E 41 83 F9 0A 72 E7"));
            // mov dword [esp+14h], DSOAL's UNICODE_STRING
            c.AddRange(Hex("C7 44 24 14")); c.AddRange(BitConverter.GetBytes(ustr));
            // done: pop edi / pop esi / jmp LdrLoadDll+2
            c.AddRange(Hex("5F 5E E9")); c.AddRange(Rel(hook + (uint)c.Count - 1, f + 2));
            if (!WriteProcessMemory(h, new IntPtr(hook), c.ToArray(), c.Count, out n)) { Log.Write("Audio: couldn't write the DirectSound hook"); return; }
            var jmp = new List<byte> { 0xE9 }; jmp.AddRange(Rel(f - 5, hook));
            if (!WriteCode(h, f - 5, jmp.ToArray()) || !WriteCode(h, f, new byte[] { 0xEB, 0xF9 })) { Log.Write("Audio: couldn't hook LdrLoadDll"); return; }
            Log.Write("Audio: DirectSound loads go to " + g.Dsoal + " (LdrLoadDll at 0x" + f.ToString("X") + ")");
        }

        [DllImport("winmm.dll")] private static extern uint timeBeginPeriod(uint ms);
        [DllImport("winmm.dll")] private static extern uint timeEndPeriod(uint ms);

        // Keep actions marked Fast, about every millisecond on their own thread while the game runs: the menu's Resolution
        // row showed another mode for a frame when scrolled (owner, v0.16.16), 50 ms was slower than the game's frames
        public static void KeepFast(Process p, IList<Tweak> tweaks)
        {
            if (p == null || !tweaks.Any(t => t.Fast)) return;
            var th = new Thread(() =>
            {
                timeBeginPeriod(1);
                try
                {
                    while (!p.HasExited)
                    {
                        foreach (var t in tweaks)
                            if (t.Fast && t.Applied && t.Keep != null) { try { t.Keep(p); } catch { } }
                        Thread.Sleep(1);
                    }
                }
                catch { }
                finally { timeEndPeriod(1); }
            }) { IsBackground = true, Priority = ThreadPriority.AboveNormal, Name = "Fast keep" };
            th.Start();
        }

        public static Process Start(string exe, string dir, IList<Tweak> tweaks, string dsoal = null)
        {
            if (tweaks == null || tweaks.Count == 0)
                return Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = dir, UseShellExecute = true });
            var si = new STARTUPINFO { cb = Marshal.SizeOf(typeof(STARTUPINFO)) };
            PROCESS_INFORMATION pi;
            if (!CreateProcess(exe, "\"" + exe + "\"", IntPtr.Zero, IntPtr.Zero, false, 0x4 /* CREATE_SUSPENDED */, IntPtr.Zero, dir, ref si, out pi))
            {
                Log.Write("Couldn't start paused (error " + Marshal.GetLastWin32Error() + "); starting normally, changes applied once it runs");
                return Process.Start(new ProcessStartInfo(exe) { WorkingDirectory = dir, UseShellExecute = true });
            }
            Process proc = null;
            DsGate gate = null;
            try
            {
                proc = Process.GetProcessById(pi.dwProcessId);
                var keep = proc.Handle;   // hold a handle so the exit code stays readable
                ApplyAll(pi.hProcess, tweaks, false, false);
                if (dsoal != null) { try { gate = ArmGate(pi.hProcess, dsoal); } catch (Exception e) { Log.Write("Audio: " + e.Message); } if (gate == null) Log.Write("Audio: couldn't hold the game at its start; DirectSound not redirected"); }
            }
            catch (Exception e) { Log.Write("Tweaks: " + e.Message); }
            finally
            {
                ResumeThread(pi.hThread);
                if (gate != null) FinishGate(pi.hProcess, gate);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
            return proc;
        }
    }

    // In-memory changes per game. Each one is found by the game's own code, so it works on any .exe
    // with that code; data addresses are read out of the instructions that use them.
    public static class GameTweaks
    {
        static readonly byte[] One = BitConverter.GetBytes(1.0f);

        public static List<Launch.Tweak> For(string key, int cityLife, string dir)
        {
            var list = new List<Launch.Tweak>();
            if (key == "gtasa")
            {
                // CPostEffects::m_SpeedFX (read after the radial blur call) = true, next to m_SpeedFXAlpha = 36
                var blur = new Launch.Tweak { Name = "Speed blur off", Write = new byte[] { 0 } };
                blur.Locate = img =>
                {
                    uint m = img.One("68 00 00 80 3F E8 ?? ?? ?? ?? 83 C4 04 A0 ?? ?? ?? ?? 84 C0 0F 84");
                    if (m == 0) return false;
                    uint a = img.U32(m + 14);
                    return img.Has(a, 8) && img.Data[a - img.Base] == 1 && img.U32(a + 4) == 36 && Set(blur, a);
                };
                list.Add(blur);
                if (cityLife > 0)
                {
                    float mult = cityLife == 1 ? 1.5f : 2.0f;
                    // CPopulation::PedDensityMultiplier and CCarCtrl::CarDensityMultiplier, both reset to 1.0 together
                    const string reset = "3A C3 C7 05 ?? ?? ?? ?? 00 00 80 3F C7 05 ?? ?? ?? ?? 00 00 80 3F 74";
                    list.Add(Density("Pedestrians x" + mult, reset, 4, mult));
                    list.Add(Density("Traffic x" + mult, reset, 14, mult));
                }
            }
            else if (cityLife > 0)
            {
                // III/VC: CCarCtrl::CarDensityMultiplier, found by Project2DFX's own pattern ("fmul [CarDensityMultiplier] /
                // fmul [...] / fild [...]"); the first match whose value is still 1.0. Kept while the game runs, like SA's.
                float mult = cityLife == 1 ? 1.5f : 2.0f;
                var t = new Launch.Tweak { Name = "Traffic x" + mult, Write = BitConverter.GetBytes(mult) };
                string pat = key == "gta3" ? "D8 0D ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DB 05 ?? ?? ?? ?? DE D9" : "D8 0D ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DB 05";
                t.Locate = img =>
                {
                    foreach (var m in img.Find(pat))
                    {
                        uint a = img.U32(m + 2);
                        if (img.Has(a, 4) && img.At(a, 4).SequenceEqual(One)) return Set(t, a);
                    }
                    return false;
                };
                list.Add(t);
            }
            list.AddRange(FrameLimiter(key));
            // NearClip() (v0.16.28-29) is not used: changing the near plane broke the round radar mask in III (owner, v0.16.29:
            // the map drawn as a square). Kept for reference; the real fix for distant depth precision is reverse-Z.
            return list;
        }

        // Distant z-fighting (rocks, bridge sections far away, worse from the El railroad; owner videos v0.16.24-27, with
        // Detailed distance on or off and a 24-bit depth buffer): the game pulls the camera's near clip plane in when
        // something is next to the camera (railings, walls); depth precision far away scales with that distance, so distant
        // surfaces start to fight. RwCameraSetNearClipPlane (RenderWare 3.x: "fld [esp+8] / push esi / mov esi,[esp+8] /
        // push esi / fstp [esi+80h]", the Widescreen Fix's own pattern for it) gets a floor of 0.5 m (the game's normal
        // near plane is 0.9, unchanged). Its first five bytes jump to a cave that loads max(value, 0.5) instead and also
        // keeps the lowest value asked for, which the launcher logs ("Near clip: the game asked for ...").
        const float NearFloor = 0.5f;
        static Launch.Tweak NearClip()
        {
            var t = new Launch.Tweak { Name = "Near clip floor " + NearFloor.ToString("0.0", System.Globalization.CultureInfo.InvariantCulture) + " m", Late = true };
            uint func = 0, cave = 0;
            float logged = float.MaxValue;   // the first value is logged too (the normal near plane)
            t.Locate = img =>
            {
                uint m = img.One("D9 44 24 08 56 8B 74 24 08 56 D9 9E 80 00 00 00");
                if (m == 0) return false;
                func = m;
                return Set(t, m);
            };
            t.Cave = at =>
            {
                cave = at;
                uint tmp = at, min = at + 4, code = at + 8;
                var c = new List<byte>();
                c.AddRange(BitConverter.GetBytes(0f));                                      // tmp
                c.AddRange(BitConverter.GetBytes(float.MaxValue));                          // lowest value asked for
                c.AddRange(new byte[] { 0x8B, 0x44, 0x24, 0x08 });                          // mov eax, [esp+8]
                c.AddRange(new byte[] { 0x3B, 0x05 }); c.AddRange(BitConverter.GetBytes(min));   // cmp eax, [min]
                c.AddRange(new byte[] { 0x7D, 0x05 });                                      // jge +5
                c.Add(0xA3); c.AddRange(BitConverter.GetBytes(min));                        // mov [min], eax
                byte[] floor = BitConverter.GetBytes(NearFloor);
                c.Add(0x3D); c.AddRange(floor);                                             // cmp eax, floor (positive floats compare as ints)
                c.AddRange(new byte[] { 0x7D, 0x05 });                                      // jge +5
                c.Add(0xB8); c.AddRange(floor);                                             // mov eax, floor
                c.Add(0xA3); c.AddRange(BitConverter.GetBytes(tmp));                        // mov [tmp], eax
                c.AddRange(new byte[] { 0xD9, 0x05 }); c.AddRange(BitConverter.GetBytes(tmp));   // fld dword [tmp]
                c.Add(0x56);                                                                // push esi (moved here)
                c.Add(0xE9); c.AddRange(Launch.Rel(at + (uint)c.Count - 1, func + 5));      // back to "mov esi,[esp+8]"
                return c.ToArray();
            };
            t.WriteFor = at => { var w = new List<byte> { 0xE9 }; w.AddRange(Launch.Rel(func, at + 8)); return w.ToArray(); };
            t.Keep = p =>
            {
                var b = Launch.Peek(p, cave + 4, 4);
                if (b == null) return;
                float v = BitConverter.ToSingle(b, 0);
                if (v < float.MaxValue && v < logged * 0.9f)
                {
                    logged = v;
                    Log.Write("Near clip: the game asked for " + v.ToString("0.00", System.Globalization.CultureInfo.InvariantCulture) + " m" + (v < NearFloor ? ", kept at " + NearFloor.ToString("0.0", System.Globalization.CultureInfo.InvariantCulture) + " m" : ""));
                }
            };
            return t;
        }

        static bool Set(Launch.Tweak t, uint a) { t.Address = a; return true; }

        // A function exported by a loaded module, by name; 0 when it has none
        internal static uint Export(GameImage m, string want)
        {
            uint pe = m.Base + m.U32(m.Base + 0x3C);
            if (!m.Has(pe, 0x80)) return 0;
            uint dir = m.Base + m.U32(pe + 0x78);
            if (dir == m.Base || !m.Has(dir, 0x28)) return 0;
            uint count = m.U32(dir + 0x18), funcs = m.Base + m.U32(dir + 0x1C), names = m.Base + m.U32(dir + 0x20), ords = m.Base + m.U32(dir + 0x24);
            if (count > 4096 || !m.Has(names, (int)count * 4) || !m.Has(ords, (int)count * 2)) return 0;
            for (uint i = 0; i < count; i++)
            {
                uint s = m.Base + m.U32(names + i * 4);
                if (!m.Has(s, 1) || CString(m, s) != want) continue;
                int ord = BitConverter.ToUInt16(m.Data, (int)(ords + i * 2 - m.Base));
                if (!m.Has(funcs + (uint)ord * 4, 4)) return 0;
                uint f = m.Base + m.U32(funcs + (uint)ord * 4);
                return m.Has(f, 1) ? f : 0;
            }
            return 0;
        }

        internal static string CString(GameImage m, uint a)
        {
            int start = (int)(a - m.Base), end = start;
            while (end < m.Data.Length && end - start < 64 && m.Data[end] != 0) end++;
            if (end >= m.Data.Length || m.Data[end] != 0) return null;
            return Encoding.ASCII.GetString(m.Data, start, end - start);
        }

        static Launch.Tweak Density(string name, string pattern, uint at, float mult)
        {
            var t = new Launch.Tweak { Name = name, Write = BitConverter.GetBytes(mult) };
            t.Locate = img =>
            {
                uint m = img.One(pattern);
                if (m == 0) return false;
                uint a = img.U32(m + at);
                return img.Has(a, 4) && img.At(a, 4).SequenceEqual(One) && Set(t, a);
            };
            return t;
        }

        // Code changes wait until the game window is up: the mods (SilentPatch, Widescreen Fix...) check and hook
        // the game's code as it starts, and must see it unchanged. If a mod changed these spots, the pattern no longer
        // matches and the change is skipped.
        // The in-game Frame Limiter stays on: its menu switch can no longer turn it off (greyed out in San Andreas),
        // and the launcher keeps the setting on while the game runs (the saved settings load after start).
        static List<Launch.Tweak> FrameLimiter(string key)
        {
            // All three Widescreen Fixes (FusionFix code) take over the Frame Limiter while the game starts: its value becomes
            // a step of their own limiter (0 off, 1 = 30 FPS, 2 = 40 FPS ...), so 1 is still 30; the option handler is NOPed
            // with a jump to their step code over the first five bytes; the main loop's own check is skipped. So:
            // the flag is found before any mod has started (data only) and held at 1; the lock only ever matches the
            // hooked handler and takes that jump out. The unhooked code is never changed: the fix looks for it at start.
            var list = new List<Launch.Tweak>();
            var keep = new Launch.Tweak { Name = "Frame limiter kept on", Write = new byte[] { 1 } };
            var lockT = new Launch.Tweak { Name = "Frame limiter locked", Late = true };
            if (key == "gtasa")
            {
                keep.Locate = img =>
                {
                    uint f = SaFrameLimiterFlag(img);
                    if (f == 0) return false;
                    keep.Hold = f;
                    return Set(keep, f);
                };
                // "mov al,[esi+4Ch] / test / setz / mov ecx,esi / mov [esi+4Ch],al" hooked: the jump becomes
                // "mov ecx, esi" (what the fix's code also does, for the SaveSettings call after it)
                lockT.Write = Launch.Hex("8BCE909090");
                lockT.Locate = img =>
                {
                    uint m = img.One("E9 ?? ?? ?? ?? 90 90 90 90 90 90 90 90 E8 ?? ?? ?? ?? 5F 5E 8A C3");
                    return m != 0 && Set(lockT, m);
                };
            }
            else
            {
                // The main loop's "if (m_PrefsFrameLimiter)" (same code in III and Vice City); the fix turns its jz into jmp
                keep.Locate = img =>
                {
                    uint f = img.One("80 3D ?? ?? ?? ?? 00 ?? ?? DB 05 ?? ?? ?? ?? D8 3D");
                    if (f == 0) return false;
                    uint a = img.U32(f + 2);
                    if (!img.Has(a, 1)) return false;
                    keep.Hold = a;
                    return Set(keep, a);
                };
                lockT.Write = Launch.Hex("9090909090");
                lockT.Locate = img =>
                {
                    // VC: "xor eax,eax / cmp byte [ebx+25h],0 / jnz / inc eax / mov [ebx+25h],al" (12 bytes) hooked, before "jmp short; xor eax,eax; cmp byte [...]"
                    // III: its "mov [m_PrefsFrameLimiter], al" hooked (the fix's step code there changes nothing, but the store is gone too)
                    uint m = key == "gtavc"
                        ? img.One("E9 ?? ?? ?? ?? 90 90 90 90 90 90 90 EB ?? 31 C0 80 3D")
                        : img.One("E9 ?? ?? ?? ?? 6A 00 68 98 00 00 00 E8 ?? ?? ?? ?? 89 D9 E8 ?? ?? ?? ?? E9 78 02 00 00");
                    return m != 0 && Set(lockT, m);
                };
            }
            list.Add(keep);
            list.Add(lockT);
            if (key == "gtasa")
            {
                // DrawStandardMenus, Frame Limiter row: show "ON" in the game's own greyed-out colour (as Mip Mapping does in-game);
                // the Widescreen Fix then shows its "30 FPS" in place of "ON"
                var grey = new Launch.Tweak { Name = "Frame limiter greyed out", Late = true };
                uint text = 0, on = 0, get = 0, greyed = 0, row = 0;
                grey.Locate = img =>
                {
                    uint m = img.One(SaLimiterRow);
                    if (m == 0) return false;
                    text = img.U32(m + 0x11);                                   // TheText
                    on = img.U32(m + 0x18);                                     // "FEM_ON"
                    get = unchecked(m + 0x23 + 5 + img.U32(m + 0x24));          // CText::Get
                    greyed = m + 0x38;                                          // sets the greyed-out colour
                    row = m;
                    return img.Has(get, 1) && Set(grey, m);
                };
                grey.Cave = at =>
                {
                    var c = new List<byte> { 0xB9 }; c.AddRange(BitConverter.GetBytes(text));        // mov ecx, TheText
                    c.Add(0x68); c.AddRange(BitConverter.GetBytes(on));                              // push "FEM_ON"
                    c.Add(0xE8); c.AddRange(Launch.Rel(at + (uint)c.Count - 1, get));                // call CText::Get
                    c.AddRange(new byte[] { 0x8B, 0xF0 });                                           // mov esi, eax
                    c.Add(0xE9); c.AddRange(Launch.Rel(at + (uint)c.Count - 1, greyed));             // jmp to the greyed colour
                    return c.ToArray();
                };
                grey.WriteFor = at => new byte[] { 0xE9 }.Concat(Launch.Rel(grey.Address, at)).Concat(new byte[] { 0x90, 0x90, 0x90 }).ToArray();
                list.Add(grey);
                list.Add(SaResolutionGrey(() => row));
            }
            if (key != "gta3") list.Add(ResolutionLock(key));
            return list;
        }

        // DrawStandardMenus: the Frame Limiter row's case, followed by Mip Mapping's (with the greyed-out colour)
        const string SaLimiterRow = "8A 45 4C E9 ?? ?? ?? ?? 8A 85 C4 00 00 00 84 C0 B9 ?? ?? ?? ?? 74 07 68 ?? ?? ?? ?? EB 05 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B F0 8A 85 E9 00 00 00 84 C0 0F 85 ?? ?? ?? ?? 68 FF 00 00 00 6A 2F 6A 1E 6A 0E";

        // San Andreas' m_bPrefsFrameLimiter, from two places that must agree when both are there:
        // - the main loop's "cmp [m_bPrefsFrameLimiter], bl / jnz / cmp [CReplay::Mode], 1 / jz / mov ecx, AudioEngine"
        //   (the Widescreen Fix NOPs that jnz, so the jump is a wildcard);
        // - FrontEndMenuManager (the Widescreen Fix's own way to find it) + 0x4C.
        static uint SaFrameLimiterFlag(GameImage img)
        {
            uint loop = 0, menu = 0;
            uint f = img.One("38 1D ?? ?? ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 01 74 ?? B9");
            if (f != 0) loop = img.U32(f + 2);
            var managers = img.Find("B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 6A 01 E8 ?? ?? ?? ?? 83 C4 04 E8 ?? ?? ?? ?? C6 46 ?? ?? A1 ?? ?? ?? ?? 83 C5 14 47 83 C3 2C")
                .Select(h => img.U32(h + 1)).Distinct().ToList();
            if (managers.Count == 1) menu = managers[0] + 0x4C;
            if (loop != 0 && menu != 0 && loop != menu) { Log.Write("Frame limiter: the main loop and the menu give different addresses"); return 0; }
            uint flag = loop != 0 ? loop : menu;
            return flag != 0 && img.Has(flag, 1) ? flag : 0;
        }

        // Resolution: the game starts at the desktop resolution (San Andreas: see SaSettings), and the menu's Resolution row
        // can't pick another one: its shown choice (m_nDisplayVideoMode) is put back to the one in use (m_nPrefsVideoMode)
        // every 50 ms, so Enter never has a different mode to switch to.
        // FrontEndMenuManager comes from the frame limiter flag (SA +0x4C, VC +0x25); offsets from the Widescreen Fix's
        // CMenuManager layout (SA 0xD4/0xD8, VC 0x5C/0x60). III's layout isn't known yet: not changed there.
        static Launch.Tweak ResolutionLock(string key)
        {
            var t = new Launch.Tweak { Name = "Resolution locked", Fast = true };
            uint prefs = 0;
            t.Locate = img =>
            {
                uint fem;
                if (key == "gtasa")
                {
                    uint f = SaFrameLimiterFlag(img);
                    if (f == 0) return false;
                    fem = f - 0x4C;
                    prefs = fem + 0xD4;
                }
                else if (key == "gtavc")
                {
                    uint f = img.One("80 3D ?? ?? ?? ?? 00 ?? ?? DB 05 ?? ?? ?? ?? D8 3D");
                    var managers = img.Find("B9 ?? ?? ?? ?? 6A 01 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8").Select(h => img.U32(h + 1)).Distinct().ToList();
                    if (f == 0 || managers.Count != 1 || img.U32(f + 2) != managers[0] + 0x25) return false;
                    fem = managers[0];
                    prefs = fem + 0x5C;
                }
                else return false;
                if (!img.Has(prefs, 8)) return false;
                t.Address = prefs;
                return true;
            };
            t.Keep = p =>
            {
                var b = Launch.Peek(p, prefs, 8);
                if (b == null) return;
                int inUse = BitConverter.ToInt32(b, 0), shown = BitConverter.ToInt32(b, 4);
                if (inUse > 0 && inUse < 4096 && shown != inUse) Launch.Poke(p, prefs + 4, BitConverter.GetBytes(inUse));
            };
            return t;
        }

        // San Andreas' Resolution row drawn in the greyed-out colour. DrawStandardMenus switches on (action - 24) through a
        // jump table: the table is the one whose Frame Limiter entry (action 24) is that row's code found above; the
        // Resolution entry (action 56) is pointed at a few bytes that set the grey colour (copied from Mip Mapping's,
        // calls relocated) and then go on to the row's own code. Anything unexpected: not changed.
        static Launch.Tweak SaResolutionGrey(Func<uint> limiterRow)
        {
            var t = new Launch.Tweak { Name = "Resolution greyed out", Late = true };
            uint original = 0, colour = 0, ctor = 0, setColor = 0; int leaLen = 0; byte[] lea = null;
            t.Locate = img =>
            {
                uint row = limiterRow();
                if (row == 0) row = img.One(SaLimiterRow);
                if (row == 0) return false;
                // the grey colour code after Mip Mapping's row: push 255,47,30,14 / lea ecx,[esp+x] / call CRGBA / push eax / call SetColor / add esp,4
                colour = row + 0x38;
                uint p = colour + 11;
                if (!img.Has(p, 32)) return false;
                if (img.Data[p - img.Base] == 0x8D && img.Data[p - img.Base + 1] == 0x4C && img.Data[p - img.Base + 2] == 0x24) leaLen = 4;
                else if (img.Data[p - img.Base] == 0x8D && img.Data[p - img.Base + 1] == 0x8C && img.Data[p - img.Base + 2] == 0x24) leaLen = 7;
                else return false;
                lea = img.At(p, leaLen);
                p += (uint)leaLen;
                if (img.Data[p - img.Base] != 0xE8) return false;
                ctor = unchecked(p + 5 + img.U32(p + 1)); p += 5;
                if (img.Data[p - img.Base] != 0x50 || img.Data[p - img.Base + 1] != 0xE8) return false;
                setColor = unchecked(p + 6 + img.U32(p + 2)); p += 6;
                if (!img.At(p, 3).SequenceEqual(new byte[] { 0x83, 0xC4, 0x04 })) return false;
                if (!img.Has(ctor, 1) || !img.Has(setColor, 1)) return false;

                // the switch: "... ja default / [movzx eax, byte [eax+index]] / jmp [table+eax*4]"
                uint entry = 0;
                foreach (uint d in img.Find("0F 87 ?? ?? ?? ?? FF 24 85"))
                {
                    uint table = img.U32(d + 9);
                    if (img.Has(table, 0x2A * 4) && img.U32(table) == row) { if (entry != 0) return false; entry = table + 0x20 * 4; }
                }
                foreach (uint d in img.Find("0F 87 ?? ?? ?? ?? 0F B6 80 ?? ?? ?? ?? FF 24 85"))
                {
                    uint index = img.U32(d + 9), table = img.U32(d + 16);
                    if (!img.Has(index, 0x2A) || !img.Has(table, 4)) continue;
                    var idx = img.At(index, 0x2A);
                    if (!img.Has(table + idx.Max() * 4u, 4) || img.U32(table + idx[0] * 4u) != row) continue;
                    if (idx.Count(x => x == idx[0x20]) != 1) return false;   // shared with other rows: leave it
                    if (entry != 0) return false;
                    entry = table + idx[0x20] * 4u;
                }
                if (entry == 0) return false;
                original = img.U32(entry);
                if (!img.Has(original, 1)) return false;
                t.Address = entry;
                return true;
            };
            t.Cave = at =>
            {
                var c = new List<byte>(Launch.Hex("68FF0000006A2F6A1E6A0E"));
                c.AddRange(lea);
                c.Add(0xE8); c.AddRange(Launch.Rel(at + (uint)c.Count - 1, ctor));
                c.Add(0x50);
                c.Add(0xE8); c.AddRange(Launch.Rel(at + (uint)c.Count - 1, setColor));
                c.AddRange(new byte[] { 0x83, 0xC4, 0x04 });
                c.Add(0xE9); c.AddRange(Launch.Rel(at + (uint)c.Count - 1, original));
                return c.ToArray();
            };
            t.WriteFor = at => BitConverter.GetBytes(at);
            return t;
        }
    }

    // San Andreas' gta_sa.set (Documents), edited before each launch, only when its whole layout checks out
    // (CMenuManager::Load/SaveSettings): version 6, the key bindings (4 controller types x N actions x
    // {action id, key, order}), then the menu settings with their 'T', 0x1D and '_' markers.
    // - Every launch: video mode 0 = "none saved", so the game takes its default mode, which the Widescreen Fix makes
    //   the desktop resolution (32-bit, best refresh rate); Frame Limiter on.
    // - Once per install (cte-defaults.txt in the game folder): Brightness 192 (8 of 16 steps); Sprint on Left Shift
    //   and Jump on Space when they are still the PC defaults the other way round.
    // A game that hasn't saved its settings yet has no file: the game's defaults apply until it has one.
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
                    // not saved yet (new install or deleted): the once-only defaults apply when the game has written it
                    try { File.Delete(Path.Combine(gameDir, "cte-defaults.txt")); } catch { }
                    return;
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

                string marker = Path.Combine(gameDir, "cte-defaults.txt");
                var done = new HashSet<string>(File.Exists(marker) ? File.ReadAllLines(marker) : new string[0]);
                if (!done.Contains("brightness"))
                {
                    Put(d, bri, 192); changed = true; done.Add("brightness"); notes.Add("brightness 8/16 (once)");
                }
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
                if (changed) File.WriteAllBytes(path, d);
                File.WriteAllLines(marker, done);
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
    // - Once per install (cte-defaults.txt, cleared when the file is new): music and sound effects at full (127),
    //   brightness at the middle step (256), Sprint on Left Shift and Jump on Space (III binds Sprint to Right Shift only).
    // - No settings file yet: a complete default one (assets/defaults) is written first, so the first start already has them.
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
        static readonly Layout Vc = new Layout { File = "gta_vc.set", Size = 1748, Head = 4, Actions = 44, Filler = 50, Sfx = 58, Music = 59, Bright = 65, Trails = 66, Lod = 67, Vsync = -1, Limiter = 73, Video = 74 };
        const int Jump = 11, Sprint = 12, LShift = 1046, Space = 0x20, NoKey = 1056;

        public static void Prepare(GameDef g, string userFolder, string gameDir)
        {
            var l = g.Key == "gta3" ? Iii : g.Key == "gtavc" ? Vc : null;
            if (l == null) return;
            string path = Path.Combine(userFolder, l.File);
            try
            {
                string marker = Path.Combine(gameDir, "cte-defaults.txt");
                if (!File.Exists(path))
                {
                    Directory.CreateDirectory(userFolder);
                    using (var st = typeof(ClassicSettings).Assembly.GetManifestResourceStream("defaults." + l.File))
                    using (var m = new MemoryStream()) { st.CopyTo(m); File.WriteAllBytes(path, ToText(m.ToArray())); }
                    try { File.Delete(marker); } catch { }   // a new file: the once-only defaults apply to it again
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
                put(l.Trails, (byte)(sharp ? 1 : 0), sharp ? "trails on (Sharptrails: PS2 colour, no blur)" : "trails off");

                var done = new HashSet<string>(File.Exists(marker) ? File.ReadAllLines(marker) : new string[0]);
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
                // brightness is read as one byte into its default of 256: 0 here is 256, the middle of 0..511
                if (done.Add("brightness")) put(l.Bright, 0, "brightness 8/16 (once)");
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
                if (notes.Count > 0) File.WriteAllBytes(path, ToText(d));
                File.WriteAllLines(marker, done);
                if (notes.Count > 0) Log.Write("Set in " + l.File + ": " + string.Join(", ", notes));
                // The chosen "Audio hardware" (Miles 3D provider, an index into the game's own list): logged only, to
                // learn which index is "Creative Labs EAX 3" with DSOAL before making it the default (open #2)
                Log.Write(l.File + ": audio hardware index " + d[s + prov]);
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
            string docs = Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
            return Path.Combine(docs, g.Key == "gta3" ? "GTA3 User Files" : g.Key == "gtavc" ? "GTA Vice City User Files" : "GTA San Andreas User Files");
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
            foreach (var f in files) File.Delete(f);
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

        private static string UpdateDir { get { return Path.Combine(App.DataDir, "update"); } }

        public static void CleanupOld()
        {
            try { string old = App.ExePath + ".old"; if (File.Exists(old)) { File.SetAttributes(old, FileAttributes.Normal); File.Delete(old); } } catch { }
            try { string tmp = App.ExePath + ".new"; if (File.Exists(tmp)) File.Delete(tmp); } catch { }
            try { if (Directory.Exists(UpdateDir)) Directory.Delete(UpdateDir, true); } catch { }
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
            catch (Exception e) { Log.Write("Release check failed (" + e.Message + "), trying the version file"); }
            try
            {
                using (var c = Client())
                {
                    c.Headers[HttpRequestHeader.CacheControl] = "no-cache";
                    string v = c.DownloadString(VersionUrl + "?t=" + DateTime.UtcNow.Ticks).Trim();
                    if (Version.TryParse(v, out parsed)) return parsed;
                }
            }
            catch (Exception e) { Log.Write("Update check failed: " + e.Message); }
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
            Directory.CreateDirectory(UpdateDir);
            string tmp = Path.Combine(UpdateDir, "ClassicTrilogyEnhanced.new");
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
                // The running exe can only be renamed, not deleted: park it in our data folder
                // (same drive), or as a hidden file next to itself if that's another drive
                string old = Path.Combine(UpdateDir, "ClassicTrilogyEnhanced.old");
                if (File.Exists(old)) File.Delete(old);
                try { File.Move(exe, old); }
                catch (IOException)
                {
                    old = exe + ".old";
                    if (File.Exists(old)) { File.SetAttributes(old, FileAttributes.Normal); File.Delete(old); }
                    File.Move(exe, old);
                    File.SetAttributes(old, FileAttributes.Hidden);
                }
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
