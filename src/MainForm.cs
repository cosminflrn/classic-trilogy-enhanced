// Classic Trilogy Enhanced - launcher window.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Cte
{
    public partial class MainForm : Form
    {
        private static readonly Color Dark = Color.FromArgb(18, 19, 23);
        private static readonly Color CardColor = Color.FromArgb(30, 32, 38);
        private static readonly Color CardHover = Color.FromArgb(38, 40, 48);
        private static readonly Color Line = Color.FromArgb(52, 55, 64);
        private static readonly Color TextColor = Color.FromArgb(236, 236, 238);
        private static readonly Color Muted = Color.FromArgb(140, 143, 152);
        private static readonly Color Accent = Color.FromArgb(246, 196, 72);

        private readonly Settings settings = Settings.Load();
        private List<Disc> discs = new List<Disc>();
        private readonly Dictionary<string, Label> cardStatus = new Dictionary<string, Label>();
        private readonly Dictionary<string, Button> cardButton = new Dictionary<string, Button>();
        private readonly Dictionary<string, Button> cardMore = new Dictionary<string, Button>();
        private readonly Dictionary<string, CheckMark> cardCheck = new Dictionary<string, CheckMark>();

        private readonly Button installAllButton;
        private readonly GlyphButton newsButton, logButton, centerButton, settingsButton;
        private readonly ThinProgress progress;
        private bool busy, playing;
        // Busy with a game's switches only: a few seconds in the background, and nothing on the page shows it (owner, 2027-01-01: the page flickered and
        // the waiting cursor came). What's clicked meanwhile waits for it (Settled).
        private bool switching;
        private bool Locked { get { return busy && !switching; } }
        private async Task Settled() { while (switching) await Task.Delay(30); }
        // "All on" or "All off" on its way: the check shows it from the click on
        private readonly Dictionary<string, Tuple<bool>> heading = new Dictionary<string, Tuple<bool>>();
        private System.Threading.CancellationTokenSource installCts;   // an install is running: "Install all" is "Cancel install"
        private DateTime installStarted;
        // Files found missing or changed, per game: shown on its card until it is reinstalled
        private readonly Dictionary<string, List<Integrity.Problem>> damaged = new Dictionary<string, List<Integrity.Problem>>();
        private string blockedMessage;
        private readonly List<string> pendingWarnings = new List<string>();

        private void ShowPendingWarnings()
        {
            if (pendingWarnings.Count == 0) return;
            Dialog.Show(this, string.Join("\n\n", pendingWarnings), App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
            pendingWarnings.Clear();
        }

        public MainForm()
        {
            AutoScaleDimensions = new SizeF(96F, 96F);
            AutoScaleMode = AutoScaleMode.Dpi;
            Text = App.Name;
            ClientSize = new Size(900, 510);
            FormBorderStyle = FormBorderStyle.FixedSingle;   // Windows' own title bar (owner, 2026-12-18), dark
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = Dark;
            ForeColor = TextColor;
            Font = new Font("Segoe UI", 10F);
            DoubleBuffered = true;
            try { Icon = Icon.ExtractAssociatedIcon(App.ExePath); } catch { }
            HandleCreated += (s, e) => WinApi.DarkTitle(Handle, Dark);
            Sheet.Main = this;
            var blank = new Panel { BackColor = Dark, Visible = false };   // over everything while a full pop-up is shown
            Controls.Add(blank);
            Banner banner = null;
            Sheet.Cover = on =>
            {
                if (blank.IsDisposed) return;
                if (on) { blank.BackColor = PopBack; blank.Bounds = new Rectangle(0, 0, banner.Width, Math.Max(logView.Top, ClientSize.Height)); blank.BringToFront(); }
                blank.Visible = on;
                if (on) blank.Update();
            };
            Place.Launcher = () => RectangleToScreen(new Rectangle(0, 0, ClientSize.Width, logView.Top));

            banner = new Banner { Location = new Point(0, 0), Size = new Size(900, 281) };
            using (var st = typeof(MainForm).Assembly.GetManifestResourceStream("banner.png"))
                if (st != null) banner.Picture = new Bitmap(new MemoryStream(ReadAll(st)));
            Controls.Add(banner);

            // three of 276 with 16 between: as wide as the line under them (owner, 2027-01-01: the right card ended 6 short of it)
            int x = 20;
            foreach (var g in Games.All)
            {
                var card = new RoundPanel { Location = new Point(x, 297), Size = new Size(276, 140), BackColor = Dark, Fill = CardColor };
                card.Controls.Add(new Label { Text = g.Name, Font = new Font("Segoe UI Semibold", 13F), Location = new Point(16, 14), AutoSize = true, BackColor = Color.Transparent });
                var status = new Label { ForeColor = Muted, Font = new Font("Segoe UI", 9.5F), Location = new Point(16, 44), Size = new Size(244, 36), BackColor = Color.Transparent };
                card.Controls.Add(status);
                // all of the game's settings on or not, at a glance (owner, 2026-12-18)
                var check = new CheckMark { Location = new Point(228, 12), Size = new Size(32, 32), Visible = false };
                var forCheck = g;
                // the check and the X switch all off and on, the ring (some on, some off) opens the settings (owner, 2027-01-01)
                HintPopup.Attach(check, () => AllOn(forCheck) ? "All settings on" : AllOff(forCheck) ? "All settings off" : "Not all settings on");
                check.Click += async (s, e) =>
                {
                    HintPopup.HideNow();
                    if (Locked || playing) return;
                    bool on = AllOn(forCheck);
                    if (on || AllOff(forCheck)) await SetAll(forCheck, !on); else ShowGameSettings(forCheck);
                };
                card.Controls.Add(check);
                cardCheck[g.Key] = check;

                var button = AccentButton("Install", new Point(16, 86), new Size(244, 40), 11F);
                button.Tag = g;
                button.Click += async (s, e) => await OnGameButton((GameDef)((Button)s).Tag);
                card.Controls.Add(button);

                var more = GhostButton("\uE713", new Point(218, 86), new Size(42, 40));   // gear: the game's settings
                more.Visible = false;
                var game = g;
                more.Click += (s, e) => { HintPopup.HideNow(); ShowGameSettings(game); };
                HintPopup.Attach(more, () => game.Name + " Settings");
                card.Controls.Add(more);

                Controls.Add(card);
                cardStatus[g.Key] = status;
                cardButton[g.Key] = button;
                cardMore[g.Key] = more;
                x += 292;
            }

            progress = new ThinProgress { Location = new Point(20, 451), Size = new Size(860, 3) };   // always there (owner, 2027-01-01: he likes the line)
            Controls.Add(progress);

            installAllButton = AccentButton("Install all", new Point(20, 464), new Size(180, 34), 10F);
            installAllButton.Click += async (s, e) =>
            {
                if (installCts != null)
                {
                    if ((DateTime.Now - installStarted).TotalSeconds < 1) return;   // the second click of a double click on Install all
                    installCts.Cancel();
                    UpdateCards();
                    return;
                }
                if (updateCts != null) { updateCts.Cancel(); installAllButton.Enabled = false; installAllButton.Text = "Cancelling..."; return; }
                await OnInstallAll();
            };
            ((IconButton)installAllButton).Glyph = '\uE896';
            Controls.Add(installAllButton);

            // bottom right: what's new (owner, 2027-01-01), the log, centre the window, the launcher's settings
            newsButton = (GlyphButton)GhostButton("\uE734", new Point(694, 464), new Size(42, 34));
            HintPopup.Attach(newsButton, () => "What's new");
            newsButton.Click += (s2, e2) => Dialog.Show(this, News(null, "What's new in " + App.Version), App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
            logButton = (GlyphButton)GhostButton("\uE8A5", new Point(742, 464), new Size(42, 34));
            logButton.Click += (s2, e2) => { HintPopup.HideNow(); ToggleLog(); };
            HintPopup.Attach(logButton, () => logOpen ? "Hide log" : "Show log");
            centerButton = (GlyphButton)GhostButton("\uE9A6", new Point(790, 464), new Size(42, 34));
            centerButton.Click += (s2, e2) => { HintPopup.HideNow(); CenterWindow(); };
            HintPopup.Attach(centerButton, () => "Center window");
            LocationChanged += (s2, e2) => SeeMiddle();
            SizeChanged += (s2, e2) => SeeMiddle();
            Shown += (s2, e2) => SeeMiddle();
            Activated += (s2, e2) => SeeMiddle();   // another resolution or taskbar meanwhile
            settingsButton = (GlyphButton)GhostButton("\uE713", new Point(838, 464), new Size(42, 34));
            settingsButton.Click += (s2, e2) => ShowLauncherSettings();
            // hovering looks for an update (owner, 2026-12-31), at most once a minute
            Func<string> hint = () => "Version " + App.Version + (checkingRemote ? " - checking..." : remoteVersion == null ? "" : remoteVersion > App.Version ? " - " + remoteVersion + " is out" : " - latest");
            HintPopup.Attach(settingsButton, hint);
            settingsButton.MouseEnter += async (s2, e2) =>
            {
                if (checkingRemote || (DateTime.Now - remoteChecked).TotalSeconds < 60) return;
                var look = RefreshRemoteVersion();
                Action show = () => { if (!settingsButton.IsDisposed && settingsButton.Visible && settingsButton.ClientRectangle.Contains(settingsButton.PointToClient(Cursor.Position)) && Form.ActiveForm == this) HintPopup.ShowNear(settingsButton, hint()); };
                show();
                await look;
                show();
            };
            Controls.AddRange(new Control[] { newsButton, logButton, centerButton, settingsButton });

            foreach (var c in new Control[] { this, banner }) c.MouseDown += (s, e) => { if (e.Button == MouseButtons.Left && (s != this || GetChildAtPoint(e.Location) == null)) {   /* a press on a button that is off comes here too */ topBeforeLog = null; WinApi.DragWindow(Handle); } };

            logView = new LogView() { Location = new Point(20, BaseHeight), Size = new Size(860, LogMin), Visible = false };
            Controls.Add(logView);

            Opacity = 0;
            Shown += (s, e) => Motion.Run(this, "fade", 0, 1, 260, Motion.Out, v => Opacity = v);
            Shown += async (s, e) => await OnShown();
            // the system menu (and so the X's state) can be rebuilt when the window is minimized or restored: greyed again
            Resize += (s, e) => { CanClose(); Settle(); };
            Activated += (s, e) => CanClose();
            // While a game runs the launcher isn't closed: it keeps the frame limiter and settings held, collects the logs and puts
            // things back when the game exits (owner). End task (Task Manager asks first) and Alt+F4 get an explanation and a
            // choice; a process ended by force can't be asked, the game then ends with it (Launch.Tie). Windows shutting
            // down still closes it.
            FormClosing += (s, e) =>
            {
                if (e.CloseReason == CloseReason.WindowsShutDown) return;
                if (Sheet.AnyOpen && e.CloseReason == CloseReason.UserClosing) { e.Cancel = true; return; }   // a pop-up is open: closed first
                if (closeAnyway || (!playing && installCts == null)) return;
                e.Cancel = true;
                BeginInvoke((Action)AskClose);   // answered later: a window that doesn't reply at once counts as hung
            };
        }

        private bool closeAnyway, asking;
        private void AskClose()
        {
            if (asking) return;
            if (!playing) { if (installCts != null) Dialog.Show(this, WhyNotClose(), App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
            asking = true;
            var answer = Dialog.Show(this, playingName + " is running, and closing the launcher closes it too.\n\nAnything since your last save would be lost.", App.Name,
                MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2, "Close both", "Keep playing");
            asking = false;
            if (!playing) return;   // the game ended meanwhile
            if (answer == DialogResult.Yes) { closeAnyway = true; Close(); }
        }

        private string playingName;
        private string WhyNotClose()
        {
            return playing ? playingName + " is running. Closing the launcher would close the game too, so close the game first."
                : "Installing: press Cancel install first.";
        }

        private void CanClose()
        {
            bool yes = !playing && installCts == null;
            WinApi.CloseButton(Handle, yes);   // the title bar's X, greyed while a game runs or an install is on
        }

        private readonly LogView logView;
        private const int BaseHeight = 510, LogMin = 200;
        private int? topBeforeLog;   // the log moved the window up to fit: where it goes back to

        // Glides to the middle of the screen. Only the launcher itself counts, not the log under it (owner, 2026-12-17): an open log
        // takes the room that is left down to the taskbar.
        // Smooth (owner, 2026-12-18): only the position changes on the way unless the log needs a new height, and the window isn't redrawn
        // while it moves.
        // Where the middle of the screen is for the launcher (without its log)
        private Point Middle()
        {
            var a = Screen.FromControl(this).WorkingArea;
            return new Point(a.Left + Math.Max(0, (a.Width - Width) / 2), a.Top + Math.Max(0, (a.Height - logView.Top - Chrome) / 2));
        }

        // The button is grey while the launcher isn't there (owner, 2027-01-01)
        private void SeeMiddle()
        {
            if (!IsHandleCreated || WinApi.Minimized(Handle)) return;
            var to = Middle();
            centerButton.Lit = Math.Abs(Left - to.X) > 2 || Math.Abs(Top - to.Y) > 2;
        }

        private void CenterWindow()
        {
            var a = Screen.FromControl(this).WorkingArea;
            int chrome = Chrome;
            var to = Middle();
            var from = Location;
            topBeforeLog = null;
            int h0 = Height, h1 = chrome + (logView.Visible ? logView.Top + LogRoom(a, to.Y) + logView.Left : logView.Top);
            if (h1 > h0) logView.Height = h1 - chrome - logView.Top - logView.Left;
            if (h0 == h1) { Glide(from, to); return; }
            Motion.Run(this, "move", 0, 1, 360, Motion.InOut,
                t => PlaceAt((int)Math.Round(from.X + (to.X - from.X) * t), (int)Math.Round(from.Y + (to.Y - from.Y) * t), (int)Math.Round(h0 + (h1 - h0) * t)),
                () => { if (logView.Visible) logView.Height = h1 - chrome - logView.Top - logView.Left; });
        }

        // A step of the window's own moves. Minimized meanwhile, Windows' tiny stand-in (160 pixels wide) must never be resized: the launcher
        // stayed squashed after that (owner, 2026-12-18). The last step waits until the window is back.
        private Action whenBack;
        private void PlaceAt(int? x, int y, int height)
        {
            if (WinApi.Minimized(Handle)) { whenBack = () => SetBounds(x ?? Left, y, Width, height); return; }
            whenBack = null;
            SetBounds(x ?? Left, y, Width, height);
        }
        private void Settle()
        {
            if (!IsHandleCreated) return;
            if (WinApi.Minimized(Handle))
            {
                if (gliding) { gliding = false; glideId++; var to = glideTo; whenBack = () => Location = to; }
                return;
            }
            if (whenBack == null) return;
            var go = whenBack; whenBack = null;
            BeginInvoke(go);   // once the window has its own size again
        }

        // The glide itself (owner, 2026-12-18: "smoother, it stutters"): one step per frame the screen shows (DwmFlush waits for
        // the next one), from a thread of its own so nothing on the window holds it up, eased in and out
        [System.Runtime.InteropServices.DllImport("dwmapi.dll")] private static extern int DwmFlush();
        private volatile int glideId;
        private volatile bool gliding;
        private Point glideTo;
        private void Glide(Point from, Point to)
        {
            int id = ++glideId;
            IntPtr hwnd = Handle;
            glideTo = to; gliding = true;
            new System.Threading.Thread(() =>
            {
                var clock = Stopwatch.StartNew();
                const double ms = 450;
                while (id == glideId && !WinApi.Minimized(hwnd))
                {
                    double u = Math.Min(1, clock.Elapsed.TotalMilliseconds / ms), e = u * u * u * (u * (u * 6 - 15) + 10);
                    WinApi.MoveSoon(hwnd, (int)Math.Round(from.X + (to.X - from.X) * e), (int)Math.Round(from.Y + (to.Y - from.Y) * e));
                    if (u >= 1) { if (id == glideId) gliding = false; break; }
                    // DwmFlush can also come back at once (screen off, Wine): steps by the thousand would pile up in the window's queue
                    double before = clock.Elapsed.TotalMilliseconds;
                    try { DwmFlush(); } catch { }
                    if (clock.Elapsed.TotalMilliseconds - before < 1) System.Threading.Thread.Sleep(5);
                }
            }) { IsBackground = true }.Start();
        }

        // A settings pop-up keeps the launcher's title bar lit (owner, 2026-12-18: "settings take the focus off the window");
        // only leaving for another program dims it
        private bool appAway;
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern IntPtr SendMessage(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam);
        protected override void WndProc(ref Message m)
        {
            if (m.Msg == 0x0231 /* WM_ENTERSIZEMOVE */) { glideId++; gliding = false; }   // dragged by hand: the glide stops
            if (m.Msg == 0x0046 /* WM_WINDOWPOSCHANGING */ && Sheet.AnyOpen && IsHandleCreated && WindowState == FormWindowState.Normal)
            {
                var wp = (WindowPos)System.Runtime.InteropServices.Marshal.PtrToStructure(m.LParam, typeof(WindowPos));
                if ((wp.flags & 0x0002 /* NOMOVE */) == 0 && wp.x > -30000 /* being minimized */) Sheet.Shift(wp.x - Left, wp.y - Top);
            }
            if (m.Msg == 0x001C /* WM_ACTIVATEAPP */)
            {
                appAway = m.WParam == IntPtr.Zero;
                if (Sheet.AnyOpen && IsHandleCreated) SendMessage(Handle, 0x0086, appAway ? IntPtr.Zero : (IntPtr)1, IntPtr.Zero);
            }
            if (m.Msg == 0x0086 /* WM_NCACTIVATE */ && m.WParam == IntPtr.Zero && Sheet.AnyOpen && !appAway) m.WParam = (IntPtr)1;
            base.WndProc(ref m);
        }

#pragma warning disable 0649   // filled by Windows
        private struct WindowPos { public IntPtr hwnd, after; public int x, y, cx, cy; public uint flags; }
#pragma warning restore 0649

        private int Chrome { get { return Height - ClientSize.Height; } }   // the title bar and frame
        private int LogRoom(Rectangle area, int top) { return Math.Max(logView.Top * LogMin / BaseHeight, area.Bottom - top - Chrome - logView.Top - logView.Left); }

        private bool logOpen;

        // Shows or hides the log under the cards: the window slides open down to the taskbar and shut again. With too little room
        // it moves up meanwhile, and back when the log closes.
        private void ToggleLog()
        {
            logOpen = !logOpen;
            logButton.Active = logOpen;
            var a = Screen.FromControl(this).WorkingArea;
            int chrome = Chrome, h0 = Height, h1 = chrome + logView.Top, y0 = Top, y1 = Top;
            if (logOpen)
            {
                logView.Height = LogRoom(a, Top);
                h1 = chrome + logView.Bottom + logView.Left;
                if (Top + h1 > a.Bottom) { topBeforeLog = Top; y1 = Math.Max(a.Top, a.Bottom - h1); }
                logView.Visible = true;
            }
            else if (topBeforeLog != null) { y1 = topBeforeLog.Value; topBeforeLog = null; }
            Motion.Run(this, "move", 0, 1, 260, Motion.Out,
                t => PlaceAt(null, (int)Math.Round(y0 + (y1 - y0) * t), (int)Math.Round(h0 + (h1 - h0) * t)),
                () => { if (!logOpen) logView.Visible = false; });
        }

        private async Task SetAll(GameDef g, bool on)
        {
            if (Locked) return;
            var mine = heading[g.Key] = Tuple.Create(on);
            UpdateCards();
            await Settled();
            Tuple<bool> last;
            if (!heading.TryGetValue(g.Key, out last) || !ReferenceEquals(last, mine)) return;   // clicked again meanwhile: only the last one counts
            if (busy) { heading.Remove(g.Key); UpdateCards(); return; }
            // one line in the log, not one per switch (owner): what the switches write is held and only failures kept
            Log.Hold();
            try
            {
                await SwitchTo(g, AllSwitches.Where(sw => Ticked(g, sw) != on).ToList(), on);
            }
            finally
            {
                foreach (var l in Log.Release()) if (l.IndexOf("fail", StringComparison.OrdinalIgnoreCase) >= 0 || l.IndexOf("error", StringComparison.OrdinalIgnoreCase) >= 0) Log.Write(l);
            }
            foreach (var o in ModOptions.All.Where(o => o.For(g.Key))) SetOption(g, o, on);
            settings.Save();
            if (heading.TryGetValue(g.Key, out last) && ReferenceEquals(last, mine)) heading.Remove(g.Key);
            UpdateCards();
        }

        // Windows 11's icon font, or Windows 10's
        internal static readonly string IconFont = new System.Drawing.Text.InstalledFontCollection().Families
            .Any(f => f.Name == "Segoe Fluent Icons") ? "Segoe Fluent Icons" : "Segoe MDL2 Assets";


        // Menu icons: a blank placeholder image (for spacing) that remembers its glyph;
        // DarkRenderer draws the glyph itself, directly on the menu, so it stays crisp at any scaling
        private static readonly Dictionary<Image, Tuple<char, Color?>> glyphs = new Dictionary<Image, Tuple<char, Color?>>();

        private static readonly Dictionary<string, Image> glyphCache = new Dictionary<string, Image>();

        private static Image Glyph(char c, Color? color = null)
        {
            string key = c + "|" + (color.HasValue ? color.Value.ToArgb().ToString() : "");
            Image bmp;
            if (glyphCache.TryGetValue(key, out bmp)) return bmp;
            bmp = new Bitmap(20, 20);
            glyphs[bmp] = Tuple.Create(c, color);
            glyphCache[key] = bmp;
            return bmp;
        }

        private class DarkRenderer : ToolStripProfessionalRenderer
        {
            public DarkRenderer() : base(new DarkColors()) { RoundedEdges = true; }

            protected override void OnRenderItemImage(ToolStripItemImageRenderEventArgs e)
            {
                Tuple<char, Color?> gl;
                if (e.Image == null || !glyphs.TryGetValue(e.Image, out gl)) { base.OnRenderItemImage(e); return; }
                Color ink = !e.Item.Enabled ? Color.FromArgb(90, 93, 102) : gl.Item2 ?? TextColor;
                using (var f = new Font(IconFont, 11F))
                    TextRenderer.DrawText(e.Graphics, gl.Item1.ToString(), f, e.ImageRectangle, ink,
                        TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
            }

            protected override void OnRenderArrow(ToolStripArrowRenderEventArgs e)
            {
                e.ArrowColor = e.Item != null && !e.Item.Enabled ? Color.FromArgb(90, 93, 102) : TextColor;
                base.OnRenderArrow(e);
            }

                        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
            {
                if (!e.Item.Enabled) e.TextColor = Color.FromArgb(110, 113, 122);
                base.OnRenderItemText(e);
            }

            // Rounded hover highlight instead of a square block
            protected override void OnRenderMenuItemBackground(ToolStripItemRenderEventArgs e)
            {
                if (!e.Item.Selected || !e.Item.Enabled) return;
                var r = new Rectangle(4, 1, e.Item.Width - 8, e.Item.Height - 2);
                e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using (var path = IconButton.Rounded(r, 5))
                using (var b = new SolidBrush(CardHover)) e.Graphics.FillPath(b, path);
            }
        }

        private static byte[] ReadAll(Stream s)
        {
            using (var m = new MemoryStream()) { s.CopyTo(m); return m.ToArray(); }
        }

        private static IconButton AccentButton(string text, Point at, Size size, float fontSize)
        {
            return new IconButton { Text = text, Location = at, Size = size, Cursor = Cursors.Hand, Font = new Font("Segoe UI Semibold", fontSize) };
        }

        // Yellow button that draws its icon and label as one centred unit
        internal class IconButton : Button
        {
            private readonly Glow glow;
            public char? Glyph { get; set; }
            public const char PlayShape = '\u25B6';   // drawn as a vector triangle, not a font glyph

            public IconButton()
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
                FlatStyle = FlatStyle.Flat;
                FlatAppearance.BorderSize = 0;
                glow = new Glow(this);
            }

            protected override bool ShowFocusCues { get { return false; } }

            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                g.Clear(SurfaceOf(this));
                Color surface = SurfaceOf(this);
                Color own = Accent;   // yellow with black text on every game (owner, 2026-12-18: the per-game colours went again)
                Color fill = !Enabled ? Motion.Mix(own, surface, 0.5)   // dimmed
                           : glow.Down ? Motion.Mix(own, Color.Black, 0.1) : Motion.Mix(own, Color.White, glow.Heat * 0.3);
                Color ink = Color.FromArgb(20, 20, 20);   // the same also when disabled
                // A solid shape looks brighter than thin letters in the same colour, so when disabled
                // the triangle is drawn a step closer to the button colour to look the same as the text
                Color shapeInk = ink;
                g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using (var path = Rounded(new Rectangle(0, 0, Width - 1, Height - 1), 6))
                using (var b = new SolidBrush(fill)) g.FillPath(b, path);

                var flags = TextFormatFlags.NoPadding | TextFormatFlags.SingleLine | TextFormatFlags.VerticalCenter;
                Size textSize = TextRenderer.MeasureText(g, Text, Font, Size.Empty, flags);
                if (Glyph == null)
                {
                    TextRenderer.DrawText(g, Text, Font, ClientRectangle, ink, flags | TextFormatFlags.HorizontalCenter);
                    return;
                }
                if (Glyph.Value == PlayShape)
                {
                    // Play is drawn as a shape, so it is exactly the text colour in every state
                    int h = (int)Math.Round(Font.Height * 0.62), w = (int)Math.Round(h * 0.88), gap = 9;
                    int x = (Width - (w + gap + textSize.Width)) / 2, y = (Height - h) / 2;
                    using (var b = new SolidBrush(shapeInk))
                    using (var tri = new System.Drawing.Drawing2D.GraphicsPath())
                    {
                        tri.AddPolygon(new[] { new PointF(x, y), new PointF(x + w, y + h / 2f), new PointF(x, y + h) });
                        using (var pen = new Pen(shapeInk, 1.6f) { LineJoin = System.Drawing.Drawing2D.LineJoin.Round }) g.DrawPath(pen, tri);   // softens the corners
                        g.FillPath(b, tri);
                    }
                    TextRenderer.DrawText(g, Text, Font, new Rectangle(x + w + gap, 0, textSize.Width + 2, Height), ink, flags);
                    return;
                }
                using (var iconFont = new Font(IconFont, Font.Size * 0.95f))
                {
                    string glyph = Glyph.Value.ToString();
                    Size iconSize = TextRenderer.MeasureText(g, glyph, iconFont, Size.Empty, flags);
                    int gap = 8, total = iconSize.Width + gap + textSize.Width;
                    int x = (Width - total) / 2;
                    TextRenderer.DrawText(g, glyph, iconFont, new Rectangle(x, 1, iconSize.Width, Height), ink, flags);
                    TextRenderer.DrawText(g, Text, Font, new Rectangle(x + iconSize.Width + gap, 0, textSize.Width + 2, Height), ink, flags);
                }
            }

            internal static System.Drawing.Drawing2D.GraphicsPath Rounded(Rectangle r, int radius)
            {
                var p = new System.Drawing.Drawing2D.GraphicsPath();
                int d = radius * 2;
                p.AddArc(r.X, r.Y, d, d, 180, 90);
                p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
                p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
                p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
                p.CloseFigure();
                return p;
            }
        }

        private static Button GhostButton(string text, Point at, Size size)
        {
            return new GlyphButton { Text = text, Location = at, Size = size, Cursor = Cursors.Hand, Font = new Font(IconFont, 12F) };
        }

        // Outlined icon button, drawn by us in every state (Windows paints disabled flat buttons black)
        internal class GlyphButton : Button
        {
            private readonly Glow glow;
            private bool active;
            private bool badge;
            public bool Badge { get { return badge; } set { if (badge != value) { badge = value; Invalidate(); } } }   // a small "!" in the corner
            public char? Icon;   // beside a text (the second button of a dialog)
            // Active: filled, icon in the accent colour (the log button while the log is open; an update to get)
            public bool Active { get { return active; } set { if (active != value) { active = value; Invalidate(); } } }

            // Lit: filled grey, the icon as it is (the center button while the launcher is off the middle)
            private bool lit;
            public bool Lit { get { return lit; } set { if (lit != value) { lit = value; Invalidate(); } } }

            public GlyphButton()
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
                FlatStyle = FlatStyle.Flat;
                FlatAppearance.BorderSize = 0;
                glow = new Glow(this);
            }

            protected override bool ShowFocusCues { get { return false; } }
            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                Color bg = SurfaceOf(this);
                g.Clear(bg);
                g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                Color fill = !Enabled ? bg : glow.Down ? Line : Motion.Mix(lit ? Color.FromArgb(62, 65, 76) : active ? Line : bg, lit ? Color.FromArgb(78, 82, 95) : active ? Color.FromArgb(62, 65, 76) : CardHover, glow.Heat);
                using (var path = IconButton.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), 6))
                {
                    using (var b = new SolidBrush(fill)) g.FillPath(b, path);
                    using (var p = new Pen(Enabled ? Line : Color.FromArgb(42, 44, 52))) g.DrawPath(p, path);
                }
                if (Icon != null)
                {
                    var f = TextFormatFlags.NoPadding | TextFormatFlags.SingleLine | TextFormatFlags.VerticalCenter;
                    using (var icon = new Font(IconFont, Font.Size * 0.95f))
                    {
                        string s = Icon.Value.ToString();
                        int iw = TextRenderer.MeasureText(g, s, icon, Size.Empty, f).Width, tw = TextRenderer.MeasureText(g, Text, Font, Size.Empty, f).Width, gap = 7, x = (Width - iw - gap - tw) / 2;
                        Color c = Enabled ? TextColor : Color.FromArgb(90, 93, 102);
                        TextRenderer.DrawText(g, s, icon, new Rectangle(x, 1, iw + 2, Height), c, f);
                        TextRenderer.DrawText(g, Text, Font, new Rectangle(x + iw + gap, 0, tw + 2, Height), c, f);
                    }
                    return;
                }
                TextRenderer.DrawText(g, Text, Font, ClientRectangle, !Enabled ? Color.FromArgb(90, 93, 102) : active ? Accent : TextColor,
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
                if (!badge) return;
                int d = Math.Max(12, Height * 14 / 34);
                var at = new Rectangle(Width - d - 2, 2, d, d);
                using (var b = new SolidBrush(Accent)) g.FillEllipse(b, at);
                using (var f = new Font("Segoe UI", d * 0.72f, FontStyle.Bold, GraphicsUnit.Pixel))
                    TextRenderer.DrawText(g, "!", f, at, Color.FromArgb(20, 20, 20), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
            }
        }

        // The picture on top: also what the window is moved by
        private sealed class Banner : Control
        {
            public Bitmap Picture;
            private Bitmap scaled;
            public Banner() { SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true); }
            public void Draw(Graphics g, int dx, int dy)
            {
                if (Picture == null) { g.Clear(Dark); return; }
                if (scaled == null || scaled.Size != Size)
                {
                    if (scaled != null) scaled.Dispose();
                    scaled = new Bitmap(Width, Height);
                    using (var k = Graphics.FromImage(scaled))
                    {
                        k.Clear(Dark);
                        k.InterpolationMode = System.Drawing.Drawing2D.InterpolationMode.HighQualityBicubic;
                        float z = Math.Max((float)Width / Picture.Width, (float)Height / Picture.Height) * 1.008f;   // past the edges: no dark line from the smoothing
                        k.DrawImage(Picture, (Width - Picture.Width * z) / 2, (Height - Picture.Height * z) / 2, Picture.Width * z, Picture.Height * z);
                    }
                }
                g.DrawImageUnscaled(scaled, -dx, -dy);
            }
            protected override void OnPaint(PaintEventArgs e) { Draw(e.Graphics, 0, 0); }
        }

        private static ContextMenuStrip DarkMenu()
        {
            var m = new ContextMenuStrip { Renderer = new DarkRenderer(), ShowImageMargin = true, ImageScalingSize = new Size(20, 20), Font = new Font("Segoe UI", 10F) };
            m.ForeColor = TextColor;
            m.Padding = new Padding(4);
            m.ItemAdded += (s, e) => { e.Item.ForeColor = TextColor; e.Item.Padding = new Padding(6, 4, 6, 4); };
            m.HandleCreated += (s, e) => { WinApi.Round(m.Handle); WinApi.NoBorder(m.Handle); };
            m.Opened += (s, e) => { WinApi.Round(m.Handle); WinApi.NoBorder(m.Handle); };
            return m;
        }

        internal static ContextMenuStrip DarkContextMenu() { return DarkMenu(); }
        internal static Image MenuGlyph(char c) { return Glyph(c); }

        private class DarkColors : ProfessionalColorTable
        {
            public override Color ToolStripDropDownBackground => CardColor;
            public override Color MenuBorder => CardColor;   // no outline (owner)
            public override Color MenuItemBorder => CardHover;
            public override Color MenuItemSelected => CardHover;
            public override Color SeparatorDark => Line;
            public override Color SeparatorLight => CardColor;
            public override Color ImageMarginGradientBegin => CardColor;
            public override Color ImageMarginGradientMiddle => CardColor;
            public override Color ImageMarginGradientEnd => CardColor;
        }

        // A surface with smooth (anti-aliased) rounded corners; BackColor is what's behind it
        internal class RoundPanel : Panel
        {
            public Color Fill { get; set; }
            public int Radius { get; set; }
            public RoundPanel()
            {
                Radius = 12;
                SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw | ControlStyles.UserPaint, true);
            }
            protected override void OnPaintBackground(PaintEventArgs e)
            {
                e.Graphics.Clear(BackColor);
                e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using (var path = IconButton.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), Radius))
                using (var b = new SolidBrush(Fill)) e.Graphics.FillPath(b, path);
            }
        }

        // The check, X or ring on a game's card: a button, lit while the pointer is on it
        private sealed class CheckMark : Control
        {
            private readonly Glow glow;
            public CheckMark()
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.StandardClick, true);
                SetStyle(ControlStyles.Selectable | ControlStyles.StandardDoubleClick, false);
                Font = new Font(IconFont, 13F); Cursor = Cursors.Hand;
                glow = new Glow(this);
            }
            protected override void OnTextChanged(EventArgs e) { base.OnTextChanged(e); Invalidate(); }
            protected override void OnForeColorChanged(EventArgs e) { base.OnForeColorChanged(e); Invalidate(); }
            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                Color bg = SurfaceOf(this);
                g.Clear(bg);
                g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using (var p = IconButton.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), 6)) using (var b = new SolidBrush(glow.Down ? Line : Motion.Mix(bg, Color.FromArgb(50, 53, 62), glow.Heat))) g.FillPath(b, p);
                TextRenderer.DrawText(g, Text, Font, ClientRectangle, Enabled ? ForeColor : Motion.Mix(bg, ForeColor, 0.45), TextFormatFlags.NoPadding | TextFormatFlags.SingleLine | TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            }
        }

        // The colour a custom button sits on
        internal static Color SurfaceOf(Control c)
        {
            var p = c.Parent;
            if (p == null) return Dark;
            var rp = p as RoundPanel;
            return rp != null ? rp.Fill : p.BackColor;
        }

        // A thin accent line instead of the stock progress bar
        private class ThinProgress : Control
        {
            private int value;
            private double shown;
            public ThinProgress() { DoubleBuffered = true; BackColor = Line; }
            public int Value
            {
                get { return value; }
                set
                {
                    int v = Math.Max(0, Math.Min(100, value));
                    if (v == this.value) return;
                    bool back = v < this.value;
                    this.value = v;
                    Motion.Run(this, "bar", shown, v, back ? 1 : 250, Motion.Out, x => { shown = x; Invalidate(); });
                }
            }
            protected override void OnPaint(PaintEventArgs e)
            {
                using (var b = new SolidBrush(Accent)) e.Graphics.FillRectangle(b, 0, 0, (float)(Width * shown / 100), Height);
            }
        }

        // ---- status helpers (safe from any thread) ----

        // What an install is doing stands on its game's card; there's no status line any more (owner, 2027-01-01)
        private GameDef installing;
        private void Report(string message, int percent)
        {
            if (InvokeRequired) { BeginInvoke(new Action(() => Report(message, percent))); return; }
            if (message != null && installing != null) cardStatus[installing.Key].Text = message.StartsWith(installing.Name + ": ") ? message.Substring(installing.Name.Length + 2) : message;
            if (percent >= 0) progress.Value = percent;
        }

        private void Status(string message) { Report(message, -1); }

        private void SetBusy(bool on)
        {
            busy = on;
            foreach (var b in cardButton.Values) b.Enabled = !on;
            foreach (var b in cardMore.Values) b.Enabled = !on;
            foreach (var c in cardCheck.Values) c.Enabled = !on;
            installAllButton.Enabled = !on;
            settingsButton.Enabled = !on;
            UpdateVersionItem();
            if (!on) progress.Value = 0;
            UseWaitCursor = on && !playing;
            if (!on || installCts != null) UpdateCards();
        }

        private Disc InstallDisc(GameDef g) { return Installer.Find(discs, g.Key, g.InstallRole); }

        private IEnumerable<GameDef> Installable()
        {
            return Games.All.Where(g => !Installer.IsInstalled(settings, g) && InstallDisc(g) != null);
        }

        private void UpdateCards()
        {
            foreach (var g in Games.All)
            {
                bool installed = Installer.IsInstalled(settings, g);
                bool hasInstall = InstallDisc(g) != null;
                bool hasPlay = Installer.Find(discs, g.Key, g.PlayRole) != null;
                var b = cardButton[g.Key];
                ((IconButton)b).Glyph = installed ? IconButton.PlayShape : '\uE896';
                b.Invalidate();
                if (installed)
                {
                    b.Text = "Play";
                    cardStatus[g.Key].Text = Bad(g) == null ? "Ready to play" : "Files changed: reinstall it (gear)";
                }
                else
                {
                    b.Text = "Install";
                    cardStatus[g.Key].Text = installCts == null && settings.Get(g.Key + ".installing") == "1" ? "Install was interrupted: install it again" : !hasInstall ? "Disk not found in your disk folder"
                        : "Ready to install from your disk" + (g.Key != "gtasa" && !hasPlay ? " • Play disk missing" : "");
                }
                if (!installed && !hasInstall) { b.Text = "Choose disk folder"; ((IconButton)b).Glyph = '\uE958'; }
                b.Enabled = !Locked;
                b.Width = (int)Math.Round((installed ? 196 : 244) * DeviceDpi / 96f);
                cardMore[g.Key].Visible = installed;
                cardMore[g.Key].Enabled = cardCheck[g.Key].Enabled = !Locked;
                bool allOn = installed && AllOn(g), allOff = installed && !allOn && AllOff(g);
                cardCheck[g.Key].Visible = installed;
                cardCheck[g.Key].Text = allOn ? "\uE73E" : allOff ? "\uE711" : "\uEA3A";   // check / X / empty ring
                cardCheck[g.Key].ForeColor = allOn ? GoodGreen : allOff ? BadRed : Muted;
            }
            if (installCts != null)
            {
                ((IconButton)installAllButton).Glyph = '\uE711';
                installAllButton.Text = installCts.IsCancellationRequested ? "Cancelling..." : "Cancel install";
                installAllButton.Visible = true;
                installAllButton.Enabled = !installCts.IsCancellationRequested;
                return;
            }
            ((IconButton)installAllButton).Glyph = '\uE896';
            int todo = Installable().Count();
            installAllButton.Visible = todo > 1;
            installAllButton.Enabled = !Locked && todo > 0;
            installAllButton.Text = "Install all (" + todo + ")";
        }

        // ---- startup ----

        private async Task OnShown()
        {
            Updater.CleanupOld();
            if (Games.All.Any(g => Installer.IsInstalled(settings, g))) UpdateCards();   // "Play", not "Install", also while updating
            try { Io.DeleteFolder(Installer.TempDir(settings)); } catch { }   // left by a power cut during an install
            Mods.Prefetch(settings);
            SetBusy(true);
            if (settings.AutoUpdate)
            {
                var remote = await Task.Run(() => Updater.Remote());
                remoteVersion = remote; remoteChecked = DateTime.Now;
                if (remote != null && remote > App.Version && await RunUpdate(remote))
                {
                    Process.Start(App.ExePath);
                    Close();
                    return;
                }
            }
            SetBusy(false);
            if (!string.IsNullOrEmpty(settings.DiscFolder)) await Scan();
            else if (!Games.All.Any(g => Installer.IsInstalled(settings, g))) { UpdateCards(); await SelectDiscFolder(); }   // asks only when there's nothing to play yet
            else UpdateCards();
            OfferOneFolder();
            await CheckGames();
            var first = Games.All.FirstOrDefault(g => g.Key == PlayFirst);
            PlayFirst = null;
            if (first != null && !busy && Installer.IsInstalled(settings, first)) await Play(first);
            ShowNews();
        }

        // After an update: what's new, once (owner, 2026-12-31). assets/whatsnew.txt: a line with the version, then "+ new", "! important fix";
        // versions with neither: only bug fixes. Every version since the last one shown; a new install shows nothing
        private void ShowNews()
        {
            if (IsDisposed || !Visible || settings.NewsFor == App.Version.ToString()) return;
            string text = settings.Existed ? News(settings.NewsFor) : null;
            settings.NewsFor = App.Version.ToString();
            settings.Save();
            if (text != null) Dialog.Show(this, text, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
        }

        internal static string News(string last, string title = null)
        {
            Version from, v = null;
            if (!Version.TryParse(last ?? "", out from)) from = null;
            var added = new List<string>(); var fixes = new List<string>();
            using (var st = typeof(MainForm).Assembly.GetManifestResourceStream("whatsnew.txt"))
            using (var r = new StreamReader(st))
                for (string l; (l = r.ReadLine()) != null;)
                {
                    Version w;
                    if (Version.TryParse(l.Trim(), out w)) { v = w; continue; }
                    if (v == null || v > App.Version || (from == null ? v != App.Version : v <= from)) continue;
                    if (l.StartsWith("+ ")) added.Add("\u2022 " + l.Substring(2)); else if (l.StartsWith("! ")) fixes.Add("\u2022 " + l.Substring(2));
                }
            string s = (title ?? "Updated to version " + App.Version) + "\n\n";
            if (added.Count == 0 && fixes.Count == 0) return s + "Only bug fixes.";
            return s + string.Join("\n", added) + (added.Count > 0 && fixes.Count > 0 ? "\n\n" : "") + (fixes.Count > 0 ? "Fixed:\n" + string.Join("\n", fixes) : "");
        }

        // Games installed elsewhere (up to v0.17: C:\Games\...): the launcher can move in with them, asked once
        private void OfferOneFolder()
        {
            if (settings.OneFolderAsked || !Home.CanMoveTo(settings.InstallRoot) || !Games.All.Any(g => Installer.IsInstalled(settings, g))) return;
            settings.OneFolderAsked = true;
            settings.Save();
            if (Dialog.Show(this, "Keep everything in one folder?\n\nThe launcher and its settings move next to your games:\n" + settings.InstallRoot, App.Name,
                MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button1, "Move", "Not now") == DialogResult.Yes) Home.MoveTo(settings, settings.InstallRoot);
        }

        private async Task Scan()
        {
            SetBusy(true);
            string folder = settings.DiscFolder;
            discs = await Task.Run(() => Discs.Find(folder));
            SetBusy(false);
        }

        private async Task SelectDiscFolder()
        {
            {
                string picked = FolderPicker.Pick(this, "Choose the folder with your GTA disk images", settings.DiscFolder, false);
                if (picked == null) return;
                settings.DiscFolder = picked;
                settings.Save();
                }
            await Scan();
        }

        // ---- install location ----

        private bool SelectInstallRoot(bool firstTime)
        {
            if (firstTime)
            {
                var answer = Dialog.Show(this, "Everything goes in one folder: the games, their saves and this launcher.\n\n" + settings.InstallRoot,
                    App.Name, MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question, MessageBoxDefaultButton.Button1, "OK", "Change", "Cancel");
                if (answer == DialogResult.Cancel) return false;
                if (answer == DialogResult.Yes) { settings.InstallRootChosen = true; settings.Save(); Home.MoveTo(settings, settings.InstallRoot); return true; }
            }
            {
                string chosen = FolderPicker.Pick(this, "Choose where to install the games", Directory.Exists(settings.InstallRoot) ? settings.InstallRoot : null, true);
                if (chosen == null) return false;
                if (!string.Equals(Path.GetFileName(chosen), App.Name, StringComparison.OrdinalIgnoreCase)) chosen = Path.Combine(chosen, App.Name);
                settings.InstallRoot = chosen;
                settings.InstallRootChosen = true;
                settings.Save();
                Log.Write("Install folder: " + chosen);
                Home.MoveTo(settings, chosen);
                return true;
            }
        }

        private void OpenGameFolder(GameDef g)
        {
            string dir = Installer.InstallDir(settings, g);
            if (Directory.Exists(dir)) WinApi.OpenFolder(dir);
        }

        private void OnInstallFolderLink()
        {
            if (busy) return;
            // Moving the folder would orphan installed games, so then it just opens it
            if (Games.All.Any(g => Installer.IsInstalled(settings, g))) { WinApi.OpenFolder(settings.InstallRoot); return; }
            if (SelectInstallRoot(false)) UpdateCards();
        }

        // A game's run in a few lines (owner, 2026-12-13: the log was too dense): what the game ran with (picture, sound), then
        // each problem on its own line, then how it ended. What's fine is left out; the plugins loaded are listed only when
        // a switch didn't load. Lines not known here are kept as they are (something new is better shown than lost).
        static List<string> RunSummary(List<string> held, string ending)
        {
            var outp = new List<string>();
            var problems = new List<string>();
            string picture = null, sound = null, loaded = null, frames = null, drawn = null;
            bool switchProblem = false;
            foreach (var x in held)
            {
                Match m;
                if (x.StartsWith("Exe: ") || x.StartsWith("Set in ") || x.StartsWith("Switches OK") || x.StartsWith("Switch check: skipped (the game crashed)")) continue;
                if (x.StartsWith("Loaded: ")) { loaded = x.Substring(8); continue; }
                if ((m = Regex.Match(x, @"^Picture: (\d+x\d+)\S*\s+\S+, (windowed|full ?screen)[^,]*(?:, MSAA (\d+))?", RegexOptions.IgnoreCase)).Success)
                { picture = m.Groups[1].Value + " " + (m.Groups[2].Value.ToLowerInvariant() == "windowed" ? "borderless" : "full screen") + (m.Groups[3].Success ? ", MSAA " + m.Groups[3].Value + "x" : ""); continue; }
                if (x.StartsWith("Picture: ")) { picture = x.Substring(9); continue; }
                if ((m = Regex.Match(x, @"^Audio: (.+?) \((headphones, HRTF)\), echo|^Audio: (.+?), echo")).Success && !x.StartsWith("Audio: no "))
                { sound = "DSOAL on " + (m.Groups[1].Success ? m.Groups[1].Value + ", HRTF" : m.Groups[3].Value); continue; }
                if ((m = Regex.Match(x, @"^Sound output: (.+?), \d+ Hz(, headphones)?$")).Success) { sound = m.Groups[1].Value; continue; }
                if (x.StartsWith("Frames: ")) { frames = x.Substring(8); continue; }
                if (x.StartsWith("Plugin: "))   // what the plugin did: fine, nothing to show but what was drawn (owner, 2027-01-01: looked for it here)
                {
                    if (x.Contains("Realistic light: drawn") || x.Contains("Soft shade: drawn")) drawn = "Shader graphics" + (x.Contains("Wet roads: drawn") ? " with wet roads" : "");
                    else if (x.Contains("Graphics: PS2")) drawn = "PS2 graphics";
                    else if (x.Contains("Graphics: PC")) drawn = "PC graphics";
                    continue;
                }
                if ((m = Regex.Match(x, @"^In-game changes: \d+ of \d+ applied; not applied: (.+)$")).Success)
                { foreach (var t in m.Groups[1].Value.Split(new[] { ", " }, StringSplitOptions.RemoveEmptyEntries)) problems.Add("not applied: " + t); continue; }
                if (x.StartsWith("In-game changes: ")) continue;
                if (x.StartsWith("Switch check failed: ")) { switchProblem = true; problems.Add(x.Substring(21)); continue; }
                if (x.StartsWith("Plugin error: ")) { problems.Add("plugin: " + x.Substring(14)); continue; }
                if (Regex.IsMatch(x, @"^(dxwrapper|Audio|Detailed distance|Sound output|Plugin|Switch check|Locked rows)", RegexOptions.IgnoreCase)) { problems.Add(x); continue; }
                outp.Add(x);
            }
            var parts = new List<string>();
            if (picture != null) parts.Add(picture);
            if (drawn != null) parts.Add(drawn);
            if (frames != null) parts.Add(frames);
            if (sound != null) parts.Add("sound: " + sound);
            if (parts.Count > 0) outp.Insert(0, string.Join(" \u00B7 ", parts));
            foreach (var p in problems) outp.Add("Problem: " + p);
            if (switchProblem && loaded != null) outp.Add("Loaded: " + loaded);
            if (ending != null) outp.Add(ending + (problems.Count == 0 ? " \u00B7 all OK" : " \u00B7 " + problems.Count + (problems.Count == 1 ? " problem" : " problems")));
            return outp;
        }

        // ---- updates ----

        // A switch shown on must really be on: after the game closes, one line says whether every switch that's on had its
        // files loaded in the game ("Switch check: all on and loaded" or "Switch check failed: ... not loaded")
        private static void SwitchCheck(GameDef g, string dir, HashSet<string> seen)
        {
            Func<string, bool> loaded = rel => seen.Contains(Path.Combine(dir, rel));
            var checks = new List<Tuple<string, string[]>>();
            bool iiiVc = g.Key != "gtasa";
            checks.Add(Tuple.Create("SilentPatch", new[] { "SilentPatch" + (g.Key == "gta3" ? "III" : g.Key == "gtavc" ? "VC" : "SA") + ".asi" }));
            if (Looks.IsClassic(dir)) checks.Add(Tuple.Create("PS2 graphics", iiiVc ? new[] { @"scripts\skygfx.asi", @"scripts\sharptrails.asi" } : new[] { @"scripts\skygfx.asi" }));
            if (Crt.IsOn(g, dir)) checks.Add(Tuple.Create("CRT screen", new[] { @"scripts\cte.asi" }));
            if (Lod.IsOn(g, dir)) checks.Add(Tuple.Create("Detailed distance", new[] { @"scripts\" + (g.Key == "gta3" ? "IIILodLights" : g.Key == "gtavc" ? "VCLodLights" : "SALodLights") + ".asi", @"scripts\III.VC.SA.LimitAdjuster.asi" }));
            if (Borderless.IsOn(dir)) checks.Add(Tuple.Create("Borderless window", new[] { "dxwrapper.dll" }));
            if (BetterAudio.IsOn(dir)) checks.Add(Tuple.Create("Better audio", new[] { "dsound.dll", "dsoal-aldrv.dll" }));
            if (checks.Count == 0) return;
            if (seen.Count == 0) { Log.Write("Switch check: skipped (the game's modules couldn't be read)"); return; }
            var bad = checks.Select(c => Tuple.Create(c.Item1, c.Item2.Where(f => !loaded(f)).ToList())).Where(c => c.Item2.Count > 0).ToList();
            if (bad.Count == 0)
                Log.Write("Switches OK: " + string.Join(", ", checks.Select(c => c.Item1)));
            else
                foreach (var b in bad) Log.Write("Switch check failed: " + b.Item1 + " is on but " + string.Join(", ", b.Item2) + " wasn't loaded");
        }

        private Version remoteVersion;
        private System.Threading.CancellationTokenSource updateCts;
        private bool lastUpdateCancelled;

        // Downloads and swaps in the new launcher; meanwhile "Install all" is "Cancel update". True = restart into it.
        private async Task<bool> RunUpdate(Version remote)
        {
            updateCts = new System.Threading.CancellationTokenSource();
            var ct = updateCts.Token;
            installAllButton.Text = "Cancel update";
            ((IconButton)installAllButton).Glyph = '\uE711';
            installAllButton.Enabled = installAllButton.Visible = true;
            installAllButton.UseWaitCursor = false;
            OnlyCancel(true);
            bool ok = false;
            try
            {
                ok = await Task.Run(() => Updater.Apply(remote, pct =>
                {
                    Report(null, pct);
                    BeginInvoke((Action)(() => { if (updateCts != null && !ct.IsCancellationRequested) installAllButton.Text = "Cancel update (" + pct + "%)"; }));
                }, ct));
            }
            finally
            {
                bool cancelled = ct.IsCancellationRequested;
                lastUpdateCancelled = cancelled;
                updateCts.Dispose();
                updateCts = null;
                ((IconButton)installAllButton).Glyph = '\uE896';
                installAllButton.Enabled = !Locked;
                OnlyCancel(false);
            }
            return ok;
        }
        // During an update nothing can be clicked but "Cancel update" (owner, 2027-01-01): SetBusy has the cards and the gear, this the rest
        private void OnlyCancel(bool on)
        {
            if (on) HintPopup.HideNow();
            newsButton.Enabled = logButton.Enabled = centerButton.Enabled = logView.Clickable = !on;
        }
        private DateTime remoteChecked = DateTime.MinValue;
        private bool checkingRemote;

        // The settings button lights up when an update is out
        private void UpdateVersionItem()
        {
            if (settingsButton == null) return;
            settingsButton.Active = settingsButton.Badge = remoteVersion != null && remoteVersion > App.Version;
        }

        private async Task RefreshRemoteVersion()
        {
            if (checkingRemote) return;
            checkingRemote = true;
            try { remoteVersion = await Task.Run(() => Updater.Remote()); }
            catch { }
            remoteChecked = DateTime.Now;
            checkingRemote = false;
            UpdateVersionItem();
        }

        // "Update" in the launcher's settings
        private async Task OnUpdate()
        {
            if (busy || remoteVersion == null) return;
            var remote = remoteVersion;
            SetBusy(true);
            if (await RunUpdate(remote))
            {
                Process.Start(App.ExePath);
                Close();
                return;
            }
            SetBusy(false);
            if (lastUpdateCancelled) return;   // the status line already says so
            Dialog.Show(this, "Couldn't download version " + remote + " right now. Check your connection and try again in a bit.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
        }

        // ---- uninstall ----

        private async Task OnUninstall(GameDef g)
        {
            await Settled();
            if (busy || !Installer.IsInstalled(settings, g)) return;
            string dir = Installer.InstallDir(settings, g);
            var answer = Dialog.Show(this, "Uninstall " + g.Name + "?\n\nThis deletes:\n" + dir + "\n\nYour saves are kept (in the Saves folder), and your disk images aren't touched.",
                App.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2);
            if (answer != DialogResult.Yes) return;
            SetBusy(true);
            try
            {
                await Task.Run(() => Installer.Uninstall(settings, g));
                lock (damaged) damaged.Remove(g.Key);
                Log.Write(g.Name + " uninstalled");
            }
            catch (Exception e)
            {
                Log.Write("Uninstall of " + g.Key + " failed: " + e);
                Dialog.Show(this, "Couldn't fully uninstall " + g.Name + ":\n\n" + e.Message + "\n\nIf the game is running, close it and try again.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            finally { SetBusy(false); }
        }

        // The switches. What's ticked is stored in cte.ini ("<game>.<key>"), so it survives a deleted or reinstalled
        // game; the files in the game folder are made to match before every Play (owner: if it's checked, it's on).
        internal sealed class Sw
        {
            public string Key, Name;
            public Func<GameDef, string, bool> IsOn;
            public Action<GameDef, string, bool, Action<string>> Set;
        }
        static readonly Sw SwCrt = new Sw { Key = "crt", Name = "CRT screen", IsOn = (g, d) => Crt.IsOn(g, d), Set = (g, d, on, st) => Crt.Set(g, d, on, st) };
        static readonly Sw SwLod = new Sw { Key = "lod", Name = "detailed distance", IsOn = (g, d) => Lod.IsOn(g, d), Set = (g, d, on, st) => Lod.Set(g, d, on, st) };
        static readonly Sw SwBorderless = new Sw { Key = "borderless", Name = "borderless window", IsOn = (g, d) => Borderless.IsOn(d), Set = (g, d, on, st) => Borderless.Set(g, d, on, st) };
        static readonly Sw SwAudio = new Sw { Key = "audio", Name = "better audio", IsOn = (g, d) => BetterAudio.IsOn(d), Set = (g, d, on, st) => BetterAudio.Set(g, d, on, st) };
        // Quick load: nothing in the game folder; the launcher passes the newest save's slot to the plugin (CTE_QUICKLOAD)
        static readonly Sw SwQuick = new Sw { Key = "quick", Name = "quick load", IsOn = (g, d) => Settings.Current != null && Settings.Current.Get(g.Key + ".quick") == "1", Set = (g, d, on, st) => { } };
        static readonly Sw[] AllSwitches = { SwBorderless, SwAudio, SwLod, SwCrt, SwQuick };

        // Ticked? From cte.ini; not stored yet: what the game folder has now (older versions), or on for a new install
        private bool Ticked(GameDef g, Sw sw)
        {
            string v = settings.Get(g.Key + "." + sw.Key);
            if (v != null) return v == "1";
            // nothing stored: what the folder has for an installed game, else on (owner, 2026-12-17: everything starts on)
            bool on = sw == SwQuick || !Installer.IsInstalled(settings, g) || sw.IsOn(g, Installer.InstallDir(settings, g));
            settings.Set(g.Key + "." + sw.Key, on ? "1" : "0");
            settings.Save();
            return on;
        }

        // Makes the game folder match what's ticked (before Play, after an install)
        private void ApplySwitches(GameDef g, string dir, Dictionary<Sw, bool> want)
        {
            try { Looks.Apply(g, dir, Looks.Of(settings, g), Status); } catch (Exception e) { Log.Write("Couldn't change the graphics of " + g.Name + ": " + e.Message); }
            foreach (var sw in AllSwitches)
                try { if (sw.IsOn(g, dir) != want[sw]) sw.Set(g, dir, want[sw], Status); }
                catch (Exception e) { Log.Write("Couldn't switch " + sw.Name + " for " + g.Name + ": " + e.Message); }
        }

        private Dictionary<Sw, bool> Wanted(GameDef g) { return AllSwitches.ToDictionary(sw => sw, sw => Ticked(g, sw)); }

        private async Task SwitchTo(GameDef g, List<Sw> which, bool on)
        {
            if (busy || which.Count == 0 || !Installer.IsInstalled(settings, g)) return;
            string dir = Installer.InstallDir(settings, g);
            if (Installer.IsRunning(settings, g)) { Dialog.Show(this, g.Name + " is running. Close it first.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
            busy = switching = true;
            string name = "";
            try
            {
                await Task.Run(() => Look(g));   // before the launcher's own change, so it isn't taken for damage (or hides some)
                foreach (var sw in which)
                {
                    name = sw.Name;
                    await Task.Run(() => sw.Set(g, dir, on, Status));
                    settings.Set(g.Key + "." + sw.Key, on ? "1" : "0");
                    settings.Save();
                }
            }
            catch (Exception e)
            {
                Log.Write(name + " switch for " + g.Key + " failed: " + e);
                Dialog.Show(this, "Couldn't switch " + name + " for " + g.Name + ":\n\n" + e.Message, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            finally
            {
                try { await Task.Run(() => Integrity.Seal(g, dir, Bad(g))); }
                finally { busy = switching = false; UpdateCards(); }
            }
        }

        private void InstallMods(GameDef g)
        {
            string dir = Installer.InstallDir(settings, g);
            try { Mods.Install(g, dir, Status); }
            catch (Exception e) when (!(e is OperationCanceledException))
            {
                Log.Write("Mods for " + g.Key + " failed: " + e.Message);
                pendingWarnings.Add("Not every mod of " + g.Name + " could be installed (" + e.Message + "). The game is installed; the launcher tries again by itself.");
            }
            // The switches as stored in cte.ini (a new install: all on, owner 2026-12-17; a reinstall: as they were). Read
            // before the game counts as installed, so nothing is taken from the fresh folder.
            try { Looks.Apply(g, dir, Looks.Of(settings, g), Status); } catch (Exception e) when (!(e is OperationCanceledException)) { Log.Write("Graphics for " + g.Key + " failed: " + e.Message); }
            foreach (var sw in AllSwitches)
            {
                Io.Cancel.ThrowIfCancellationRequested();
                bool on = settings.Get(g.Key + "." + sw.Key) != "0";
                settings.Set(g.Key + "." + sw.Key, on ? "1" : "0");
                try { if (sw.IsOn(g, dir) != on) sw.Set(g, dir, on, Status); } catch (Exception e) { Log.Write(sw.Name + " for " + g.Key + " failed: " + e.Message); }
            }
            settings.Save();
        }

        // ---- are the games' files all right? ----

        private List<Integrity.Problem> Bad(GameDef g) { List<Integrity.Problem> b; lock (damaged) return damaged.TryGetValue(g.Key, out b) ? b : null; }

        // Looks at an installed game's files and remembers what's wrong
        private List<Integrity.Problem> Look(GameDef g)
        {
            var bad = Integrity.Check(g, Installer.InstallDir(settings, g));
            lock (damaged) { if (bad.Count > 0) damaged[g.Key] = bad; else damaged.Remove(g.Key); }
            return bad;
        }

        // At start: installs that were cut short, files missing or changed since the launcher last ran, mods still to get
        private async Task CheckGames()
        {
            var say = new List<string>();
            var broken = new List<GameDef>();
            SetBusy(true);
            foreach (var g in Games.All)
            {
                if (settings.Get(g.Key + ".installing") == "1")
                {
                    say.Add(g.Name + " wasn't fully installed: it was interrupted.");
                    Log.Write("Problem: " + g.Name + ": the install was interrupted");
                    broken.Add(g);
                    continue;
                }
                if (settings.Get(g.Key + ".installed") != "1") continue;
                string dir = Installer.InstallDir(settings, g);
                if (!Directory.Exists(dir))
                {
                    // deleted by hand: simply not installed any more
                    settings.Set(g.Key + ".installed", null); settings.Set(g.Key + ".mods", null); settings.Set(g.Key + ".files", null); settings.Save();
                    Log.Write(g.Name + ": its folder is gone, so it isn't installed any more");
                    continue;
                }
                var bad = await Task.Run(() => Look(g));
                if (bad.Count > 0)
                {
                    say.Add(g.Name + ": " + Integrity.Describe(bad) + ".");
                    Log.Write("Problem: " + g.Name + ": " + Integrity.Describe(bad));
                    broken.Add(g);
                    continue;
                }
                if (!Integrity.Known(g) || !Mods.IsReady(g, dir) || settings.Get(g.Key + ".playing") == "1")
                    await Task.Run(() => { Mods.Ready(g, dir, Status); Integrity.Seal(g, dir); });
            }
            SetBusy(false);
            if (broken.Count == 0) return;
            if (Dialog.Show(this, string.Join("\n\n", say) + "\n\nReinstall " + (broken.Count == 1 ? "it" : "them") + " now? Your saves and options are kept.", App.Name,
                MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button1, "Reinstall", "Not now") != DialogResult.Yes) return;
            await Reinstall(broken);
        }

        private async Task Reinstall(List<GameDef> games)
        {
            if (games.Any(g => InstallDisc(g) == null)) await SelectDiscFolder();   // the disks are needed again
            var ready = games.Where(g => InstallDisc(g) != null).ToList();
            if (ready.Count < games.Count)
                Dialog.Show(this, "No disk found for " + string.Join(", ", games.Except(ready).Select(g => g.Name)) + ".", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
            if (ready.Count > 0) await RunInstall(ready);
        }

        // ---- installing ----

        // Installs (or reinstalls) the games one after the other. Cancel install, or anything going wrong, leaves nothing
        // behind: a cancelled run removes every game it installed (owner, 2026-12-17: "fresh").
        private async Task RunInstall(List<GameDef> todo)
        {
            if (busy) return;
            var running = todo.FirstOrDefault(g => Installer.IsRunning(settings, g));
            if (running != null) { Dialog.Show(this, running.Name + " is running. Close it first.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
            foreach (var g in todo.Where(g => Installer.IsStranger(settings, g)).ToList())
                if (Dialog.Show(this, "There's already a folder the launcher didn't make:\n\n" + Installer.InstallDir(settings, g) + "\n\nDelete it and install " + g.Name + " fresh there?",
                    App.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2, "Delete", "No") != DialogResult.Yes) todo = todo.Where(x => x != g).ToList();
            if (todo.Count == 0) return;

            installCts = new System.Threading.CancellationTokenSource();
            installStarted = DateTime.Now;
            Io.Cancel = installCts.Token;
            SetBusy(true);
            CanClose();
            var ok = new List<GameDef>();
            var failed = new List<string>();
            bool cancelled = false;
            try
            {
                foreach (var g in todo)
                {
                    installing = g;
                    var started = DateTime.Now;
                    var installer = new Installer(settings, discs, Report);
                    Exception error = null;
                    Log.Write("Installing " + g.Name);
                    Log.Hold();   // summed up in one line below
                    try { await Task.Run(() => InstallOne(g, installer)); ok.Add(g); }
                    catch (Exception e) { error = e; }
                    var held = Log.Release();
                    if (error is OperationCanceledException || installCts.IsCancellationRequested) { cancelled = true; if (!ok.Contains(g)) ok.Add(g); break; }
                    foreach (var l in InstallSummary(g, held, installer.Copied, DateTime.Now - started, error)) Log.Write(l);
                    if (error != null)
                    {
                        failed.Add(g.Name + ": " + error.Message);
                        await Task.Run(() => { try { Installer.Remove(settings, g); } catch (Exception e) { Log.Write("Couldn't remove the unfinished " + g.Name + ": " + e.Message); } });
                    }
                    installing = null;
                    progress.Value = 0;
                    UpdateCards();
                }
                if (cancelled)
                {
                    Io.Cancel = System.Threading.CancellationToken.None;
                    await Task.Run(() => { foreach (var g in ok) try { Installer.Remove(settings, g); } catch (Exception e) { Log.Write("Couldn't remove " + g.Name + ": " + e.Message); } });
                    Log.Write("Install cancelled, everything it made was removed");
                }
            }
            finally
            {
                installing = null;
                Io.Cancel = System.Threading.CancellationToken.None;
                foreach (var d in discs) d.Unpacked = null;
                await Task.Run(() =>
                {
                    try { Io.DeleteFolder(Installer.TempDir(settings)); } catch (Exception e) { Log.Write("Couldn't remove " + Installer.TempDir(settings) + ": " + e.Message); }
                    try { if (!Home.Same(settings.InstallRoot, App.Dir) && !Directory.EnumerateFileSystemEntries(settings.InstallRoot).Any()) Directory.Delete(settings.InstallRoot); } catch { }
                });
                installCts.Dispose();
                installCts = null;
                CanClose();
                progress.Value = 0;
                SetBusy(false);
            }
            if (!cancelled && failed.Count > 0)
                Dialog.Show(this, "Not installed:\n\n" + string.Join("\n\n", failed), App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
            if (cancelled) pendingWarnings.Clear();
            ShowPendingWarnings();
        }

        private void InstallOne(GameDef g, Installer installer)
        {
            string dir = Installer.InstallDir(settings, g);
            if (settings.Get(g.Key + ".installed") == "1") { Status("Removing " + g.Name + "..."); Installer.Remove(settings, g); }
            installer.Install(g);
            InstallMods(g);
            Report(g.Name + ": finishing...", 100);
            Integrity.Seal(g, dir, null, true);
            Io.Cancel.ThrowIfCancellationRequested();
            settings.Set(g.Key + ".installed", "1");
            settings.Set(g.Key + ".installing", null);
            settings.Save();
            lock (damaged) damaged.Remove(g.Key);
        }

        // "45 s", "11 min 25 s", "2 h 5 min"
        internal static string Span(TimeSpan t)
        {
            int s = Math.Max(0, (int)t.TotalSeconds);
            return s < 60 ? s + " s" : s < 3600 ? s / 60 + " min" + (s % 60 > 0 ? " " + s % 60 + " s" : "") : s / 3600 + " h" + (s / 60 % 60 > 0 ? " " + s / 60 % 60 + " min" : "");
        }

        // "GTA III: 400 files copied in 10 s, mods installed: Widescreen Fix, SilentPatch, ... - all OK", then each problem
        static List<string> InstallSummary(GameDef g, List<string> held, int files, TimeSpan took, Exception error)
        {
            var mods = held.Select(x => Regex.Match(x, @"^(.+?) installed for ")).Where(m => m.Success).Select(m => m.Groups[1].Value).Distinct().ToList();
            var problems = held.Where(x => Regex.IsMatch(x, @"fail|couldn't|could not|error|not installed|weren't found", RegexOptions.IgnoreCase)).Distinct().ToList();
            if (error != null) problems.Add(error.Message);
            string time = Span(took);
            var l = new List<string>();
            if (error != null) l.Add(g.Name + " not installed (stopped after " + time + ")");
            else l.Add(g.Name + ": " + files + " files copied in " + time + ", mods installed: " + string.Join(", ", mods) + (problems.Count == 0 ? " \u00B7 all OK" : ""));
            foreach (var p in problems) l.Add("Problem: " + p);
            string note = error != null ? null : Pe.ProtectionNote(g, Installer.InstallDir(Settings.Current, g));
            if (note != null) l.Add("Note: " + note);
            return l;
        }

        // Delete saves (for good) and/or reset the settings: the settings file is deleted and the launcher's defaults
        // are written straight away (III/VC: a complete file; SA: applied as soon as the game saves its settings)
        private async Task OnCleanup(GameDef g, bool saves, bool settingsFiles)
        {
            await Settled();
            if (busy) return;
            if (Installer.IsRunning(settings, g)) { Dialog.Show(this, g.Name + " is running. Close it first.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
            try { UserFiles.Import(g); } catch (Exception e) { Dialog.Show(this, e.Message, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error); return; }
            var files = UserFiles.Find(g, saves, settingsFiles);
            int nSaves = files.Count(f => UserFiles.IsSave(f));
            if (saves && !settingsFiles && nSaves == 0) { Dialog.Show(this, "There are no saved games for " + g.Name + ".", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
            var what = new List<string>();
            if (saves && nSaves > 0) what.Add("delete " + (nSaves == 1 ? "1 saved game" : nSaves + " saved games"));
            if (settingsFiles) what.Add("reset its settings (graphics, audio, controls) to the launcher's defaults");
            string text = string.Join(" and ", what);
            if (Dialog.Show(this, char.ToUpper(text[0]) + text.Substring(1) + " for " + g.Name + "?\n\n" +
                    (saves && nSaves > 0 ? "Deleted saves can't be brought back." : "Your current settings are replaced."),
                    App.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.Yes) return;
            SetBusy(true);
            try
            {
                string dir = Installer.InstallDir(settings, g);
                await Task.Run(() =>
                {
                    Look(g);
                    UserFiles.Delete(files);
                    if (settingsFiles)
                    {
                        if (g.Key == "gtasa") SaSettings.Prepare(UserFiles.Folder(g), dir);
                        else { ClassicSettings.Prepare(g, UserFiles.Folder(g), dir); ClassicSettings.Population(dir, Opt(g, "city") ? 2 : 0); }
                    }
                    Integrity.Seal(g, dir, Bad(g));
                });
                Log.Write("Cleanup for " + g.Key + ": " + files.Count + " files deleted (saves: " + saves + ", settings reset: " + settingsFiles + ")");
            }
            catch (Exception e)
            {
                Log.Write("Cleanup for " + g.Key + " failed: " + e);
                Dialog.Show(this, "Couldn't finish this for " + g.Name + ":\n\n" + e.Message, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            finally { SetBusy(false); }
        }




        private async Task OnReinstall(GameDef g)
        {
            await Settled();
            if (busy || !Installer.IsInstalled(settings, g)) return;
            var answer = Dialog.Show(this, "Reinstall " + g.Name + " fresh from your disk?\n\nYour saves and options are kept.",
                App.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button1, "Reinstall", "Cancel");
            if (answer == DialogResult.Yes) await Reinstall(new List<GameDef> { g });
        }

        private async Task OnGameButton(GameDef g)
        {
            await Settled();
            if (busy) return;
            if (Installer.IsInstalled(settings, g)) { await Play(g); return; }
            if (InstallDisc(g) == null) { await SelectDiscFolder(); return; }
            if (!settings.InstallRootChosen && !SelectInstallRoot(true)) return;
            await RunInstall(new List<GameDef> { g });
        }

        private async Task OnInstallAll()
        {
            await Settled();
            if (busy) return;
            var todo = Installable().ToList();
            if (todo.Count == 0) return;
            if (!settings.InstallRootChosen && !SelectInstallRoot(true)) return;
            await RunInstall(todo);
        }

        public static string PlayFirst;   // the game to start right after an update

        // A new version is also looked for on the way to a game: the launcher often stays open for days, and the owner tested a version that
        // had long been replaced (2026-12-31). At most 4 s; no answer or no download: the game starts as it is. True = restarting
        private async Task<bool> UpdateBefore(GameDef g)
        {
            if (!settings.AutoUpdate || (DateTime.Now - remoteChecked).TotalSeconds < 60) return false;
            SetBusy(true);
            var look = RefreshRemoteVersion();
            await Task.WhenAny(look, Task.Delay(4000));
            var remote = remoteVersion;
            if (look.IsCompleted && remote != null && remote > App.Version && await RunUpdate(remote))
            {
                Process.Start(App.ExePath, "play " + g.Key);
                Close();
                return true;
            }
            SetBusy(false);
            return false;
        }

        private async Task Play(GameDef g)
        {
            if (await UpdateBefore(g)) return;
            string dir = Installer.InstallDir(settings, g);
            string exe = Path.Combine(dir, g.Exe);
            SetBusy(true);
            bool knownBad = Bad(g) != null;   // already told: not again before every Play
            var bad = await Task.Run(() => Look(g));
            string import = null;
            if (bad.Count == 0 || knownBad) await Task.Run(() => { try { UserFiles.Import(g); } catch (Exception e) { import = e.Message; } });
            SetBusy(false);
            if (bad.Count > 0 && !knownBad)
            {
                Log.Write("Problem: " + g.Name + ": " + Integrity.Describe(bad));
                if (Dialog.Show(this, g.Name + ": " + Integrity.Describe(bad) + ".\n\nReinstall it now? Your saves and options are kept.", App.Name,
                    MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button1, "Reinstall", "Not now") == DialogResult.Yes) await Reinstall(new List<GameDef> { g });
                return;
            }
            if (import != null) { Log.Write(import); Dialog.Show(this, import, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error); return; }
            // Quick load (switch in the game's menu): Play goes straight into the newest save, no intro films or menu
            UserFiles.FreeSlotOne(g);
            int quickSlot = Ticked(g, SwQuick) ? UserFiles.NewestSaveSlot(g) : 0;

            // One game's lines: "Starting ...", then (when it closes) its summary from what was held back meanwhile
            Log.Write("Starting " + g.Name);
            Log.Hold();
            Log.Write("Exe: " + exe);
            var audio = AudioOut.Default();
            bool betterAudio = BetterAudio.IsOn(dir);
            if (audio != null) { string so = "Sound output: " + audio.Name + ", " + audio.SampleRate + " Hz" + (audio.Headphones ? ", headphones" : ""); if (!betterAudio) Log.Write(so); }   // with Better audio its own "Audio:" line says it
            if (betterAudio) { try { BetterAudio.Configure(dir, audio); } catch (Exception e) { Log.Write("Audio config failed: " + e.Message); } }
            if (audio == null) Log.Write("Sound output: none reported by Windows (" + AudioOut.LastResult + "); starting anyway");

            SetBusy(true);
            if (!Mods.Installed(g, dir)) await Task.Run(() => InstallMods(g));
            var wanted = Wanted(g);
            await Task.Run(() => ApplySwitches(g, dir, wanted));   // ticked = on, unticked = off, whatever happened to the folder
            await Task.Run(() => Mods.ApplySettings(g, dir));

            playing = true;
            playingName = g.Name;
            CanClose();
            UseWaitCursor = false;
            try { Borderless.Configure(dir, Borderless.IsOn(dir)); } catch (Exception e) { Log.Write("dxwrapper config failed: " + e.Message); }
            try   // the window stays as it is while the game runs, and after it (owner, 2027-01-01)
            {
                try
                {
                    var started = DateTime.Now;
                    if (g.Key == "gtasa") { Looks.Timecycle(dir, Looks.IsClassic(dir)); SaSettings.Prepare(UserFiles.Folder(g), dir); }
                    else ClassicSettings.Prepare(g, UserFiles.Folder(g), dir);
                    BetterAudio.Redirect(exe, false);   // v0.16.4's .local folder: removed (Windows 11 ignores it)
                    BetterAudio.PrepareLogs(dir);
                    Lod.PrepareLog(dir);
                    Borderless.PrepareLog(dir);
                    Plugin.Install(dir);
                    Plugin.PrepareLog(dir);
                    await Task.Run(() => Integrity.Seal(g, dir, bad));   // what the launcher just prepared
                    settings.Set(g.Key + ".playing", "1");
                    settings.Save();
                    started = DateTime.Now;
                    var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                    bool plain = false;   // the second try of a save that crashed: without the car and radio kept beside it
                    Func<Process> start = () => Launch.Start(exe, dir, g.Key, Opt(g, "city") ? 2 : 0, Opt(g, "handling") ? 2 : 0, Ticked(g, SwCrt), quickSlot, Opt(g, "tireless"), Opt(g, "retry"), Opt(g, "reload"), Opt(g, "fresh"), Looks.Of(settings, g), plain, settings.Get(g.Key + ".pedcam"));
                    var proc = start();
                    bool audioError = false, twice = false;
                    string lastModules = null;   // what the game had loaded at the end, logged once
                  again:
                    await Task.Run(() =>
                    {
                        int tick = 0;
                        bool window = false;
                        while (!proc.WaitForExit(400))
                        {
                            // San Andreas stops with "cannot find Audio card installed" when the sound device it saved is gone
                            if (g.Key == "gtasa" && !audioError && (DateTime.Now - started).TotalSeconds < 120 && WinApi.CloseDialogContaining(proc.Id, "Audio card"))
                                audioError = true;
                            if (++tick % 3 != 0) continue;
                            if (!window) { try { proc.Refresh(); window = proc.MainWindowHandle != IntPtr.Zero; } catch { } }
                            // Sound libraries and plugins the game has loaded, logged when they change
                            if (window)
                            {
                                try { foreach (var m in Launch.ModulePaths(proc)) seen.Add(m); } catch { }
                                string mods = BetterAudio.Modules(proc, dir);
                                lastModules = mods;
                            }
                        }
                    });
                    // a crash right after the start: once more. Before the first picture (Vice City right after another game) simply again;
                    // while quick load was loading a save, without that save: it would crash every time (2026-12-17)
                    bool early = unchecked((uint)proc.ExitCode) >= 0xC0000000 && (DateTime.Now - started).TotalSeconds < 45;
                    bool badSave = early && quickSlot > 0 && Plugin.QuickLoaded(dir);
                    if (badSave || early && !twice && !Plugin.HadPicture(dir))
                    {
                        string where = Plugin.CrashLine(dir);
                        if (badSave && !plain && !twice && quickSlot == 1)
                        {
                            plain = true;
                            Log.Write("Crashed while loading slot 1: loaded again without the car and radio kept beside it" + (where == null ? "" : " (" + where + ")"));
                        }
                        else if (badSave)
                        {
                            plain = false;
                            UserFiles.Blame(g, quickSlot);
                            int other = twice ? 0 : UserFiles.NewestSaveSlot(g);
                            Log.Write("The save in slot " + quickSlot + " crashes the game (0x" + unchecked((uint)proc.ExitCode).ToString("X8") + "): left out of quick load, " + (other > 0 ? "slot " + other + " loaded instead" : "started at the menu instead") + (where == null ? "" : " (" + where + ")"));
                            quickSlot = other;
                        }
                        else Log.Write("Started twice: the first try stopped before its first picture (0x" + unchecked((uint)proc.ExitCode).ToString("X8") + ")");
                        twice = true;
                        await Task.Delay(1500);
                        Plugin.PrepareLog(dir);
                        seen.Clear(); lastModules = null;
                        started = DateTime.Now;
                        proc = start();
                        goto again;
                    }
                    if (lastModules != null) Log.Write("Loaded: " + lastModules);
                    string crash = Plugin.CrashLine(dir);
                    BetterAudio.ReportLogs(dir);
                    Lod.ReportLog(dir);
                    Borderless.ReportLog(dir);
                    Plugin.ReportLog(dir, g.Key);   // also the one line for all in-game changes (addresses in the detail log)
                    // their log files are read: delete them (owner: no log files left anywhere)
                    foreach (var sub in new[] { dir, Path.Combine(dir, "scripts") })
                        try { foreach (var f in Directory.GetFiles(sub, "*.log")) try { File.Delete(f); } catch { } } catch { }
                    // a crash (0xC0000005 and the like) ends the game before everything is loaded: no switch check then, it
                    // would blame a switch (e.g. "Better audio ... wasn't loaded", VC 2026-12-13) for what the crash cut short
                    uint code = unchecked((uint)proc.ExitCode);
                    bool crashed = code >= 0xC0000000;
                    if (crashed) Log.Write("Switch check: skipped (the game crashed)");
                    else SwitchCheck(g, dir, seen);
                    // the exit code only for a crash: III/VC end with a leftover number otherwise (e.g. 32050), it means nothing
                    if (audioError) Log.Write("Audio error: the game showed its \"Audio card\" error");
                    string ending = (crashed ? "Crashed (0x" + code.ToString("X8") + (code == 0xC0000005 ? ", access violation" : "") + (crash == null ? "" : ", " + crash) + ")" : "Closed") + " after " + Span(DateTime.Now - started);
                    var held = Log.Release();
                    int ran = (int)(DateTime.Now - started).TotalSeconds;
                    // a protected .exe that never showed a picture: that's the whole story, not the 30 things that didn't load (owner)
                    string note = ran < 90 && !held.Any(x => x.StartsWith("Picture: ")) ? Pe.ProtectionNote(g, dir) : null;
                    if (note != null) { Log.Write("Problem: " + note); Log.Write("Closed after " + Span(TimeSpan.FromSeconds(ran))); blockedMessage = g.Name + " can't start. " + char.ToUpper(note[0]) + note.Substring(1); }
                    else foreach (var line in RunSummary(held, ending)) Log.Write(line);
                    if (audioError) audioFix = true;
                    await Task.Run(() => Integrity.Seal(g, dir, bad));   // what the game and its mods wrote while it ran

                }
                finally { }
            }
            catch (Exception e)
            {
                foreach (var line in RunSummary(Log.Release(), null)) Log.Write(line);
                Log.Write("Play " + g.Key + " failed: " + e);
                Dialog.Show(this, "Could not start " + g.Name + ":\n\n" + e.Message + "", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            finally
            {
                playing = false;
                CanClose();
                SetBusy(false);
            }
            if (blockedMessage != null) { Dialog.Show(this, blockedMessage, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); blockedMessage = null; }
            if (audioFix) { audioFix = false; ExplainSanAndreasAudio(); }
        }

        private static bool Opt(GameDef g, string key) { return ModOptions.IsOn(g, ModOptions.All.First(o => o.Key == key)); }

        private bool audioFix;

        // San Andreas refuses to start ("cannot find Audio card installed") when Windows has no usable
        // default sound output: nothing connected, or a format its 2005 DirectSound code rejects.
        private void ExplainSanAndreasAudio()
        {
            var dev = AudioOut.Default();
            if (dev == null)
            {
                Dialog.Show(this, "San Andreas couldn't find a sound device.\n\nWindows has no sound output right now. Connect speakers or headphones (or wake your monitor's speakers), then press Play again.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            string why = dev.SampleRate > 48000
                ? dev.Name + " is set to " + (dev.SampleRate / 1000.0).ToString("0.#") + " kHz, and San Andreas can only use 48 kHz or lower. In Sound settings, open " + dev.Name + ", go to Advanced and choose 24 bit, 48000 Hz."
                : "If you just plugged in or unplugged a device, press Play again. If it keeps happening, set " + dev.Name + " to 24 bit, 48000 Hz in Sound settings (open it, then Advanced).";
            if (Dialog.Show(this, "San Andreas couldn't use your sound device.\n\n" + why + "\n\nOpen Sound settings now?", App.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Warning) == DialogResult.Yes)
                Process.Start("control.exe", "mmsys.cpl,,0");
        }
    }

    internal static class WinApi
    {
        [System.Runtime.InteropServices.DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        private static extern bool SetForegroundWindow(IntPtr hwnd);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        private static extern bool ShowWindow(IntPtr hwnd, int cmd);
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        private static extern bool IsIconic(IntPtr hwnd);
        public static bool Minimized(IntPtr hwnd) { return IsIconic(hwnd); }

        private delegate bool EnumProc(IntPtr hwnd, IntPtr lParam);
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern bool EnumWindows(EnumProc cb, IntPtr lParam);
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr lParam);
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
        [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)] private static extern int GetClassName(IntPtr hwnd, System.Text.StringBuilder sb, int max);
        [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)] private static extern IntPtr SendMessage(IntPtr hwnd, int msg, IntPtr wParam, System.Text.StringBuilder lParam);
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern bool PostMessage(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam);

        // Finds a message box of a process whose text contains the given words, and closes it
        public static bool CloseDialogContaining(int pid, string words)
        {
            bool found = false;
            EnumWindows((hwnd, _) =>
            {
                uint p; GetWindowThreadProcessId(hwnd, out p);
                if (p != pid) return true;
                var cls = new System.Text.StringBuilder(64);
                GetClassName(hwnd, cls, 64);
                if (cls.ToString() != "#32770") return true;
                bool match = false;
                EnumChildWindows(hwnd, (child, __) =>
                {
                    var sb = new System.Text.StringBuilder(512);
                    SendMessage(child, 0x000D /* WM_GETTEXT */, (IntPtr)512, sb);
                    if (sb.ToString().IndexOf(words, StringComparison.OrdinalIgnoreCase) >= 0) { match = true; return false; }
                    return true;
                }, IntPtr.Zero);
                if (!match) return true;
                PostMessage(hwnd, 0x0010 /* WM_CLOSE */, IntPtr.Zero, IntPtr.Zero);
                found = true;
                return false;
            }, IntPtr.Zero);
            return found;
        }

        // Windows 11 rounded corners (2 = round, 3 = small round); ignored on Windows 10
        public static void Round(IntPtr hwnd, bool small = false)
        {
            try { int pref = small ? 3 : 2; DwmSetWindowAttribute(hwnd, 33, ref pref, 4); } catch { }
        }

        [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
        private struct RECT { public int Left, Top, Right, Bottom; }
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr hwnd, out RECT r);
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int cx, int cy, uint flags);

        public static Rectangle WindowRect(IntPtr hwnd)
        {
            RECT r;
            return GetWindowRect(hwnd, out r) ? Rectangle.FromLTRB(r.Left, r.Top, r.Right, r.Bottom) : Rectangle.Empty;
        }

        // SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE
        public static void MoveWindowTo(IntPtr hwnd, int x, int y) { SetWindowPos(hwnd, IntPtr.Zero, x, y, 0, 0, 0x0001 | 0x0004 | 0x0010); }

        public static void Square(IntPtr hwnd) { try { int no = 1; DwmSetWindowAttribute(hwnd, 33, ref no, 4); } catch { } }

        // No outline round a popup (Windows 11 draws one on rounded windows; DWMWA_BORDER_COLOR = DWMWA_COLOR_NONE)
        // Windows' title bar in dark, in the launcher's colour (Windows 11; Windows 10 only takes the dark mode)
        public static void DarkTitle(IntPtr hwnd, Color back)
        {
            try { int on = 1; DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, ref on, 4); } catch { }
            try { int c = back.R | (back.G << 8) | (back.B << 16); DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, ref c, 4); } catch { }
        }

        // Moves the window without resizing or redrawing it (the screen's compositor shows it moved)
        public static void MoveSoon(IntPtr hwnd, int x, int y) { SetWindowPos(hwnd, IntPtr.Zero, x, y, 0, 0, 0x0001 | 0x0004 | 0x0010 | 0x4000 /* ASYNCWINDOWPOS: from another thread */); }
        public static void MoveOnly(IntPtr hwnd, int x, int y) { SetWindowPos(hwnd, IntPtr.Zero, x, y, 0, 0, 0x0001 /* NOSIZE */ | 0x0004 /* NOZORDER */ | 0x0010 /* NOACTIVATE */ | 0x0008 /* NOREDRAW */); }

        public static void NoBorder(IntPtr hwnd)
        {
            try { int none = unchecked((int)0xFFFFFFFE); DwmSetWindowAttribute(hwnd, 34, ref none, 4); } catch { }
        }

        [System.Runtime.InteropServices.DllImport("uxtheme.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
        private static extern int SetWindowTheme(IntPtr hwnd, string app, string idList);

        [System.Runtime.InteropServices.DllImport("user32.dll")]
        private static extern IntPtr SendMessage(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam);

        public static IntPtr Send(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam) { return SendMessage(hwnd, msg, wParam, lParam); }

        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern IntPtr GetSystemMenu(IntPtr hwnd, bool revert);
        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern bool EnableMenuItem(IntPtr menu, uint item, uint flags);

        // The title bar's close button, greyed out while a game runs (SC_CLOSE, MF_GRAYED)
        public static void CloseButton(IntPtr hwnd, bool enabled)
        {
            try { EnableMenuItem(GetSystemMenu(hwnd, false), 0xF060, enabled ? 0u : 3u /* MF_GRAYED | MF_DISABLED */); } catch { }
        }

        [System.Runtime.InteropServices.DllImport("user32.dll")] private static extern bool ReleaseCapture();
        // The window follows the pointer as if held by its title bar
        public static void DragWindow(IntPtr hwnd) { ReleaseCapture(); SendMessage(hwnd, 0x00A1 /* WM_NCLBUTTONDOWN */, (IntPtr)2 /* HTCAPTION */, IntPtr.Zero); }

        // Stops / restarts a control's painting (WM_SETREDRAW), so bulk changes don't show step by step
        public static void Redraw(IntPtr hwnd, bool on) { try { SendMessage(hwnd, 0x000B, new IntPtr(on ? 1 : 0), IntPtr.Zero); } catch { } }

        // Dark scroll bars on a text box (Windows 10 1809+; ignored elsewhere)
        public static void DarkScrollBars(IntPtr hwnd)
        {
            try { SetWindowTheme(hwnd, "DarkMode_Explorer", null); } catch { }
        }

        // Opens a folder as a new tab in an open File Explorer window (Windows 11),
        // or in a new window when there's none or tabs aren't available
        public static void OpenFolder(string dir)
        {
            try
            {
                var shellType = Type.GetTypeFromProgID("Shell.Application");
                object shell = Activator.CreateInstance(shellType);
                Func<object, string, object> get = (o, name) => o.GetType().InvokeMember(name, System.Reflection.BindingFlags.GetProperty, null, o, null);
                Func<List<object>> explorers = () =>
                {
                    var list = new List<object>();
                    var wins = shellType.InvokeMember("Windows", System.Reflection.BindingFlags.InvokeMethod, null, shell, null);
                    foreach (var w in (System.Collections.IEnumerable)wins)
                    {
                        try { if (((string)get(w, "FullName")).EndsWith("explorer.exe", StringComparison.OrdinalIgnoreCase)) list.Add(w); } catch { }
                    }
                    return list;
                };
                var before = explorers();
                if (before.Count > 0 && Environment.OSVersion.Version.Build >= 22621)
                {
                    var hwnd = new IntPtr(Convert.ToInt64(get(before[0], "HWND")));
                    var beforeUrls = before.Select(w => { try { return (string)get(w, "LocationURL"); } catch { return ""; } }).ToList();
                    if (IsIconic(hwnd)) ShowWindow(hwnd, 9);
                    SetForegroundWindow(hwnd);
                    System.Threading.Thread.Sleep(120);
                    SendKeys.SendWait("^t");
                    for (int i = 0; i < 30; i++)
                    {
                        System.Threading.Thread.Sleep(100);
                        var now = explorers();
                        if (now.Count > before.Count)
                        {
                            var tab = now[now.Count - 1];
                            tab.GetType().InvokeMember("Navigate2", System.Reflection.BindingFlags.InvokeMethod, null, tab, new object[] { dir });
                            return;
                        }
                    }
                }
            }
            catch (Exception e) { Log.Write("Opening a folder tab failed, using a new window: " + e.Message); }
            Process.Start("explorer.exe", "\"" + dir + "\"");
        }
    }

    // Our message box, same calls as MessageBox: a sheet in the middle of the launcher
    internal static class Dialog
    {
        private sealed class Box : Sheet { public Box(bool outside) { OutsideCloses = outside; } }   // outside: a click beside it closes it

        private static char IconOf(string label)
        {
            switch (label)
            {
                case "Reinstall": return '\uE72C';
                case "Delete": return '\uE74D';
                case "Change": return '\uE8B7';
                case "Move": return '\uE8DE';
                case "Keep playing": return '\uE768';
                case "Close both": case "Cancel": case "No": case "Not now": return '\uE711';
                case "OK": return '\0';            // no picture (owner, 2026-12-31)
                default: return '\uE73E';
            }
        }

        public static DialogResult Show(IWin32Window owner, string text, string caption, MessageBoxButtons buttons, MessageBoxIcon icon, MessageBoxDefaultButton def = MessageBoxDefaultButton.Button1, params string[] labels)
        {
            var bg = Color.FromArgb(24, 25, 30);
            var fg = Color.FromArgb(236, 236, 238);
            var accent = Color.FromArgb(246, 196, 72);
            char glyph; Color tint;
            switch (icon)
            {
                case MessageBoxIcon.Error: glyph = '\uEA39'; tint = Color.FromArgb(240, 96, 96); break;
                case MessageBoxIcon.Warning: glyph = '\uE7BA'; tint = Color.FromArgb(246, 166, 72); break;
                case MessageBoxIcon.Question: glyph = '\uE9CE'; tint = accent; break;
                default: glyph = '\uE946'; tint = accent; break;
            }

            using (var f = new Box(buttons == MessageBoxButtons.OK && icon == MessageBoxIcon.Information))
            {
                f.Text = caption;
                f.BackColor = bg; f.ForeColor = fg;

                var iconLabel = new Label { Text = glyph.ToString(), Font = new Font(MainForm.IconFont, 22F), ForeColor = tint, Location = new Point(22, 22), Size = new Size(40, 40) };
                var body = new Label { Text = text, Location = new Point(74, 26), MaximumSize = new Size(420, 0), AutoSize = true };
                f.Controls.Add(iconLabel); f.Controls.Add(body);
                if (body.PreferredSize.Height < 30) body.Top = 32;   // one line: beside the middle of the icon
                int bodyBottom = Math.Max(62, 26 + body.PreferredSize.Height);

                var defs = new List<Tuple<string, DialogResult>>();
                switch (buttons)
                {
                    case MessageBoxButtons.YesNo: defs.Add(Tuple.Create("Yes", DialogResult.Yes)); defs.Add(Tuple.Create("No", DialogResult.No)); break;
                    case MessageBoxButtons.YesNoCancel: defs.Add(Tuple.Create("Yes", DialogResult.Yes)); defs.Add(Tuple.Create("No", DialogResult.No)); defs.Add(Tuple.Create("Cancel", DialogResult.Cancel)); break;
                    case MessageBoxButtons.OKCancel: defs.Add(Tuple.Create("OK", DialogResult.OK)); defs.Add(Tuple.Create("Cancel", DialogResult.Cancel)); break;
                    default: defs.Add(Tuple.Create("OK", DialogResult.OK)); break;
                }

                for (int i = 0; i < labels.Length && i < defs.Count; i++) defs[i] = Tuple.Create(labels[i], defs[i].Item2);   // the same answers, in clearer words

                int gap = 8, y = bodyBottom + 24;
                var widths = defs.Select(d => Math.Max(104, TextRenderer.MeasureText(d.Item1, new Font("Segoe UI Semibold", 10F)).Width * 96 / f.DeviceDpi + 48)).ToArray();
                int total = widths.Sum() + (defs.Count - 1) * gap;
                int width = Math.Max(Math.Max(400, total + 40), 74 + body.PreferredSize.Width + 28);
                var bar = new Panel { Location = new Point(0, y - 12), Size = new Size(width, 60), BackColor = Color.FromArgb(30, 32, 38) };
                int bx = width - 16 - total;
                int defIndex = def == MessageBoxDefaultButton.Button2 ? 1 : def == MessageBoxDefaultButton.Button3 ? 2 : 0;
                for (int i = 0; i < defs.Count; i++)
                {
                    var font = new Font("Segoe UI Semibold", 10F);
                    Button b = i == 0 ? (Button)new MainForm.IconButton { Glyph = IconOf(defs[i].Item1) == '\0' ? (char?)null : IconOf(defs[i].Item1) } : new MainForm.GlyphButton { Icon = IconOf(defs[i].Item1) };
                    b.Text = defs[i].Item1; b.DialogResult = defs[i].Item2; b.Cursor = Cursors.Hand;
                    b.Location = new Point(bx, 12); b.Size = new Size(widths[i], 34);
                    bx += widths[i] + gap;
                    b.Font = font;
                    bar.Controls.Add(b);
                    if (i == Math.Min(defIndex, defs.Count - 1)) { f.AcceptButton = b; f.Shown += (s, e) => b.Focus(); }
                    if (defs[i].Item2 == DialogResult.Cancel || defs[i].Item2 == DialogResult.No || defs.Count == 1) f.CancelButton = b;
                }
                f.Controls.Add(bar);
                f.ClientSize = new Size(width, y + 48);
                if (icon != MessageBoxIcon.Information) System.Media.SystemSounds.Asterisk.Play();   // what's new and the like: no sound (owner, 2027-01-01)
                var answer = f.Open();
                // closed some other way (Alt+F4): the harmless answer
                return defs.Any(d => d.Item2 == answer) ? answer : defs[defs.Count - 1].Item2;
            }
        }
    }
}
