// Classic Trilogy Enhanced - folder picker: as big as the launcher and over it, so it takes its place while it is open (owner,
// 2026-12-17). Places and drives on the left, what is in the folder on the right: full folders, empty ones and files look
// different. A double click opens a full folder; an empty one is chosen at once.

using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Cte
{
    internal sealed class FolderPicker : Sheet
    {
        private static readonly Color Bg = Color.FromArgb(24, 25, 30);
        private static readonly Color Card = Color.FromArgb(30, 32, 38);
        private static readonly Color Fg = Color.FromArgb(236, 236, 238);
        private static readonly Color Muted = Color.FromArgb(140, 143, 152);
        private static readonly Color Accent = Color.FromArgb(246, 196, 72);

        private enum Kind { Place, Drive, Full, Empty, File, Disk }
        private sealed class Item { public string Path, Text, Note; public Kind Kind; public Image Icon; public char Glyph; }

        private readonly bool allowNew;
        private readonly List places, files;
        private readonly TextBox pathBox;
        private readonly MainForm.IconButton ok;
        private readonly MainForm.TextButton up;
        private readonly Label empty;
        private string here;      // the folder shown on the right
        private int look;         // a listing that came too late is dropped
        private bool typing = true;

        // Returns the chosen folder, or null if cancelled
        public static string Pick(IWin32Window owner, string title, string initial, bool allowNew)
        {
            using (var f = new FolderPicker(title, initial, allowNew))
                return f.Open() == DialogResult.OK ? f.Chosen : null;
        }

        private FolderPicker(string title, string initial, bool allowNew)
        {
            this.allowNew = allowNew;
            Full = true; OutsideCloses = false;
            Text = App.Name;
            BackColor = Bg; ForeColor = Fg;
            ClientSize = new Size(900, 510);

            Controls.Add(new Label { Text = title, Font = new Font("Segoe UI Semibold", 15F), Location = new Point(16, 12), AutoSize = true });
            Controls.Add(new Label { Text = "Double click opens a folder; an empty one is chosen right away.", Font = new Font("Segoe UI", 9F), ForeColor = Muted, Location = new Point(18, 43), AutoSize = true });
            var x = new MainForm.TextButton("", '\uE711') { Location = new Point(852, 16), Size = new Size(36, 32), TabStop = false };
            x.Click += (s, e) => Close();
            Controls.Add(x);

            places = new List { Bounds = new Rectangle(8, 8, 200, 354) };
            var left = new MainForm.RoundPanel { Bounds = new Rectangle(12, 76, 216, 370), BackColor = Bg, Fill = Card };
            left.Controls.Add(places);
            files = new List { Bounds = new Rectangle(8, 8, 632, 354) };
            var right = new MainForm.RoundPanel { Bounds = new Rectangle(240, 76, 648, 370), BackColor = Bg, Fill = Card };
            empty = new Label { Font = new Font("Segoe UI", 10F), ForeColor = Muted, BackColor = Card, TextAlign = ContentAlignment.MiddleCenter, Bounds = new Rectangle(8, 160, 632, 40), Visible = false };
            right.Controls.Add(empty);
            right.Controls.Add(files);
            Controls.Add(left); Controls.Add(right);

            up = new MainForm.TextButton("Up", '\uE74A') { Location = new Point(12, 460), Size = new Size(76, 36) };
            up.Click += (s, e) => Up();
            Controls.Add(up);
            var pathHost = new MainForm.RoundPanel { Bounds = new Rectangle(96, 461, 516, 34), BackColor = Bg, Fill = Card, Radius = 8, Padding = new Padding(12, 8, 12, 5) };
            pathBox = new TextBox { Dock = DockStyle.Fill, BackColor = Card, ForeColor = Fg, BorderStyle = BorderStyle.None };
            pathHost.Controls.Add(pathBox);
            Controls.Add(pathHost);
            ok = new MainForm.IconButton { Text = "Select folder", Glyph = '\uE73E', Location = new Point(624, 460), Size = new Size(148, 36), Font = new Font("Segoe UI Semibold", 10F), Cursor = Cursors.Hand };
            ok.Click += (s, e) => Choose(pathBox.Text);
            var cancel = new MainForm.GlyphButton { Text = "Cancel", Icon = '\uE711', DialogResult = DialogResult.Cancel, Location = new Point(780, 460), Size = new Size(108, 36), Font = new Font("Segoe UI Semibold", 10F), Cursor = Cursors.Hand };
            Controls.Add(ok); Controls.Add(cancel);

            string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            AddPlace("Desktop", Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory), '\uE7F4');
            AddPlace("Downloads", Path.Combine(home, "Downloads"), '\uE896');
            AddPlace("Documents", Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), '\uE8A5');
            foreach (var d in DriveInfo.GetDrives())
            {
                try
                {
                    if (!d.IsReady || (d.DriveType != DriveType.Fixed && d.DriveType != DriveType.Removable)) continue;
                    string letter = d.Name.TrimEnd('\\'), label = string.IsNullOrEmpty(d.VolumeLabel) ? letter : d.VolumeLabel + " (" + letter + ")";
                    places.Items.Add(new Item { Path = d.RootDirectory.FullName, Text = label, Kind = Kind.Drive, Glyph = d.DriveType == DriveType.Removable ? '\uE88E' : '\uEDA2' });
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }

            places.Picked += i => Go(i.Path);
            files.Picked += i => Type(i.Kind == Kind.Full || i.Kind == Kind.Empty ? i.Path : here);
            files.Opened += i =>
            {
                if (i.Kind == Kind.Full) Go(i.Path);
                else if (i.Kind == Kind.Empty) Choose(i.Path);
                else if (i.Kind == Kind.Disk) Choose(here);   // a disk image: this is the folder
            };
            files.Back += Up;
            pathBox.TextChanged += (s, e) => { ok.Enabled = IsUsable(pathBox.Text, allowNew); };
            pathBox.KeyDown += (s, e) =>
            {
                if (e.KeyCode != Keys.Enter) return;
                e.Handled = e.SuppressKeyPress = true;
                string t = Clean(pathBox.Text);
                if (Directory.Exists(t) && !string.Equals(t, Clean(here), StringComparison.OrdinalIgnoreCase)) Go(t); else Choose(t);
            };

            string start = initial;
            while (!string.IsNullOrEmpty(start) && !Directory.Exists(start)) start = Path.GetDirectoryName(start);
            Go(!string.IsNullOrEmpty(start) ? start : places.Items.Count > 0 ? places.Items[0].Path : "C:\\");
            Shown += (s, e) => files.Focus();
        }

        private string chosen;
        private string Chosen { get { return chosen; } }

        private void AddPlace(string name, string path, char glyph) { if (Directory.Exists(path)) places.Items.Add(new Item { Path = path, Text = name, Kind = Kind.Place, Glyph = glyph }); }

        private static string Clean(string p)
        {
            p = (p ?? "").Trim().Trim('"').TrimEnd('\\');
            return p.Length == 2 && p[1] == ':' ? p + "\\" : p;
        }

        private static bool IsUsable(string path, bool allowNew)
        {
            try
            {
                path = Clean(path);
                if (path.Length == 0 || !Path.IsPathRooted(path)) return false;
                if (Directory.Exists(path)) return true;
                return allowNew && Directory.Exists(Path.GetPathRoot(path));
            }
            catch { return false; }
        }

        private void Choose(string path)
        {
            path = Clean(path);
            if (!IsUsable(path, allowNew)) return;
            chosen = path;
            DialogResult = DialogResult.OK;
        }

        private void Type(string path) { if (typing) { pathBox.Text = path; pathBox.SelectionStart = pathBox.TextLength; } }

        private void Up() { string p = here == null ? null : Path.GetDirectoryName(Clean(here)); if (!string.IsNullOrEmpty(p)) Go(p, Clean(here)); }

        // Shows a folder; from = the one inside it to have selected (when going up)
        private async void Go(string path, string from = null)
        {
            path = Clean(path);
            int mine = ++look;
            here = path;
            Type(path);
            up.Enabled = !string.IsNullOrEmpty(Path.GetDirectoryName(path));
            int place = places.Items.FindIndex(i => string.Equals(Clean(i.Path), path, StringComparison.OrdinalIgnoreCase));
            places.Mark(place >= 0 ? place : places.Items.Select((i, n) => new { p = Clean(i.Path).TrimEnd('\\') + "\\", n }).Where(a => path.StartsWith(a.p, StringComparison.OrdinalIgnoreCase)).OrderByDescending(a => a.p.Length).Select(a => a.n).DefaultIfEmpty(-1).First());
            List<Item> found = null;
            string trouble = null;
            await Task.Run(() => { try { found = Look(path); } catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { trouble = "Windows doesn't let this folder be opened."; } });
            if (mine != look || IsDisposed) return;
            found = found ?? new List<Item>();
            files.Show(found, from == null ? -1 : found.FindIndex(i => string.Equals(i.Path, from, StringComparison.OrdinalIgnoreCase)));
            if (from != null && files.Index >= 0) Type(from);
            empty.Text = trouble ?? "This folder is empty. Press Select folder to use it.";
            empty.Visible = found.Count == 0;
            empty.BringToFront();
        }

        private static readonly string[] Images = { ".iso", ".bin", ".cue", ".zip", ".img", ".mdf" };

        // Folders first (does each one hold anything?), then files; hidden and system ones are left out
        private static List<Item> Look(string path)
        {
            var l = new List<Item>();
            foreach (var e in new DirectoryInfo(path).EnumerateFileSystemInfos().Where(e => (e.Attributes & (FileAttributes.Hidden | FileAttributes.System)) == 0))
            {
                var d = e as DirectoryInfo;
                if (d != null)
                {
                    bool any = true;
                    try { any = d.EnumerateFileSystemInfos().Any(); } catch { }   // can't be read: not called empty
                    l.Add(new Item { Path = d.FullName, Text = d.Name, Kind = any ? Kind.Full : Kind.Empty, Note = any ? null : "empty" });
                    continue;
                }
                long size = 0;
                try { size = ((FileInfo)e).Length; } catch (IOException) { }
                l.Add(new Item { Path = e.FullName, Text = e.Name, Kind = Images.Contains(e.Extension.ToLowerInvariant()) ? Kind.Disk : Kind.File, Icon = ShellIcon.Of(e.Extension), Note = SizeText(size) });
            }
            return l.OrderBy(i => i.Kind == Kind.Full || i.Kind == Kind.Empty ? 0 : 1).ThenBy(i => i.Text, StringComparer.CurrentCultureIgnoreCase).ToList();
        }

        private static string SizeText(long n) { return n >= 1L << 30 ? (n / (double)(1L << 30)).ToString("0.0") + " GB" : n >= 1 << 20 ? (n >> 20) + " MB" : Math.Max(n > 0 ? 1 : 0, n >> 10) + " KB"; }

        // Windows' own small icon for a kind of file
        private static class ShellIcon
        {
            [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
            private struct Info { public IntPtr Icon; public int Index; public uint Attributes; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Name; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 80)] public string Type; }
            [DllImport("shell32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr SHGetFileInfo(string path, uint attributes, ref Info info, int size, uint flags);
            [DllImport("user32.dll")] private static extern bool DestroyIcon(IntPtr icon);
            private static readonly Dictionary<string, Image> known = new Dictionary<string, Image>(StringComparer.OrdinalIgnoreCase);

            public static Image Of(string ext)
            {
                lock (known)
                {
                    Image img;
                    if (known.TryGetValue(ext, out img)) return img;
                    try
                    {
                        var i = new Info();
                        SHGetFileInfo("x" + ext, 0x80, ref i, Marshal.SizeOf(typeof(Info)), 0x100 | 0x10);   // ICON | USEFILEATTRIBUTES: the 32 px one, by extension only
                        if (i.Icon != IntPtr.Zero) { using (var icon = Icon.FromHandle(i.Icon)) img = icon.ToBitmap(); DestroyIcon(i.Icon); }
                    }
                    catch (Exception) { }
                    known[ext] = img;
                    return img;
                }
            }
        }

        // A list drawn by us: icon, name, a note on the right; smooth wheel, keyboard, a soft highlight that slides to the picked row
        private sealed class List : Control
        {
            public List<Item> Items = new List<Item>();
            public int Index = -1;
            public event Action<Item> Picked, Opened;
            public event Action Back;
            private int over = -1, grab = -1;
            private double at, goal, mark, seen = 1;

            public List()
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.Selectable, true);
                BackColor = Card;
                Font = new Font("Segoe UI", 10F);
            }
            private int Px(int v) { return (int)Math.Round(v * DeviceDpi / 96f); }
            private int Row { get { return Px(34); } }
            private int Most { get { return Math.Max(0, Items.Count * Row - Height); } }

            public void Show(List<Item> items, int index)
            {
                Items = items; Index = index; over = -1; at = goal = 0; mark = Math.Max(0, index);
                if (index >= 0) { goal = at = Math.Max(0, Math.Min(Most, index * Row - Height / 2)); }
                Motion.Run(this, "seen", 0, 1, 180, Motion.Out, v => { seen = v; Invalidate(); });
            }
            public void Mark(int i) { double from = Index < 0 ? i : mark; Index = i; if (i >= 0) Motion.Run(this, "mark", from, i, 200, Motion.Out, v => { mark = v; Invalidate(); }); else Invalidate(); }

            private int At(int y) { int i = (int)((y + at) / Row); return y >= 0 && i >= 0 && i < Items.Count ? i : -1; }
            private void ScrollTo(double v, bool smooth) { goal = Math.Max(0, Math.Min(Most, v)); Motion.Run(this, "scroll", smooth ? at : goal, goal, 200, Motion.Out, x => { at = x; Invalidate(); }); }
            private Rectangle Thumb { get { int h = Math.Max(Px(30), Height * Height / Math.Max(1, Items.Count * Row)); return new Rectangle(Width - Px(6), (int)((Height - h) * (Most == 0 ? 0 : at / Most)), Px(5), h - 1); } }

            protected override void OnMouseWheel(MouseEventArgs e) { base.OnMouseWheel(e); ScrollTo(goal - e.Delta * 0.8 * DeviceDpi / 96.0, true); }
            protected override void OnMouseMove(MouseEventArgs e)
            {
                base.OnMouseMove(e);
                if (grab >= 0) { var t = Thumb; ScrollTo((double)(e.Y - grab) / Math.Max(1, Height - t.Height) * Most, false); return; }
                int i = Most > 0 && e.X > Width - Px(12) ? -1 : At(e.Y);
                if (i != over) { over = i; Cursor = i >= 0 ? Cursors.Hand : Cursors.Default; Invalidate(); }
            }
            protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); over = -1; Invalidate(); }
            protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); grab = -1; }
            protected override void OnMouseDown(MouseEventArgs e)
            {
                base.OnMouseDown(e);
                Focus();
                if (e.Button != MouseButtons.Left) return;
                if (Most > 0 && e.X > Width - Px(12)) { var t = Thumb; grab = e.Y >= t.Top && e.Y <= t.Bottom ? e.Y - t.Top : t.Height / 2; return; }
                int i = At(e.Y);
                if (i < 0) return;
                var item = Items[i];
                if (e.Clicks >= 2 && Opened != null) { Opened(item); return; }
                Pick(i);
            }
            private void Pick(int i)
            {
                Mark(i);
                if (i * Row < goal) ScrollTo(i * Row, true); else if ((i + 1) * Row > goal + Height) ScrollTo((i + 1) * Row - Height, true);
                if (Picked != null) Picked(Items[i]);
            }
            protected override bool IsInputKey(Keys k) { k &= Keys.KeyCode; return k == Keys.Up || k == Keys.Down || k == Keys.Enter || k == Keys.Home || k == Keys.End || base.IsInputKey(k); }
            protected override void OnKeyDown(KeyEventArgs e)
            {
                base.OnKeyDown(e);
                if (e.KeyCode == Keys.Back && Back != null) { e.Handled = true; Back(); return; }
                if (Items.Count == 0) return;
                int i = e.KeyCode == Keys.Up ? Math.Max(0, Index - 1) : e.KeyCode == Keys.Down ? Math.Min(Items.Count - 1, Index + 1) : e.KeyCode == Keys.Home ? 0 : e.KeyCode == Keys.End ? Items.Count - 1 : -1;
                if (i >= 0) { e.Handled = true; Pick(i); }
                else if (e.KeyCode == Keys.Enter && Index >= 0 && Opened != null) { e.Handled = true; Opened(Items[Index]); }
            }

            private void Fill(Graphics g, Rectangle r, Color c, int radius) { using (var p = MainForm.IconButton.Rounded(r, radius)) using (var b = new SolidBrush(c)) g.FillPath(b, p); }

            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                g.Clear(Card);
                g.SmoothingMode = SmoothingMode.AntiAlias;
                int row = Row, w = Width - (Most > 0 ? Px(12) : 1), icon = Px(20);
                if (Index >= 0) Fill(g, new Rectangle(0, (int)(mark * row - at) + 1, w - 1, row - 3), Color.FromArgb(58, 52, 34), Px(6));
                if (over >= 0 && over != Index) Fill(g, new Rectangle(0, (int)(over * row - at) + 1, w - 1, row - 3), Color.FromArgb(38, 40, 48), Px(6));
                var f = TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix | TextFormatFlags.EndEllipsis;
                for (int i = Math.Max(0, (int)(at / row)); i < Items.Count && i * row - at < Height; i++)
                {
                    var it = Items[i];
                    int y = (int)(i * row - at);
                    var box = new Rectangle(Px(10), y + (row - icon) / 2, icon, icon);
                    bool folder = it.Kind == Kind.Full || it.Kind == Kind.Empty;
                    if (folder) Folder(g, box, it.Kind == Kind.Full);
                    else if (it.Icon != null) { g.InterpolationMode = InterpolationMode.HighQualityBicubic; g.DrawImage(it.Icon, box); }
                    else using (var gf = new Font(MainForm.IconFont, 12F)) TextRenderer.DrawText(g, (it.Glyph == 0 ? it.Kind == Kind.Disk ? '\uE958' : '\uE7C3' : it.Glyph).ToString(), gf, box, i == Index || it.Kind == Kind.Disk ? Accent : Fg, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
                    int note = it.Note == null ? 0 : Px(76);
                    Color ink = i == Index ? Accent : it.Kind == Kind.File ? Muted : Fg;
                    TextRenderer.DrawText(g, it.Text, Font, new Rectangle(box.Right + Px(10), y, w - box.Right - Px(18) - note, row), Motion.Mix(Card, ink, seen), f);
                    if (note > 0) TextRenderer.DrawText(g, it.Note, Font, new Rectangle(w - note - Px(4), y, note, row), Motion.Mix(Card, Muted, seen), f | TextFormatFlags.Right);
                }
                if (Most > 0) Fill(g, Thumb, Color.FromArgb(62, 65, 76), Px(2));
            }

            // Full: a solid yellow folder with a sheet looking out. Empty: only its outline
            private void Folder(Graphics g, Rectangle r, bool full)
            {
                float u = r.Width / 20f;
                Func<float, float, PointF> P = (px, py) => new PointF(r.X + px * u, r.Y + py * u);
                using (var body = new GraphicsPath())
                using (var line = new Pen(Color.FromArgb(150, 154, 166), 1.5f * u) { LineJoin = LineJoin.Round })
                {
                    body.AddPolygon(new[] { P(1.5f, 4), P(7.5f, 4), P(9.5f, 6.2f), P(18.5f, 6.2f), P(18.5f, 16.5f), P(1.5f, 16.5f) });
                    if (!full) { line.DashStyle = DashStyle.Solid; g.DrawPath(line, body); return; }
                    using (var back = new SolidBrush(Color.FromArgb(204, 152, 40))) using (var edge = new Pen(Color.FromArgb(204, 152, 40), 1.2f * u) { LineJoin = LineJoin.Round }) { g.DrawPath(edge, body); g.FillPath(back, body); }
                    using (var paper = new SolidBrush(Color.FromArgb(240, 240, 244))) g.FillRectangle(paper, r.X + 4 * u, r.Y + 5.4f * u, 12 * u, 6 * u);
                    using (var front = new GraphicsPath())
                    using (var b = new SolidBrush(Accent))
                    using (var edge = new Pen(Accent, 1.2f * u) { LineJoin = LineJoin.Round })
                    {
                        front.AddPolygon(new[] { P(1.5f, 8.4f), P(18.5f, 8.4f), P(18.5f, 16.5f), P(1.5f, 16.5f) });
                        g.DrawPath(edge, front); g.FillPath(b, front);
                    }
                }
            }
        }
    }
}
