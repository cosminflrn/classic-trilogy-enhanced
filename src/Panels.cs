// Classic Trilogy Enhanced - the two settings pop-ups: one per game (the gear on its card) and the launcher's own (the gear
// bottom right). One short line per setting; what it does and the mod it comes from appear while hovering over it
// (owner, 2026-12-31: more settings are coming).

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
            if (Locked || !Installer.IsInstalled(settings, g)) return;
            if (logOpen) ToggleLog();   // the log slides away while settings are open, and stays closed (owner, 2026-12-18)
            using (var pop = new Popup(g.Name + " Settings", 900, true))
            {
                var refresh = new List<Action>();
                Action all = () => { foreach (var r in refresh) r(); };
                // clicks while a switch is still working wait for their turn, so several can be set in a row
                int waiting = 0;
                Func<Func<Task>, Task> run = async act =>
                {
                    waiting++;
                    while (busy) await Task.Delay(30);
                    await act();   // also when the page was closed meanwhile: what was clicked counts
                    if (--waiting == 0 && !pop.IsDisposed) all();
                };

                var picture = new Section("Picture", 432);
                var play = new Section("Sound and play", 432);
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
                    row.Flipped += (s, e) => { SetOption(g, o, row.On); settings.Save(); if (waiting == 0) all(); };   // (while switches still wait, they would jump back)
                    refresh.Add(() => row.On = ModOptions.IsOn(g, o));
                    to.Add(row);
                };
                // one of three, applied at Play; All on and All off leave it alone
                var graphics = new ChoiceRow("Graphics", "PC: as it came for the PC. PS2: the PS2's colours, lighting and reflections (SkyGfx). Shader: as real as it gets, with glowing lights, real shadows and wet roads that mirror", Ours, new[] { "PC", "PS2", "Shader" });
                var kinds = new[] { Looks.Pc, Looks.Ps2, Looks.Shader };
                graphics.Chosen += (s, e) => { settings.Set(g.Key + ".graphics", kinds[graphics.Index]); settings.Save(); };
                refresh.Add(() => graphics.Index = Array.IndexOf(kinds, Looks.Of(settings, g)));
                picture.Add(graphics);
                sw(picture, SwCrt, "CRT screen", "Scanlines and glowing pixels, like an old TV", Ours);
                sw(picture, SwLod, "Detailed distance", "Lights and buildings visible far away", "Project2DFX");
                sw(picture, SwBorderless, "Borderless window", "At your desktop resolution, quick alt-tab", "dxwrapper");
                opt(picture, "seethrough");

                sw(play, SwAudio, "Better audio (EAX)", "3D sound, echo and headphone surround", "DSOAL, OpenAL Soft");
                sw(play, SwQuick, "Quick load", "Play goes straight into your latest save", Ours);
                opt(play, "retry");
                opt(play, "reload");
                opt(play, "fresh");
                opt(play, "tireless");
                opt(play, "city");
                opt(play, "handling");

                // All on / All off: every switch and option of this game
                var on = new TextButton("All on", '\uE73E') { Size = new Size(92, 32) };
                var off = new TextButton("All off", '\uE711') { Size = new Size(92, 32) };
                Action<bool> flip = want =>   // all at the click, the work after it
                {
                    foreach (var row in picture.Controls.OfType<SwitchRow>().Concat(play.Controls.OfType<SwitchRow>())) row.On = want;
                    on.Ink = want ? GoodGreen : (Color?)null; off.Ink = want ? (Color?)null : BadRed;
                };
                on.Click += async (s, e) => { flip(true); await run(() => SetAll(g, true)); };
                off.Click += async (s, e) => { flip(false); await run(() => SetAll(g, false)); };
                refresh.Add(() =>
                {
                    on.Ink = AllOn(g) ? GoodGreen : (Color?)null;
                    off.Ink = AllOff(g) ? BadRed : (Color?)null;
                });
                pop.HeaderButtons(on, off);

                // the switches scroll when they don't fit; title and buttons stay (owner, 2026-12-17)
                int h = Math.Max(picture.Height, play.Height);
                var area = new ScrollArea(PopBack) { Location = new Point(0, pop.Top0), Size = new Size(900, 510 - pop.Top0 - 60) };
                picture.Location = new Point(12, 0); play.Location = new Point(456, 0);
                picture.Height = play.Height = h;
                area.Inner.Height = h;
                area.Inner.Controls.Add(picture); area.Inner.Controls.Add(play);
                foreach (var row in picture.Controls.Cast<Control>().Concat(play.Controls.Cast<Control>())) { var r = row; r.GotFocus += (s, e) => { if (Control.MouseButtons == MouseButtons.None) area.Show(r); }; }
                pop.Controls.Add(area);

                int x = 12;
                Action<string, char, Func<Task>> action = (text, glyph, act) =>
                {
                    var b = new TextButton(text, glyph) { Location = new Point(x, 462), Size = new Size(136, 36) };
                    b.Click += async (s, e) => { await Settled(); if (!busy && !pop.IsDisposed) await act(); };
                    pop.Controls.Add(b);
                    x += 136 + 12;
                };
                action("Open folder", '\uE838', () => { OpenGameFolder(g); return Task.FromResult(0); });
                action("Delete saves", '\uE74E', () => OnCleanup(g, true, false));
                action("Reset Settings", '\uE7A7', () => OnCleanup(g, false, true));
                action("Reinstall", '\uE72C', async () => { await pop.Leave(); await OnReinstall(g); });
                action("Uninstall", '\uE74D', async () => { await pop.Leave(); await OnUninstall(g); });
                // Play (owner, 2026-12-18): closes the settings and starts the game; as big as the others, the same gap (six buttons, 136 + 12)
                var playButton = new IconButton { Text = "Play", Glyph = IconButton.PlayShape, Location = new Point(x, 462), Size = new Size(136, 36), Font = new Font("Segoe UI Semibold", 10F), Cursor = Cursors.Hand };
                playButton.Click += async (s, e) => { if (Locked || playing) return; await pop.Leave(); while (waiting > 0) await Task.Delay(30); await OnGameButton(g); };
                pop.Controls.Add(playButton);
                pop.ClientSize = new Size(900, 510);
                all();
                pop.Open();
            }
            UpdateCards();   // the card's check
        }

        // Every switch and option of this game on (the card's check, All on's green)
        private bool AllOn(GameDef g)
        {
            Tuple<bool> to; if (heading.TryGetValue(g.Key, out to)) return to.Item1;
            return AllSwitches.All(s => Ticked(g, s)) && ModOptions.All.Where(o => o.For(g.Key)).All(o => ModOptions.IsOn(g, o));
        }

        private bool AllOff(GameDef g)
        {
            Tuple<bool> to; if (heading.TryGetValue(g.Key, out to)) return !to.Item1;
            return AllSwitches.All(s => !Ticked(g, s)) && ModOptions.All.Where(o => o.For(g.Key)).All(o => !ModOptions.IsOn(g, o));
        }

        private void SetOption(GameDef g, ModOption o, bool on) { settings.Set(g.Key + ".opt-" + o.Key, on ? "1" : "0"); }

        // ---- the launcher's settings ----

        private void ShowLauncherSettings()
        {
            if (Locked) return;
            if (logOpen) ToggleLog();
            using (var pop = new Popup("Launcher Settings", 560, false))
            {
                var box = new Section(null, 536) { Location = new Point(12, pop.Top0) };
                var auto = new SwitchRow("Automatic launcher updates", null, null) { On = settings.AutoUpdate };
                auto.Flipped += (s, e) => { settings.AutoUpdate = auto.On; settings.Save(); };
                box.Add(auto);

                var version = new ButtonRow("Version " + App.Version, "Check now", '\uE895');
                Action say = () =>
                {
                    bool newer = remoteVersion != null && remoteVersion > App.Version;
                    // no line under it any more (owner, 2027-01-01): the button says how it stands, its hint the rest
                    bool latest = !newer && remoteVersion != null, failed = !latest && !newer && remoteChecked != DateTime.MinValue;
                    version.What = newer ? "Version " + remoteVersion + " is out" : latest ? "Check again" : failed ? "Couldn't reach GitHub, check your connection" : null;
                    version.Button.Text = newer ? "Update" : checkingRemote ? "Checking..." : latest ? "Latest" : failed ? "Try again" : "Check now";
                    version.Button.Glyph = newer ? '\uE896' : latest && !checkingRemote ? '\uE73E' : '\uE895';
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

                var disks = new ButtonRow("Disk folder", "Change", '\uE8B7');
                Action sayDisks = () => disks.What = string.IsNullOrEmpty(settings.DiscFolder) || !Directory.Exists(settings.DiscFolder) ? "Not found, needed only to install" : settings.DiscFolder;
                disks.Button.Click += async (s, e) => { if (busy) return; await SelectDiscFolder(); if (!pop.IsDisposed) sayDisks(); };
                box.Add(disks);

                bool any = Games.All.Any(g => Installer.IsInstalled(settings, g));
                var games = new ButtonRow("Games folder", any ? "Open" : "Change", any ? '\uE838' : '\uE8B7') { What = settings.InstallRoot };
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

        // The settings pop-ups: title, the X. Full = as big as the launcher
        private sealed class Popup : Sheet
        {
            public readonly int Top0 = 62;   // where the content starts
            private readonly int width;

            public Popup(string title, int width, bool full)
            {
                this.width = width;
                Full = full;
                Text = title;
                BackColor = PopBack; ForeColor = TextColor;
                var x = new TextButton("", '\uE711') { Location = new Point(width - 48, 16), Size = new Size(36, 32) };
                x.Click += (s, e) => Close();
                Controls.Add(new Label { Text = title, Font = new Font("Segoe UI Semibold", 15F), Location = new Point(16, 17), AutoSize = true });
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
            // Between the rows (owner, 2027-01-01): so that a row's hint (HintPopup, 10 over the row) ends exactly where the switch or button above it ends
            private const int Between = 2;
            private bool any;
            public void Add(Control row)
            {
                if (any) next += Between;
                any = true;
                row.Location = new Point(6, next);
                row.Width = Width - 12;
                Controls.Add(row);
                next += row.Height;
                Height = next + 8;
            }
        }

        // One setting: its name, and a switch or a button on the right; what it does stands in the hint over that (owner, 2027-01-01: no lines of
        // explanation anywhere, hints centred and by the switch only)
        private abstract class SettingRow : Control
        {
            protected static readonly Font NameFont = new Font("Segoe UI", 10F);
            protected bool Hover;
            private readonly string from;
            public string What;

            protected SettingRow(string name, string what, string from)
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
                Text = name; What = what; this.from = from;
                Height = 38;
            }
            protected string Hint() { return What + (from == null ? "" : HintPopup.ModMark + from); }
            protected int Px(int v) { return (int)Math.Round(v * DeviceDpi / 96f); }
            protected virtual double Light { get { return 0; } }

            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                g.Clear(SurfaceOf(this));
                g.SmoothingMode = SmoothingMode.AntiAlias;
                if (Light > 0) using (var p = IconButton.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), Px(6))) using (var b = new SolidBrush(Motion.Mix(SurfaceOf(this), CardHover, Light))) g.FillPath(b, p);
                var f = TextFormatFlags.NoPadding | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix;
                int x = Px(8);
                var size = TextRenderer.MeasureText(g, Text, NameFont, Size.Empty, f);
                int top = (Height - size.Height) / 2;
                TextRenderer.DrawText(g, Text, NameFont, new Point(x, top), TextColor, f);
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
            public SwitchRow(string name, string what, string from) : base(name, what, from) { Cursor = Cursors.Hand; SetStyle(ControlStyles.Selectable | ControlStyles.StandardClick, true); SetStyle(ControlStyles.StandardDoubleClick, false); TabStop = true; HintPopup.Attach(this, Hint, () => new Rectangle(Switch.X, 0, Switch.Width, Height)); }   // over the switch, above the lit row
            private Rectangle Switch { get { int w = Px(38), h = Px(20); return new Rectangle(Width - w - Px(10), (Height - h) / 2, w, h); } }
            protected override void OnMouseEnter(EventArgs e) { Warm(Sheet.Allows(this)); base.OnMouseEnter(e); }
            protected override void OnMouseLeave(EventArgs e) { Warm(false); base.OnMouseLeave(e); }
            protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
            protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }
            protected override void OnClick(EventArgs e) { base.OnClick(e); On = !On; var f = Flipped; if (f != null) f(this, EventArgs.Empty); }
            protected override void OnKeyDown(KeyEventArgs e) { if (e.KeyCode == Keys.Space || e.KeyCode == Keys.Enter) { e.Handled = true; OnClick(EventArgs.Empty); } base.OnKeyDown(e); }

            protected override void OnPaint(PaintEventArgs e)
            {
                base.OnPaint(e);
                var g = e.Graphics;
                var at = Switch; int w = at.Width, h = at.Height, x = at.X, y = at.Y, d = Px(14), m = (h - d) / 2;
                using (var p = IconButton.Rounded(new Rectangle(x, y, w, h), h / 2))
                using (var b = new SolidBrush(Motion.Mix(Color.FromArgb(62, 65, 76), Accent, knob))) g.FillPath(b, p);
                using (var b = new SolidBrush(Motion.Mix(Color.FromArgb(170, 173, 182), Color.FromArgb(20, 20, 20), knob)))
                    g.FillEllipse(b, Math.Max(x + 1, Math.Min(x + w - d - 1, (float)(x + m + (w - 2 * m - d) * knob))), y + m, d, d);
            }
        }

        // ... with a few things to choose from, one of them lit
        private sealed class ChoiceRow : SettingRow
        {
            private readonly string[] names;
            private int index = -1, over = -1;
            private double at;
            public event EventHandler Chosen;
            public int Index
            {
                get { return index; }
                set
                {
                    if (index == value) return;
                    bool first = index < 0; index = value;
                    if (first || !Visible || !IsHandleCreated) { at = index; Invalidate(); return; }
                    Motion.Run(this, "knob", at, index, 260, Motion.Out, v => { at = v; Invalidate(); });
                }
            }
            public ChoiceRow(string name, string what, string from, string[] names) : base(name, what, from)
            {
                this.names = names; Cursor = Cursors.Hand; SetStyle(ControlStyles.Selectable | ControlStyles.StandardClick, true); SetStyle(ControlStyles.StandardDoubleClick, false); TabStop = true;
                HintPopup.Attach(this, Hint);
            }
            private Rectangle Bar { get { int w = Px(62) * names.Length, h = Px(26); return new Rectangle(Width - w - Px(10), (Height - h) / 2, w, h); } }
            private int Under(int x) { var b = Bar; return x < b.X || x >= b.Right ? -1 : (x - b.X) * names.Length / b.Width; }
            private void Pick(int i) { if (i < 0 || i >= names.Length || i == index) return; Index = i; var f = Chosen; if (f != null) f(this, EventArgs.Empty); }
            protected override double Light { get { return Focused && ShowFocusCues ? 1 : 0; } }
            protected override void OnMouseMove(MouseEventArgs e) { int i = Sheet.Allows(this) ? Under(e.X) : -1; if (i != over) { over = i; Invalidate(); } base.OnMouseMove(e); }
            protected override void OnMouseLeave(EventArgs e) { over = -1; Invalidate(); base.OnMouseLeave(e); }
            protected override void OnGotFocus(EventArgs e) { Invalidate(); base.OnGotFocus(e); }
            protected override void OnLostFocus(EventArgs e) { Invalidate(); base.OnLostFocus(e); }
            protected override void OnMouseClick(MouseEventArgs e) { base.OnMouseClick(e); if (e.Button == MouseButtons.Left) Pick(Under(e.X)); }
            protected override bool IsInputKey(Keys k) { return k == Keys.Left || k == Keys.Right || base.IsInputKey(k); }
            protected override void OnKeyDown(KeyEventArgs e) { if (e.KeyCode == Keys.Left) Pick(index - 1); else if (e.KeyCode == Keys.Right) Pick(index + 1); base.OnKeyDown(e); }

            protected override void OnPaint(PaintEventArgs e)
            {
                base.OnPaint(e);
                var g = e.Graphics; var bar = Bar; int w = bar.Width / names.Length, r = Px(6);
                using (var p = IconButton.Rounded(bar, r)) using (var b = new SolidBrush(Color.FromArgb(62, 65, 76))) g.FillPath(b, p);
                if (index >= 0) using (var p = IconButton.Rounded(new Rectangle(bar.X + (int)Math.Round(at * w) + Px(2), bar.Y + Px(2), w - Px(4), bar.Height - Px(4)), r - Px(1))) using (var b = new SolidBrush(Accent)) g.FillPath(b, p);
                for (int i = 0; i < names.Length; i++)
                    TextRenderer.DrawText(g, names[i], Font, new Rectangle(bar.X + i * w, bar.Y, w, bar.Height), i == index ? Color.FromArgb(20, 20, 20) : i == over ? Color.White : TextColor, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.NoPrefix);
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
                HintPopup.Attach(Button, Hint);
            }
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
