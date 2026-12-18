// Classic Trilogy Enhanced - the two settings pop-ups: one per game (the gear on its card) and the launcher's own (the gear
// bottom right). Everything at a glance (owner, 2026-12-17): each setting has its description and the mod it comes from
// beside it, nothing needs a hover.

using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Cte
{
    public partial class MainForm
    {
        private static readonly Color PopBack = Color.FromArgb(24, 25, 30);
        private static readonly Color GoodGreen = Color.FromArgb(110, 204, 140);
        private static readonly Color BadRed = Color.FromArgb(240, 104, 104);
        private const string Ours = "Classic Trilogy Enhanced";

        // ---- the game's settings ----

        private void ShowGameSettings(GameDef g)
        {
            if (busy || !Installer.IsInstalled(settings, g)) return;
            if (logOpen) ToggleLog();   // the log slides away while settings are open, and stays closed (owner, 2026-12-18)
            using (var pop = new Popup(g.Name, "Changes apply from the next launch. The grey names are the mods each setting comes from.", 900, true))
            {
                var refresh = new List<Action>();
                Action all = () => { foreach (var r in refresh) r(); };
                // clicks while a switch is still working wait for their turn, so several can be set in a row
                int waiting = 0;
                Func<Func<Task>, Task> run = async act =>
                {
                    waiting++;
                    while (busy) await Task.Delay(30);
                    if (!pop.IsDisposed) await act();
                    if (--waiting == 0 && !pop.IsDisposed) all();
                };

                var picture = new Section("Picture", 428);
                var play = new Section("Sound and play", 428);
                Action<Section, Sw, string, string, string> sw = (to, s, name, what, from) =>
                {
                    var row = new SwitchRow(name, what, from);
                    row.Flipped += async (o, e) => { bool want = row.On; await run(() => SwitchTo(g, new List<Sw> { s }, want)); };
                    refresh.Add(() => row.On = Ticked(g, s));
                    to.Add(row);
                };
                Action<Section, string> opt = (to, key) =>
                {
                    var o = ModOptions.All.First(x => x.Key == key);
                    if (!o.For(g.Key)) return;
                    var row = new SwitchRow(o.Name, o.Hint, o.From);
                    row.Flipped += (s, e) => { SetOption(g, o, row.On); settings.Save(); all(); };
                    refresh.Add(() => row.On = ModOptions.IsOn(g, o));
                    to.Add(row);
                };
                sw(picture, SwLook, "Classic PS2 look", "PS2 colours, lighting and reflections", "SkyGfx");
                sw(picture, SwCrt, "CRT screen", "Scanlines and glowing pixels, like an old TV", Ours);
                sw(picture, SwLod, "Detailed distance", "Lights and buildings visible far away", "Project2DFX");
                sw(picture, SwBorderless, "Borderless window", "At your desktop resolution, quick alt-tab", "dxwrapper");
                opt(picture, "seethrough");
                opt(picture, "outline");
                opt(picture, "bighud");

                sw(play, SwAudio, "Better audio (EAX)", "3D sound, echo and headphone surround", "DSOAL, OpenAL Soft");
                sw(play, SwQuick, "Quick load", "Play goes straight into your latest save", Ours);
                opt(play, "tireless");
                var city = new LevelRow("City life", Ours, new[] { "Normal", "Lively", "Metropolis" },
                    new[] { "All three games: as Rockstar made it", "All three games: more people and traffic", "All three games: the most people and traffic" });
                city.Picked += (s, e) => { settings.CityLife = city.Level; settings.Save(); all(); };
                refresh.Add(() => city.Level = settings.CityLife);
                play.Add(city);
                var handling = new LevelRow("Car handling", Ours, new[] { "Normal", "Heavy", "Heaviest" },
                    new[] { "All three games: as Rockstar made it", "All three games: cars bounce and slide less", "All three games: clearly heavier, harder to spin" });
                handling.Picked += (s, e) => { settings.CarHandling = handling.Level; settings.Save(); all(); };
                refresh.Add(() => handling.Level = settings.CarHandling);
                play.Add(handling);

                // All on / All off: every switch and option of this game, City life and Car handling at the top or normal
                var on = new TextButton("All on", '\uE73E') { Size = new Size(92, 32) };
                var off = new TextButton("All off", '\uE711') { Size = new Size(92, 32) };
                on.Click += async (s, e) => await run(() => SetAll(g, true));
                off.Click += async (s, e) => await run(() => SetAll(g, false));
                refresh.Add(() =>
                {
                    var opts = ModOptions.All.Where(o => o.For(g.Key)).ToList();
                    on.Ink = AllOn(g) ? GoodGreen : (Color?)null;
                    off.Ink = AllSwitches.All(s => !Ticked(g, s)) && opts.All(o => !ModOptions.IsOn(g, o)) && settings.CityLife == 0 && settings.CarHandling == 0 ? BadRed : (Color?)null;
                });
                pop.HeaderButtons(on, off);

                // the switches scroll when they don't fit; title and buttons stay (owner, 2026-12-17)
                int h = Math.Max(picture.Height, play.Height);
                var area = new ScrollArea(PopBack) { Location = new Point(0, pop.Top0), Size = new Size(900, 510 - pop.Top0 - 60) };
                picture.Location = new Point(12, 0); play.Location = new Point(452, 0);
                picture.Height = play.Height = h;
                area.Inner.Height = h;
                area.Inner.Controls.Add(picture); area.Inner.Controls.Add(play);
                foreach (var row in picture.Controls.Cast<Control>().Concat(play.Controls.Cast<Control>())) { var r = row; r.GotFocus += (s, e) => { if (Control.MouseButtons == MouseButtons.None) area.Show(r); }; }
                pop.Controls.Add(area);

                int x = 12;
                Action<string, char, Func<Task>> action = (text, glyph, act) =>
                {
                    var b = new TextButton(text, glyph) { Location = new Point(x, 462), Size = new Size(136, 36) };
                    b.Click += async (s, e) => { if (!busy) await act(); };
                    pop.Controls.Add(b);
                    x += 136 + 12;
                };
                action("Open folder", '\uE838', () => { OpenGameFolder(g); return Task.FromResult(0); });
                action("Delete saves", '\uE74E', () => OnCleanup(g, true, false));
                action("Reset settings", '\uE7A7', () => OnCleanup(g, false, true));
                action("Reinstall", '\uE72C', async () => { await pop.Leave(); await OnReinstall(g); });
                action("Uninstall", '\uE74D', async () => { await pop.Leave(); await OnUninstall(g); });
                // Play (owner, 2026-12-18): closes the settings and starts the game; as big as the others, the same gap (six buttons, 136 + 12)
                var playButton = new IconButton { Text = "Play", Glyph = IconButton.PlayShape, Location = new Point(x, 462), Size = new Size(136, 36), Font = new Font("Segoe UI Semibold", 10F), Cursor = Cursors.Hand };
                playButton.Click += async (s, e) => { if (busy || playing) return; await pop.Leave(); await OnGameButton(g); };
                pop.Controls.Add(playButton);
                pop.ClientSize = new Size(900, 510);
                all();
                pop.Open();
            }
            UpdateCards();   // the card's check
        }

        // Every switch and option of this game on, City life Metropolis, Car handling Heaviest (the card's check, All on's green)
        private bool AllOn(GameDef g)
        {
            return AllSwitches.All(s => Ticked(g, s)) && ModOptions.All.Where(o => o.For(g.Key)).All(o => ModOptions.IsOn(g, o)) && settings.CityLife == 2 && settings.CarHandling == 2;
        }

        private void SetOption(GameDef g, ModOption o, bool on) { settings.Set(g.Key + ".opt-" + o.Key, on ? "1" : "0"); }

        // ---- the launcher's settings ----

        private void ShowLauncherSettings()
        {
            if (busy && updateCts == null) return;
            if (logOpen) ToggleLog();
            using (var pop = new Popup("Launcher settings", "Classic Trilogy Enhanced " + App.Version, 560, false))
            {
                var box = new Section(null, 536) { Location = new Point(12, pop.Top0) };
                var auto = new SwitchRow("Automatic updates", "Looks for a new version when the launcher starts and installs it", null) { On = settings.AutoUpdate };
                auto.Flipped += (s, e) => { settings.AutoUpdate = auto.On; settings.Save(); };
                box.Add(auto);

                var version = new ButtonRow("Version " + App.Version, "Check now", '\uE895');
                Action say = () =>
                {
                    bool newer = remoteVersion != null && remoteVersion > App.Version;
                    version.What = newer ? "Version " + remoteVersion + " is out" : checkingRemote ? "Checking for updates..." : remoteVersion != null ? "This is the latest version"
                        : remoteChecked != DateTime.MinValue ? "Couldn't reach GitHub, check your connection" : "Not checked yet";
                    version.Button.Text = newer ? "Update" : "Check now";
                    version.Button.Glyph = newer ? '\uE896' : '\uE895';
                    version.Button.Ink = newer ? Accent : (Color?)null;
                    version.Button.Enabled = !checkingRemote;
                };
                Func<Task> look = async () =>
                {
                    var t = RefreshRemoteVersion();
                    say();
                    await t;
                    if (!pop.IsDisposed) say();
                };
                version.Button.Click += async (s, e) =>
                {
                    if (remoteVersion != null && remoteVersion > App.Version) { await pop.Leave(); await OnUpdate(); }
                    else await look();
                };
                box.Add(version);

                var disks = new ButtonRow("Disk folder", "Change", '\uE8B7') { PathText = true };
                Action sayDisks = () => disks.What = string.IsNullOrEmpty(settings.DiscFolder) || !Directory.Exists(settings.DiscFolder) ? "Not found, needed only to install" : settings.DiscFolder;
                disks.Button.Click += async (s, e) => { if (busy) return; await SelectDiscFolder(); if (!pop.IsDisposed) sayDisks(); };
                box.Add(disks);

                bool any = Games.All.Any(g => Installer.IsInstalled(settings, g));
                var games = new ButtonRow("Games folder", any ? "Open" : "Change", any ? '\uE838' : '\uE8B7') { What = settings.InstallRoot, PathText = true };
                games.Button.Click += (s, e) => { OnInstallFolderLink(); games.What = settings.InstallRoot; };
                box.Add(games);

                pop.Controls.Add(box);
                pop.ClientSize = new Size(560, pop.Top0 + box.Height + 12);
                sayDisks();
                say();
                pop.Shown += async (s, e) => await look();
                pop.Open();
            }
        }

        // ---- the pieces ----

        // The settings pop-ups: title, one line under it, the X. Full = as big as the launcher
        private sealed class Popup : Sheet
        {
            public readonly int Top0 = 76;   // where the content starts
            private readonly int width;

            public Popup(string title, string under, int width, bool full)
            {
                this.width = width;
                Full = full;
                Text = title;
                BackColor = PopBack; ForeColor = TextColor;
                var x = new TextButton("", '\uE711') { Location = new Point(width - 48, 16), Size = new Size(36, 32) };
                x.Click += (s, e) => Close();
                Controls.Add(new Label { Text = title, Font = new Font("Segoe UI Semibold", 15F), Location = new Point(16, 12), AutoSize = true });
                Controls.Add(new Label { Text = under, Font = new Font("Segoe UI", 9F), ForeColor = Muted, Location = new Point(18, 43), AutoSize = true });
                Controls.Add(x);
            }

            public void HeaderButtons(params TextButton[] bs)
            {
                int x = width - 48 - 12;
                foreach (var b in bs.Reverse()) { x -= b.Width; b.Location = new Point(x, 16); Controls.Add(b); x -= 8; }
            }
        }

        // A rounded card with a small heading and rows under each other
        private sealed class Section : RoundPanel
        {
            private int next;
            public Section(string heading, int width)
            {
                BackColor = PopBack; Fill = CardColor;
                Width = width;
                next = 8;
                if (heading != null)
                {
                    Controls.Add(new Label { Text = heading, Font = new Font("Segoe UI Semibold", 9F), ForeColor = Accent, BackColor = Color.Transparent, Location = new Point(13, 10), AutoSize = true });
                    next = 32;
                }
                Height = next + 8;
            }
            public void Add(Control row)
            {
                row.Location = new Point(6, next);
                row.Width = Width - 12;
                Controls.Add(row);
                next += row.Height;
                Height = next + 8;
            }
        }

        // One setting: its name, the mod it comes from in grey, its description under them
        private abstract class SettingRow : Control
        {
            protected static readonly Font NameFont = new Font("Segoe UI", 10F), SmallFont = new Font("Segoe UI", 8.5F);
            protected static readonly Color Dim = Color.FromArgb(112, 116, 127);
            protected bool Hover;
            private readonly string from;
            private string what;
            public bool PathText;   // shortened in the middle, like a path
            public string What { get { return what; } set { if (what != value) { what = value; Invalidate(); } } }

            protected SettingRow(string name, string what, string from)
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
                Text = name; this.what = what; this.from = from;
                Height = 46;
            }
            protected int Px(int v) { return (int)Math.Round(v * DeviceDpi / 96f); }
            protected abstract int Right0 { get; }   // room kept free on the right
            protected virtual double Light { get { return 0; } }

            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                g.Clear(SurfaceOf(this));
                g.SmoothingMode = SmoothingMode.AntiAlias;
                if (Light > 0) using (var p = IconButton.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), Px(6))) using (var b = new SolidBrush(Motion.Mix(SurfaceOf(this), CardHover, Light))) g.FillPath(b, p);
                var f = TextFormatFlags.NoPadding | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix;
                int x = Px(8), w = Width - x - Right0;
                var size = TextRenderer.MeasureText(g, Text, NameFont, Size.Empty, f);
                int top = Px(5);
                TextRenderer.DrawText(g, Text, NameFont, new Point(x, top), TextColor, f);
                if (from != null)
                {
                    int fx = x + size.Width + Px(8), small = TextRenderer.MeasureText(g, from, SmallFont, Size.Empty, f).Height;
                    TextRenderer.DrawText(g, from, SmallFont, new Rectangle(fx, top + size.Height - small - Px(1), x + w - fx, small), Dim, f | TextFormatFlags.EndEllipsis);
                }
                TextRenderer.DrawText(g, what, SmallFont, new Rectangle(x, top + size.Height + Px(1), w, Px(18)), Muted, f | (PathText ? TextFormatFlags.PathEllipsis : TextFormatFlags.EndEllipsis));
            }
        }

        // ... with a switch; the whole row is the switch
        private sealed class SwitchRow : SettingRow
        {
            private bool on, shown;
            private double knob, warm;   // where the knob is (a little past the end while it bounces) and how lit the row is
            public event EventHandler Flipped;
            public bool On
            {
                get { return on; }
                set
                {
                    if (on == value && shown) return;
                    on = value;
                    if (!Visible || !IsHandleCreated) { knob = on ? 1 : 0; shown = true; Invalidate(); return; }
                    shown = true;
                    Motion.Run(this, "knob", knob, on ? 1 : 0, 320, Motion.Bounce, v => { knob = v; Invalidate(); });
                }
            }
            private void Warm(bool to) { Hover = to; Motion.Run(this, "warm", warm, to ? 1 : 0, 140, Motion.Out, v => { warm = v; Invalidate(); }); }
            protected override double Light { get { return Focused && ShowFocusCues ? 1 : warm; } }
            public SwitchRow(string name, string what, string from) : base(name, what, from) { Cursor = Cursors.Hand; SetStyle(ControlStyles.Selectable | ControlStyles.StandardClick, true); SetStyle(ControlStyles.StandardDoubleClick, false); TabStop = true; }
            protected override int Right0 { get { return Px(58); } }
            protected override void OnMouseEnter(EventArgs e) { Warm(true); base.OnMouseEnter(e); }
            protected override void OnMouseLeave(EventArgs e) { Warm(false); base.OnMouseLeave(e); }
            protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
            protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }
            protected override void OnClick(EventArgs e) { base.OnClick(e); On = !On; var f = Flipped; if (f != null) f(this, EventArgs.Empty); }
            protected override void OnKeyDown(KeyEventArgs e) { if (e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) { e.Handled = true; OnClick(EventArgs.Empty); } base.OnKeyDown(e); }

            protected override void OnPaint(PaintEventArgs e)
            {
                base.OnPaint(e);
                var g = e.Graphics;
                int w = Px(38), h = Px(20), x = Width - w - Px(10), y = (Height - h) / 2, d = Px(14), m = (h - d) / 2;
                using (var p = IconButton.Rounded(new Rectangle(x, y, w, h), h / 2))
                using (var b = new SolidBrush(Motion.Mix(Color.FromArgb(62, 65, 76), Accent, knob))) g.FillPath(b, p);
                using (var b = new SolidBrush(Motion.Mix(Color.FromArgb(170, 173, 182), Color.FromArgb(20, 20, 20), knob)))
                    g.FillEllipse(b, Math.Max(x + 1, Math.Min(x + w - d - 1, (float)(x + m + (w - 2 * m - d) * knob))), y + m, d, d);
            }
        }

        // ... with three levels under it
        private sealed class LevelRow : SettingRow
        {
            private readonly string[] names, notes;
            private int level, over = -1;
            private double slide;
            public event EventHandler Picked;
            public int Level
            {
                get { return level; }
                set
                {
                    What = notes[value];
                    if (value == level && slide == value) return;
                    level = value;
                    if (!Visible || !IsHandleCreated) { slide = value; Invalidate(); }
                    else Motion.Run(this, "slide", slide, value, 300, Motion.Bounce, v => { slide = v; Invalidate(); });
                }
            }
            public LevelRow(string name, string from, string[] names, string[] notes) : base(name, notes[0], from) { this.names = names; this.notes = notes; Height = 86; }
            protected override int Right0 { get { return Px(8); } }
            private Rectangle Cell(int i) { int x = Px(8), w = (Width - x * 2) / 3; return new Rectangle(x + i * w, Px(48), w, Px(30)); }
            private int At(Point p) { for (int i = 0; i < 3; i++) if (Cell(i).Contains(p)) return i; return -1; }
            protected override void OnMouseMove(MouseEventArgs e) { int i = At(e.Location); if (i != over) { over = i; Cursor = i >= 0 ? Cursors.Hand : Cursors.Default; Invalidate(); } base.OnMouseMove(e); }
            protected override void OnMouseLeave(EventArgs e) { over = -1; Invalidate(); base.OnMouseLeave(e); }
            protected override void OnMouseDown(MouseEventArgs e)
            {
                int i = At(e.Location);
                if (i >= 0 && i != level) { Level = i; var f = Picked; if (f != null) f(this, EventArgs.Empty); }
                base.OnMouseDown(e);
            }
            protected override void OnPaint(PaintEventArgs e)
            {
                base.OnPaint(e);
                var g = e.Graphics;
                var all = Rectangle.Union(Cell(0), Cell(2));
                using (var p = IconButton.Rounded(all, Px(6))) using (var b = new SolidBrush(Color.FromArgb(44, 47, 55))) g.FillPath(b, p);
                if (over >= 0 && over != level) using (var p = IconButton.Rounded(Cell(over), Px(6))) using (var b = new SolidBrush(Color.FromArgb(58, 61, 71))) g.FillPath(b, p);
                var mark = Cell(0);
                mark.X = Math.Max(all.X, Math.Min(all.Right - mark.Width, mark.X + (int)Math.Round(mark.Width * slide)));
                using (var p = IconButton.Rounded(mark, Px(6))) using (var b = new SolidBrush(Accent)) g.FillPath(b, p);
                for (int i = 0; i < 3; i++)
                {
                    var c = Cell(i);
                    bool sel = i == (int)Math.Round(slide);
                    TextRenderer.DrawText(g, names[i], NameFont, c, sel ? Color.FromArgb(20, 20, 20) : TextColor, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPadding);
                }
            }
        }

        // ... with a button
        private sealed class ButtonRow : SettingRow
        {
            public readonly TextButton Button;
            public ButtonRow(string name, string button, char glyph) : base(name, "", null)
            {
                BackColor = CardColor;   // what the button's corners are drawn on
                Button = new TextButton(button, glyph) { Size = new Size(112, 30) };
                Controls.Add(Button);
            }
            protected override int Right0 { get { return Button.Width + Px(18); } }
            protected override void OnLayout(LayoutEventArgs e) { base.OnLayout(e); if (Button != null) Button.Location = new Point(Width - Button.Width - Px(8), (Height - Button.Height) / 2); }
        }

        // A quiet filled button with an icon and / or text
        internal sealed class TextButton : Button
        {
            private readonly Glow glow;
            private char? glyph;
            private Color? ink;
            public char? Glyph { get { return glyph; } set { if (glyph != value) { glyph = value; Invalidate(); } } }
            public Color? Ink { get { return ink; } set { if (ink != value) { ink = value; Invalidate(); } } }
            public TextButton(string text, char? glyph)
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
                Text = text; this.glyph = glyph; Cursor = Cursors.Hand; Font = new Font("Segoe UI", 9.5F);
                FlatStyle = FlatStyle.Flat; FlatAppearance.BorderSize = 0;
                glow = new Glow(this);
            }
            protected override bool ShowFocusCues { get { return false; } }
            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                Color bg = SurfaceOf(this);
                g.Clear(bg);
                g.SmoothingMode = SmoothingMode.AntiAlias;
                bool bare = Text.Length == 0;   // the X: no fill until the pointer is on it
                Color fill = glow.Down ? Line : Motion.Mix(bare ? bg : Color.FromArgb(44, 47, 55), Color.FromArgb(58, 61, 71), Enabled ? glow.Heat : 0);
                using (var p = IconButton.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), 6)) using (var b = new SolidBrush(fill)) g.FillPath(b, p);
                Color c = !Enabled ? Color.FromArgb(110, 113, 122) : ink ?? TextColor;
                var f = TextFormatFlags.NoPadding | TextFormatFlags.SingleLine | TextFormatFlags.VerticalCenter;
                if (glyph == null) { TextRenderer.DrawText(g, Text, Font, ClientRectangle, c, f | TextFormatFlags.HorizontalCenter); return; }
                using (var icon = new Font(IconFont, Font.Size))
                {
                    string s = glyph.Value.ToString();
                    if (bare) { TextRenderer.DrawText(g, s, icon, ClientRectangle, c, f | TextFormatFlags.HorizontalCenter); return; }
                    int iw = TextRenderer.MeasureText(g, s, icon, Size.Empty, f).Width, tw = TextRenderer.MeasureText(g, Text, Font, Size.Empty, f).Width, gap = 7;
                    int x = (Width - iw - gap - tw) / 2;
                    TextRenderer.DrawText(g, s, icon, new Rectangle(x, 1, iw + 2, Height), c, f);
                    TextRenderer.DrawText(g, Text, Font, new Rectangle(x + iw + gap, 0, tw + 2, Height), c, f);
                }
            }
        }
    }
}
