// Classic Trilogy Enhanced - launcher window.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Cte
{
    public class MainForm : Form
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
        private readonly Label statusLabel;
        private Button gameMenuOwner;
        private readonly Button installAllButton;
        private readonly GlyphButton discsButton, gamesButton, logButton, versionButton;
        private readonly ThinProgress progress;
        private readonly ContextMenuStrip gameMenu;
        private readonly ToolStripMenuItem menuLook, menuBorderless, menuAudio, menuCleanup, menuCrt, menuLod, menuCity;
        private readonly ToolStripMenuItem[] menuCityLevels = new ToolStripMenuItem[3];
        private readonly ToolStripMenuItem menuFolder, menuReinstall, menuUninstall;
        private bool busy, playing;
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
            FormBorderStyle = FormBorderStyle.FixedSingle;
            MaximizeBox = false;
            StartPosition = FormStartPosition.CenterScreen;
            BackColor = Dark;
            ForeColor = TextColor;
            Font = new Font("Segoe UI", 10F);
            DoubleBuffered = true;
            try { Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath); } catch { }
            HandleCreated += (s, e) => WinApi.DarkTitleBar(Handle);

            var banner = new PictureBox { Location = new Point(0, 0), Size = new Size(900, 281), SizeMode = PictureBoxSizeMode.Zoom };
            using (var st = typeof(MainForm).Assembly.GetManifestResourceStream("banner.png"))
                if (st != null) banner.Image = Image.FromStream(new MemoryStream(ReadAll(st)));
            Controls.Add(banner);

            // Per-game menu (opened from a card's ... button)
            gameMenu = DarkMenu();
            menuFolder = new ToolStripMenuItem("Open game folder", Glyph('\uE838'), (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) OpenGameFolder(g); });
            menuReinstall = new ToolStripMenuItem("Reinstall", Glyph('\uE72C'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnReinstall(g); });
            menuUninstall = new ToolStripMenuItem("Uninstall", Glyph('\uE74D'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnUninstall(g); });
            menuLook = new ToolStripMenuItem("Classic PS2 look", Glyph('\uE739'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnSwitch(g, SwLook); });
            menuBorderless = new ToolStripMenuItem("Borderless window", Glyph('\uE739'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnSwitch(g, SwBorderless); });
            Hint(menuBorderless, () => "Plays in a borderless window at your desktop resolution (dxwrapper)");
            menuAudio = new ToolStripMenuItem("Better audio (EAX)", Glyph('\uE739'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnSwitch(g, SwAudio); });
            Hint(menuAudio, () => "3D sound, EAX and headphone surround (DSOAL + OpenAL Soft)");
            menuCity = new ToolStripMenuItem("City life", Glyph('\uE716'));
            menuCity.DropDown = DarkMenuDropDown();
            string[] levels = { "Normal", "Busier (1.5x people and traffic)", "Packed (2x people and traffic)" };
            for (int i = 0; i < 3; i++)
            {
                int level = i;
                menuCityLevels[i] = new ToolStripMenuItem(levels[i], Glyph('\uE739'), (s, e) =>
                {
                    settings.CityLife = level;
                    settings.Save();
                    Status("City life " + levels[level].Split(' ')[0].ToLowerInvariant() + " from the next launch (all three games).");
                });
                menuCity.DropDownItems.Add(menuCityLevels[i]);
            }
            menuCleanup = new ToolStripMenuItem("Delete saves or reset settings", Glyph('\uEA99'));
            menuCleanup.DropDown = DarkMenuDropDown();
            menuCleanup.DropDownItems.Add(new ToolStripMenuItem("Delete saves", Glyph('\uE74E'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnCleanup(g, true, false); }));
            menuCleanup.DropDownItems.Add(new ToolStripMenuItem("Reset settings", Glyph('\uE713'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnCleanup(g, false, true); }));
            menuCleanup.DropDownItems.Add(new ToolStripSeparator());
            menuCleanup.DropDownItems.Add(new ToolStripMenuItem("Delete saves and reset settings", Glyph('\uE74D'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnCleanup(g, true, true); }));
            menuCrt = new ToolStripMenuItem("CRT screen", Glyph('\uE739'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnSwitch(g, SwCrt); });
            Hint(menuCrt, () => "Scanlines, shadow mask and a slight curve, like an old TV (CRT-Lottes)");
            menuLod = new ToolStripMenuItem("Detailed distance", Glyph('\uE739'), async (s, e) => { var g = gameMenu.Tag as GameDef; if (g != null) await OnSwitch(g, SwLod); });
            Hint(menuLod, () => "Lights visible far away and more of the city drawn at a distance (Project2DFX)");
            gameMenu.Items.AddRange(new ToolStripItem[] { menuLook, menuCrt, menuLod, menuBorderless, menuAudio, menuCity, new ToolStripSeparator(), menuFolder, menuCleanup, new ToolStripSeparator(), menuReinstall, menuUninstall });
            Hint(menuLook, () => "PS2 colours, lighting and reflections (SkyGfx by aap)");

            int x = 20;
            foreach (var g in Games.All)
            {
                var card = new RoundPanel { Location = new Point(x, 297), Size = new Size(274, 140), BackColor = Dark, Fill = CardColor };
                card.Controls.Add(new Label { Text = g.Name, Font = new Font("Segoe UI Semibold", 13F), Location = new Point(16, 14), AutoSize = true, BackColor = Color.Transparent });
                var status = new Label { ForeColor = Muted, Font = new Font("Segoe UI", 9.5F), Location = new Point(16, 44), Size = new Size(242, 36), BackColor = Color.Transparent };
                card.Controls.Add(status);

                var button = AccentButton("Install", new Point(16, 86), new Size(242, 40), 11F);
                button.Tag = g;
                button.Click += async (s, e) => await OnGameButton((GameDef)((Button)s).Tag);
                card.Controls.Add(button);

                var more = GhostButton("\uE713", new Point(216, 86), new Size(42, 40));   // gear: the game's settings
                ((GlyphButton)more).NoPress = true;
                more.Tag = g;
                more.Visible = false;
                moreButtons.Add(more);   // hover opens its menu (MenuHover); a click does nothing
                card.Controls.Add(more);

                Controls.Add(card);
                cardStatus[g.Key] = status;
                cardButton[g.Key] = button;
                cardMore[g.Key] = more;
                x += 290;
            }

            progress = new ThinProgress { Location = new Point(20, 451), Size = new Size(860, 3), Visible = false };
            Controls.Add(progress);

            statusLabel = new Label { Location = new Point(20, 464), Size = new Size(474, 34), Text = "Ready.", ForeColor = Muted, TextAlign = ContentAlignment.MiddleLeft, AutoEllipsis = true };
            Controls.Add(statusLabel);

            installAllButton = AccentButton("Install all", new Point(504, 464), new Size(180, 34), 10F);
            installAllButton.Click += async (s, e) =>
            {
                if (updateCts != null) { updateCts.Cancel(); Status("Cancelling the update..."); return; }
                await OnInstallAll();
            };
            ((IconButton)installAllButton).Glyph = '\uE896';
            Controls.Add(installAllButton);

            gameMenu.ShowItemToolTips = false;
            Hint(menuFolder, () => { var g = gameMenu.Tag as GameDef; return g != null ? Installer.InstallDir(settings, g) : null; });
            KeepOpenOnClick(gameMenu, menuLook, menuCrt, menuLod, menuBorderless, menuAudio);
            KeepOpenOnClick(menuCity.DropDown, menuCityLevels);
            gameMenu.Closing += (s, e) =>
            {
                if (e.CloseReason == ToolStripDropDownCloseReason.ItemClicked && keepMenuOpen) e.Cancel = true;
                // a click on its own ••• button does nothing
                if (e.CloseReason == ToolStripDropDownCloseReason.AppClicked && gameMenuOwner != null
                    && gameMenuOwner.RectangleToScreen(gameMenuOwner.ClientRectangle).Contains(Control.MousePosition)) e.Cancel = true;
            };
            gameMenu.Closed += (s, e) => HintPopup.HideNow();
            gameMenu.Closed += (s, e) => RestoreStatus();
            gameMenu.Closed += (s, e) =>
            {
                foreach (var b in moreButtons) ((GlyphButton)b).Held = false;
                var p = Control.MousePosition;
                menuLeftOn = moreButtons.FirstOrDefault(b => b.Visible && b.RectangleToScreen(b.ClientRectangle).Contains(p));
            };
            menuHover.Tick += (s, e) => MenuHover();
            menuHover.Start();
            Disposed += (s, e) => menuHover.Dispose();
            // Submenus close the moment the pointer is on another row (Windows waits ~400 ms, so a submenu and the next
            // row's hint could overlap), and an open submenu hides any hint
            foreach (ToolStripItem it in gameMenu.Items)
            {
                var row = it;
                row.MouseEnter += (s, e) => { foreach (var sub in new[] { menuCity, menuCleanup }) if (!ReferenceEquals(sub, row) && sub.DropDown.Visible) sub.HideDropDown(); };
            }
            // ... and open the moment the pointer is on them (owner: no waiting)
            foreach (var sub in new[] { menuCity, menuCleanup })
            {
                var item = sub;
                item.MouseEnter += (s, e) => { if (item.Enabled && !item.DropDown.Visible) item.ShowDropDown(); PlaceSubmenu(item); };
            }
            menuCity.DropDownOpened += (s, e) => HintPopup.HideNow();
            menuCleanup.DropDownOpened += (s, e) => HintPopup.HideNow();
            // submenus touch the menu: right edge to left edge, top level with their row
            foreach (var sub in new[] { menuCity, menuCleanup })
            {
                var item = sub;
                // WinForms puts its own offset back after any Location change, so the window itself is moved, once
                // WinForms is done opening it
                item.DropDown.Opened += (s, e) => BeginInvoke((Action)(() => PlaceSubmenu(item)));
            }

            // One button each (owner: only a few settings, no menu): disc folder, games folder, log, version
            discsButton = (GlyphButton)GhostButton("\uE958", new Point(694, 464), new Size(42, 34));
            discsButton.Click += async (s2, e2) => { HintPopup.HideNow(); await SelectDiscFolder(); };
            HintPopup.Attach(discsButton, () => (string.IsNullOrEmpty(settings.DiscFolder) || !Directory.Exists(settings.DiscFolder) || discs == null || discs.Count == 0
                ? "Disks: not found" : "Disks: " + settings.DiscFolder) + "\nOnly needed to install or reinstall");
            gamesButton = (GlyphButton)GhostButton("\uE838", new Point(742, 464), new Size(42, 34));
            gamesButton.Click += (s2, e2) => { HintPopup.HideNow(); OnInstallFolderLink(); };
            HintPopup.Attach(gamesButton, () => (Games.All.Any(g => Installer.IsInstalled(settings, g)) ? "Games: " : "Install to: ") + settings.InstallRoot);
            logButton = (GlyphButton)GhostButton("\uE8A5", new Point(790, 464), new Size(42, 34));
            logButton.Click += (s2, e2) => { HintPopup.HideNow(); ToggleLog(); logButton.Active = logView.Visible; };
            HintPopup.Attach(logButton, () => logView.Visible ? "Hide log" : "Show log");
            versionButton = (GlyphButton)GhostButton("\uE895", new Point(838, 464), new Size(42, 34));
            versionButton.Click += async (s2, e2) => { HintPopup.HideNow(); await OnCheckUpdates(); };
            versionButton.MouseEnter += (s2, e2) => { var _ = RefreshRemoteVersion(); };
            HintPopup.Attach(versionButton, VersionText);
            Controls.AddRange(new Control[] { discsButton, gamesButton, logButton, versionButton });

            logView = new LogView() { Location = new Point(20, BaseHeight), Size = new Size(860, LogHeight - 20), Visible = false };
            Controls.Add(logView);

            Shown += async (s, e) => await OnShown();
            // While a game runs the launcher can't be closed: it keeps the frame limiter and settings held, collects the logs
            // and puts things back when the game exits (owner). Windows shutting down still closes it.
            FormClosing += (s, e) =>
            {
                if (!playing || e.CloseReason == CloseReason.WindowsShutDown || e.CloseReason == CloseReason.TaskManagerClosing) return;
                e.Cancel = true;
                Status("Close the game first: the launcher keeps it running right while you play.");
                System.Media.SystemSounds.Beep.Play();
            };
        }

        private readonly LogView logView;
        private const int BaseHeight = 510, LogHeight = 330;

        // Shows or hides the log under the cards; the window grows or shrinks by its height and stays on the screen
        private void ToggleLog()
        {
            bool show = !logView.Visible;
            SuspendLayout();
            // from the panel's own (DPI-scaled) position: closed = up to its top, open = its bottom plus the same margin as the sides
            ClientSize = new Size(ClientSize.Width, show ? logView.Bottom + logView.Left : logView.Top);
            logView.Visible = show;
            ResumeLayout();
            var area = Screen.FromControl(this).WorkingArea;
            if (Bottom > area.Bottom) Top = Math.Max(area.Top, area.Bottom - Height);
        }

        // Menus open on mouse down and a press on their own button closes them, however fast you click
        // The ••• menus work on hover only (owner): pointer on a ••• button opens its menu (another one's switches over),
        // pointer away from the button, the menu and its open submenu closes it after a moment; clicks do nothing.
        // Polled, because an open menu keeps mouse events from the window.
        private readonly List<Button> moreButtons = new List<Button>();
        private readonly System.Windows.Forms.Timer menuHover = new System.Windows.Forms.Timer { Interval = 50 };
        private DateTime? menuOutSince;
        private Button menuLeftOn;   // closed (Esc, an item) while on this button: opens again only after leaving it

        private void MenuHover()
        {
            var pos = Control.MousePosition;
            var over = moreButtons.FirstOrDefault(b => b.Visible && b.Enabled && b.RectangleToScreen(b.ClientRectangle).Contains(pos));
            if (over == null) menuLeftOn = null;
            if (gameMenu.Visible)
            {
                if (over != null && !ReferenceEquals(over, gameMenuOwner)) { ShowGameMenu(over); menuOutSince = null; return; }
                bool inside = over != null || MenuArea().Any(r => r.Contains(pos));
                if (inside) { menuOutSince = null; return; }
                if (menuOutSince == null) menuOutSince = DateTime.Now;
                else { menuOutSince = null; gameMenu.Close(); }   // away: gone at once (button, menu and submenus touch)
                return;
            }
            menuOutSince = null;
            if (over != null && !ReferenceEquals(over, menuLeftOn) && ActiveForm == this && !busy) ShowGameMenu(over);
        }

        // A submenu flush against its menu (left edge on the menu's right edge, top level with its row), by window position
        private static void PlaceSubmenu(ToolStripMenuItem item)
        {
            var dd = item.DropDown;
            if (!dd.Visible || item.Owner == null || !item.Owner.IsHandleCreated) return;
            var menu = WinApi.WindowRect(item.Owner.Handle);
            var row = item.Owner.RectangleToScreen(item.Bounds);
            var self = WinApi.WindowRect(dd.Handle);
            var area = Screen.FromRectangle(menu).WorkingArea;
            int x = menu.Right + self.Width <= area.Right ? menu.Right : menu.Left - self.Width;
            int y = Math.Max(area.Top, Math.Min(area.Bottom - self.Height, row.Top - dd.Padding.Top));
            if (self.X != x || self.Y != y) WinApi.MoveWindowTo(dd.Handle, x, y);
        }

        // The menu, its open submenu and the gap between the ••• button and the menu
        private IEnumerable<Rectangle> MenuArea()
        {
            yield return gameMenu.Bounds;
            foreach (var sub in new[] { menuCity, menuCleanup }) if (sub.DropDown.Visible) yield return WinApi.WindowRect(sub.DropDown.Handle);   // moved by us: the real window
            if (gameMenuOwner != null)
            {
                var r = gameMenuOwner.RectangleToScreen(gameMenuOwner.ClientRectangle);
                yield return Rectangle.FromLTRB(r.Left, r.Top, Math.Max(r.Right, gameMenu.Bounds.Left + 40), gameMenu.Bounds.Top + 2);
            }
        }

        // Switches and City life levels keep the menu open, so several can be set in one go and the tick updates in place
        private bool keepMenuOpen;

        private void KeepOpenOnClick(ToolStripDropDown menu, params ToolStripItem[] items)
        {
            menu.ItemClicked += (s, e) =>
            {
                if (!items.Contains(e.ClickedItem)) return;
                keepMenuOpen = true;
                var g = gameMenu.Tag as GameDef;
                BeginInvoke(new Action(async () =>
                {
                    keepMenuOpen = false;
                    await Task.Delay(30);
                    while (busy) await Task.Delay(100);
                    if (g != null && gameMenu.Visible && ReferenceEquals(gameMenu.Tag, g)) RefreshGameMenu(g);
                }));
            };
            menu.Closing += (s, e) => { if (e.CloseReason == ToolStripDropDownCloseReason.ItemClicked && keepMenuOpen) e.Cancel = true; };
        }

        private void RefreshGameMenu(GameDef g)
        {
            menuReinstall.Enabled = !busy && InstallDisc(g) != null;
            menuUninstall.Enabled = !busy;
            menuLook.Enabled = menuBorderless.Enabled = menuAudio.Enabled = menuCrt.Enabled = !busy;
            menuLod.Enabled = !busy;
            menuCity.Visible = true;   // all three (III/VC: traffic only so far)
            for (int i = 0; i < 3; i++) menuCityLevels[i].Image = Glyph(settings.CityLife == i ? '\uE73A' : '\uE739');
            menuLod.Image = Glyph(Ticked(g, SwLod) ? '\uE73A' : '\uE739');
            menuCrt.Image = Glyph(Ticked(g, SwCrt) ? '\uE73A' : '\uE739');
            menuCleanup.Enabled = !busy;
            menuAudio.Image = Glyph(Ticked(g, SwAudio) ? '\uE73A' : '\uE739');
            menuBorderless.Image = Glyph(Ticked(g, SwBorderless) ? '\uE73A' : '\uE739');
            menuLook.Image = Glyph(Ticked(g, SwLook) ? '\uE73A' : '\uE739');
        }

        private string savedStatus;

        // Shows extra info (like a folder path) in the status line while an item is hovered
        private void Hint(ToolStripItem item, Func<string> text)
        {
            // A dark popup beside the menu (the status line below is often covered by the menu itself)
            item.MouseEnter += (s, e) => HintPopup.ShowFor(item, text());
            item.MouseLeave += (s, e) => HintPopup.HideNow();
            item.VisibleChanged += (s, e) => { if (!item.Visible) HintPopup.HideNow(); };
        }

        private void RestoreStatus()
        {
            if (savedStatus != null) { statusLabel.Text = savedStatus; savedStatus = null; }
        }

        private void ShowGameMenu(Button more)
        {
            gameMenuOwner = more;
            foreach (var b in moreButtons) ((GlyphButton)b).Held = ReferenceEquals(b, more);
            var g = (GameDef)more.Tag;
            gameMenu.Tag = g;
            RefreshGameMenu(g);
            gameMenu.Show(more.PointToScreen(new Point(0, more.Height)));   // right under the button, no gap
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
            private bool hover, down;
            public char? Glyph { get; set; }
            public const char PlayShape = '\u25B6';   // drawn as a vector triangle, not a font glyph

            public IconButton()
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
                FlatStyle = FlatStyle.Flat;
                FlatAppearance.BorderSize = 0;
            }

            protected override bool ShowFocusCues { get { return false; } }
            protected override void OnMouseEnter(EventArgs e) { hover = true; Invalidate(); base.OnMouseEnter(e); }
            protected override void OnMouseLeave(EventArgs e) { hover = down = false; Invalidate(); base.OnMouseLeave(e); }
            protected override void OnMouseDown(MouseEventArgs e) { down = true; Invalidate(); base.OnMouseDown(e); }
            protected override void OnMouseUp(MouseEventArgs e) { down = false; Invalidate(); base.OnMouseUp(e); }
            protected override void OnEnabledChanged(EventArgs e) { Invalidate(); base.OnEnabledChanged(e); }

            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                g.Clear(SurfaceOf(this));
                Color surface = SurfaceOf(this);
                Color fill = !Enabled ? Color.FromArgb((Accent.R + surface.R) / 2, (Accent.G + surface.G) / 2, (Accent.B + surface.B) / 2)   // dimmed yellow
                           : down ? Color.FromArgb(222, 172, 52) : hover ? Color.FromArgb(255, 212, 102) : Accent;
                Color ink = Color.FromArgb(20, 20, 20);   // always black, also when disabled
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
            private bool hover, down, active;
            public bool NoPress;   // looks the same when clicked (the gear buttons: hover-only)
            // Active: filled, icon in the accent colour (the log button while the log is open; an update to get)
            public bool Active { get { return active; } set { if (active != value) { active = value; Invalidate(); } } }

            public GlyphButton()
            {
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
                FlatStyle = FlatStyle.Flat;
                FlatAppearance.BorderSize = 0;
            }

            protected override bool ShowFocusCues { get { return false; } }
            protected override void OnMouseEnter(EventArgs e) { hover = true; Invalidate(); base.OnMouseEnter(e); }
            protected override void OnMouseLeave(EventArgs e) { hover = down = false; Invalidate(); base.OnMouseLeave(e); }
            protected override void OnMouseDown(MouseEventArgs e) { down = !NoPress; Invalidate(); base.OnMouseDown(e); }
            protected override void OnMouseUp(MouseEventArgs e) { down = false; Invalidate(); base.OnMouseUp(e); }
            protected override void OnEnabledChanged(EventArgs e) { Invalidate(); base.OnEnabledChanged(e); }
            // Held: its menu is open, so it stays lit as one piece with the menu
            private bool held;
            public bool Held { get { return held; } set { if (held != value) { held = value; Invalidate(); } } }

            protected override void OnPaint(PaintEventArgs e)
            {
                var g = e.Graphics;
                Color bg = SurfaceOf(this);
                g.Clear(bg);
                g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                Color fill = !Enabled ? bg : down ? Line : active ? (hover ? Color.FromArgb(62, 65, 76) : Line) : hover || held ? CardHover : bg;
                using (var path = IconButton.Rounded(new Rectangle(0, 0, Width - 1, Height - 1), 6))
                {
                    using (var b = new SolidBrush(fill)) g.FillPath(b, path);
                    using (var p = new Pen(Enabled ? Line : Color.FromArgb(42, 44, 52))) g.DrawPath(p, path);
                }
                TextRenderer.DrawText(g, Text, Font, ClientRectangle, !Enabled ? Color.FromArgb(90, 93, 102) : active ? Accent : TextColor,
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
            }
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

        private static ToolStripDropDownMenu DarkMenuDropDown()
        {
            var m = new ToolStripDropDownMenu { Renderer = new DarkRenderer(), ShowImageMargin = true, ImageScalingSize = new Size(20, 20), Font = new Font("Segoe UI", 10F) };
            m.ForeColor = TextColor;
            m.Padding = new Padding(4);
            m.ItemAdded += (s, e) => { e.Item.ForeColor = TextColor; e.Item.Padding = new Padding(6, 4, 6, 4); };
            m.Opened += (s, e) => { WinApi.Round(m.Handle); WinApi.NoBorder(m.Handle); };
            return m;
        }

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
            public ThinProgress() { DoubleBuffered = true; BackColor = Line; }
            public int Value { get { return value; } set { this.value = Math.Max(0, Math.Min(100, value)); Invalidate(); } }
            protected override void OnPaint(PaintEventArgs e)
            {
                using (var b = new SolidBrush(Accent)) e.Graphics.FillRectangle(b, 0, 0, Width * value / 100, Height);
            }
        }

        // ---- status helpers (safe from any thread) ----

        private void Report(string message, int percent)
        {
            if (InvokeRequired) { BeginInvoke(new Action(() => Report(message, percent))); return; }
            if (message != null) statusLabel.Text = message;
            if (percent >= 0) progress.Value = percent;
        }

        private void Status(string message) { Report(message, -1); }

        private void SetBusy(bool on)
        {
            busy = on;
            foreach (var b in cardButton.Values) b.Enabled = !on;
            foreach (var b in cardMore.Values) b.Enabled = !on;
            installAllButton.Enabled = !on;
            discsButton.Enabled = gamesButton.Enabled = !on;
            UpdateVersionItem();
            progress.Visible = on;
            if (!on) progress.Value = 0;
            UseWaitCursor = on && !playing;
            if (!on) UpdateCards();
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
                    cardStatus[g.Key].Text = "Ready to play";
                }
                else
                {
                    b.Text = "Install";
                    cardStatus[g.Key].Text = !hasInstall ? "Disk not found in your disk folder"
                        : "Ready to install from your disk" + (g.Key != "gtasa" && !hasPlay ? " • Play disk missing" : "");
                }
                b.Enabled = !busy && (installed || hasInstall);
                b.Width = installed ? 194 : 242;
                cardMore[g.Key].Visible = installed;
                cardMore[g.Key].Enabled = !busy;
            }
            int todo = Installable().Count();
            installAllButton.Visible = todo > 1;
            installAllButton.Enabled = !busy && todo > 0;
            installAllButton.Text = "Install all (" + todo + ")";
        }

        // ---- startup ----

        private async Task OnShown()
        {
            Updater.CleanupOld();
            Log.Write("---- Launcher " + App.Version + " starting (" + Environment.OSVersion.VersionString + ")");
            SetBusy(true);
            Status("Checking for updates...");
            var remote = await Task.Run(() => Updater.Remote());
            remoteVersion = remote; remoteChecked = DateTime.Now;
            if (remote != null && remote > App.Version)
            {
                if (await RunUpdate(remote))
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
            Status("Ready.");
        }

        private async Task Scan()
        {
            SetBusy(true);
            Status("Looking for your disks...");
            string folder = settings.DiscFolder;
            discs = await Task.Run(() => Discs.Find(folder));
            SetBusy(false);
            Status("Ready.");
        }

        private async Task SelectDiscFolder()
        {
            {
                string picked = FolderPicker.Pick(this, "Choose the folder with your GTA disk images", settings.DiscFolder, false);
                if (picked == null) return;
                settings.DiscFolder = picked;
                settings.Save();
                Log.Write("Disk folder: " + settings.DiscFolder);
            }
            await Scan();
        }

        // ---- install location ----

        private bool SelectInstallRoot(bool firstTime)
        {
            if (firstTime)
            {
                var answer = Dialog.Show(this, "The games will be installed to:\n\n" + settings.InstallRoot + "\n\nUse this folder? Choose No to pick another one.",
                    App.Name, MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
                if (answer == DialogResult.Cancel) return false;
                if (answer == DialogResult.Yes) { settings.InstallRootChosen = true; settings.Save(); return true; }
            }
            {
                string chosen = FolderPicker.Pick(this, "Choose where to install the games", Directory.Exists(settings.InstallRoot) ? settings.InstallRoot : null, true);
                if (chosen == null) return false;
                if (!string.Equals(Path.GetFileName(chosen), App.Name, StringComparison.OrdinalIgnoreCase)) chosen = Path.Combine(chosen, App.Name);
                settings.InstallRoot = chosen;
                settings.InstallRootChosen = true;
                settings.Save();
                Log.Write("Install folder: " + chosen);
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

        // ---- updates ----

        // A switch shown on must really be on: after the game closes, one line says whether every switch that's on had its
        // files loaded in the game ("Switch check: all on and loaded" or "Switch check failed: ... not loaded")
        private static void SwitchCheck(GameDef g, string dir, HashSet<string> seen)
        {
            Func<string, bool> loaded = rel => seen.Contains(Path.Combine(dir, rel));
            var checks = new List<Tuple<string, string[]>>();
            bool iiiVc = g.Key != "gtasa";
            if (Looks.IsClassic(dir)) checks.Add(Tuple.Create("Classic PS2 look", iiiVc ? new[] { @"scripts\skygfx.asi", @"scripts\sharptrails.asi" } : new[] { @"scripts\skygfx.asi" }));
            if (Crt.IsOn(g, dir)) checks.Add(Tuple.Create("CRT screen", new[] { @"scripts\cte.asi" }));
            if (Lod.IsOn(g, dir)) checks.Add(Tuple.Create("Detailed distance", new[] { @"scripts\" + (g.Key == "gta3" ? "IIILodLights" : g.Key == "gtavc" ? "VCLodLights" : "SALodLights") + ".asi", @"scripts\III.VC.SA.LimitAdjuster.asi" }));
            if (Borderless.IsOn(dir)) checks.Add(Tuple.Create("Borderless window", new[] { "dxwrapper.dll" }));
            if (BetterAudio.IsOn(dir)) checks.Add(Tuple.Create("Better audio", new[] { "dsound.dll", "dsoal-aldrv.dll" }));
            if (checks.Count == 0) return;
            if (seen.Count == 0) { Log.Write("Switch check: skipped (the game's modules couldn't be read)"); return; }
            var bad = checks.Select(c => Tuple.Create(c.Item1, c.Item2.Where(f => !loaded(f)).ToList())).Where(c => c.Item2.Count > 0).ToList();
            if (bad.Count == 0)
                Log.Write("Switch check: all on and loaded (" + string.Join(", ", checks.Select(c => c.Item1)) + ")");
            else
                foreach (var b in bad) Log.Write("Switch check failed: " + b.Item1 + " is on but " + string.Join(", ", b.Item2) + " wasn't loaded");
        }

        // The settings menu's version row: latest / update to x (click) / couldn't check (click to try again)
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
            installAllButton.Enabled = true;
            Status("Updating to " + remote + "...");
            bool ok = false;
            try
            {
                ok = await Task.Run(() => Updater.Apply(remote, pct => Report("Updating to " + remote + "... " + pct + "%", pct), ct));
            }
            finally
            {
                bool cancelled = ct.IsCancellationRequested;
                lastUpdateCancelled = cancelled;
                updateCts.Dispose();
                updateCts = null;
                ((IconButton)installAllButton).Glyph = '\uE896';
                installAllButton.Enabled = !busy;
                if (!ok) Status(cancelled ? "Update cancelled. Still on " + App.Version + "." : "Couldn't update right now. Still on " + App.Version + ".");
            }
            return ok;
        }
        private DateTime remoteChecked = DateTime.MinValue;
        private bool checkingRemote;

        // The version button: a tick when this is the latest, a circled ! when an update is out or the check failed
        private void UpdateVersionItem()
        {
            if (versionButton == null) return;
            bool newer = remoteVersion != null && remoteVersion > App.Version;
            versionButton.Text = checkingRemote && remoteVersion == null ? "\uE895" : newer || (remoteVersion == null && remoteChecked != DateTime.MinValue) ? "\uE783" : remoteVersion != null ? "\uE930" : "\uE895";   // circled tick = up to date
            versionButton.Active = newer;
            versionButton.Enabled = !busy || updateCts != null;
            versionButton.Invalidate();
        }

        private string VersionText()
        {
            string v = "Version " + App.Version;
            if (remoteVersion != null && remoteVersion > App.Version) return v + "\nUpdate to " + remoteVersion + " (click)";
            if (remoteVersion != null) return v + ", the latest";
            if (remoteChecked != DateTime.MinValue && !checkingRemote) return v + "\nCouldn't check for updates (click to try again)";
            return v + "\nChecking for updates...";
        }

        private async Task RefreshRemoteVersion()
        {
            if (checkingRemote) return;   // every hover over the version button checks (no checks in the background)
            checkingRemote = true;
            UpdateVersionItem();
            try { remoteVersion = await Task.Run(() => Updater.Remote()) ?? remoteVersion; }
            catch { }
            remoteChecked = DateTime.Now;
            checkingRemote = false;
            UpdateVersionItem();
            if (versionButton.RectangleToScreen(versionButton.ClientRectangle).Contains(Control.MousePosition)) HintPopup.ShowNear(versionButton, VersionText());
        }

        private async Task OnCheckUpdates()
        {
            if (busy) return;
            SetBusy(true);
            Status("Checking for updates...");
            var remote = await Task.Run(() => Updater.Remote());
            remoteVersion = remote ?? remoteVersion; remoteChecked = DateTime.Now;
            if (remote == null)
            {
                SetBusy(false);
                Status("Ready.");
                Dialog.Show(this, "Couldn't reach GitHub to check for updates. Check your internet connection and try again.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            if (remote <= App.Version)
            {
                SetBusy(false);
                Status("Ready.");
                Dialog.Show(this, "You have the latest version (" + App.Version + ").", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }
            if (await RunUpdate(remote))
            {
                Process.Start(App.ExePath);
                Close();
                return;
            }
            SetBusy(false);
            if (lastUpdateCancelled) return;   // the status line already says so
            Status("Ready.");
            Dialog.Show(this, "Couldn't download version " + remote + " right now. Check your connection and try again in a bit.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information);
        }

        // ---- uninstall ----

        private async Task OnUninstall(GameDef g)
        {
            if (busy || !Installer.IsInstalled(settings, g)) return;
            string dir = Installer.InstallDir(settings, g);
            var answer = Dialog.Show(this, "Uninstall " + g.Name + "?\n\nThis deletes:\n" + dir + "\n\nYour saved games are kept (they're in Documents), and your disk images aren't touched. You can install it again any time.",
                App.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2);
            if (answer != DialogResult.Yes) return;
            SetBusy(true);
            Status("Uninstalling " + g.Name + "...");
            try
            {
                await Task.Run(() => Installer.Uninstall(settings, g));
                Status(g.Name + " uninstalled.");
            }
            catch (Exception e)
            {
                Log.Write("Uninstall of " + g.Key + " failed: " + e);
                Dialog.Show(this, "Couldn't fully uninstall " + g.Name + ":\n\n" + e.Message + "\n\nIf the game is running, close it and try again.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
                Status("Ready.");
            }
            finally { SetBusy(false); }
        }

        // The five switches. What's ticked is stored in cte.ini ("<game>.<key>"), so it survives a deleted or reinstalled
        // game; the files in the game folder are made to match before every Play (owner: if it's checked, it's on).
        internal sealed class Sw
        {
            public string Key, Name;
            public Func<GameDef, string, bool> IsOn;
            public Action<GameDef, string, bool, Action<string>> Set;
        }
        static readonly Sw SwLook = new Sw { Key = "look", Name = "classic PS2 look", IsOn = (g, d) => Looks.IsClassic(d), Set = (g, d, on, st) => Looks.SetClassic(g, d, on, st) };
        static readonly Sw SwCrt = new Sw { Key = "crt", Name = "CRT screen", IsOn = (g, d) => Crt.IsOn(g, d), Set = (g, d, on, st) => Crt.Set(g, d, on, st) };
        static readonly Sw SwLod = new Sw { Key = "lod", Name = "detailed distance", IsOn = (g, d) => Lod.IsOn(g, d), Set = (g, d, on, st) => Lod.Set(g, d, on, st) };
        static readonly Sw SwBorderless = new Sw { Key = "borderless", Name = "borderless window", IsOn = (g, d) => Borderless.IsOn(d), Set = (g, d, on, st) => Borderless.Set(g, d, on, st) };
        static readonly Sw SwAudio = new Sw { Key = "audio", Name = "better audio", IsOn = (g, d) => BetterAudio.IsOn(d), Set = (g, d, on, st) => BetterAudio.Set(g, d, on, st) };
        static readonly Sw[] AllSwitches = { SwLook, SwBorderless, SwAudio, SwLod, SwCrt };

        // Ticked? From cte.ini; not stored yet: what the game folder has now (older versions), or on for a new install
        private bool Ticked(GameDef g, Sw sw)
        {
            string v = settings.Get(g.Key + "." + sw.Key);
            if (v != null) return v == "1";
            bool on = !Installer.IsInstalled(settings, g) || sw.IsOn(g, Installer.InstallDir(settings, g));
            settings.Set(g.Key + "." + sw.Key, on ? "1" : "0");
            settings.Save();
            return on;
        }

        // Makes the game folder match what's ticked (before Play, after an install)
        private void ApplySwitches(GameDef g, string dir, Dictionary<Sw, bool> want)
        {
            foreach (var sw in AllSwitches)
                try { if (sw.IsOn(g, dir) != want[sw]) sw.Set(g, dir, want[sw], Status); }
                catch (Exception e) { Log.Write("Couldn't switch " + sw.Name + " for " + g.Name + ": " + e.Message); }
        }

        private Dictionary<Sw, bool> Wanted(GameDef g) { return AllSwitches.ToDictionary(sw => sw, sw => Ticked(g, sw)); }

        private async Task OnSwitch(GameDef g, Sw sw)
        {
            if (busy || !Installer.IsInstalled(settings, g)) return;
            string dir = Installer.InstallDir(settings, g);
            if (Installer.IsRunning(settings, g)) { Dialog.Show(this, g.Name + " is running. Close it first, then switch " + sw.Name + ".", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
            bool on = !Ticked(g, sw);
            SetBusy(true);
            try
            {
                await Task.Run(() => sw.Set(g, dir, on, Status));
                settings.Set(g.Key + "." + sw.Key, on ? "1" : "0");
                settings.Save();
                Status(g.Name + ": " + sw.Name + " " + (on ? "on." : "off."));
            }
            catch (Exception e)
            {
                Log.Write(sw.Name + " switch for " + g.Key + " failed: " + e);
                Dialog.Show(this, "Couldn't switch " + sw.Name + " for " + g.Name + ":\n\n" + e.Message, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
                Status("Ready.");
            }
            finally { SetBusy(false); }
        }

        private async Task InstallMods(GameDef g)
        {
            string dir = Installer.InstallDir(settings, g);
            try
            {
                await Task.Run(() => Mods.Install(g, dir, Status));
                // The switches as stored in cte.ini (a new install: all on, the best setup from the first start; a reinstall:
                // as they were). Read before the game counts as installed, so nothing is taken from the fresh folder.
                var want = AllSwitches.ToDictionary(sw => sw, sw => { string v = settings.Get(g.Key + "." + sw.Key); return v == null || v == "1"; });
                foreach (var sw in AllSwitches) settings.Set(g.Key + "." + sw.Key, want[sw] ? "1" : "0");
                settings.Save();
                await Task.Run(() => { foreach (var sw in AllSwitches) try { sw.Set(g, dir, want[sw], Status); } catch (Exception e) { Log.Write("Default switch for " + g.Key + " failed: " + e.Message); } });
            }
            catch (Exception e)
            {
                Log.Write("Mods for " + g.Key + " failed: " + e);
                pendingWarnings.Add("Couldn't install SilentPatch / Widescreen Fix for " + g.Name + " (" + e.Message + "). The game is installed; the launcher will try again next time you press Play.");
            }
        }

        // ---- actions ----

        private async Task<bool> InstallOne(GameDef g)
        {
            var installer = new Installer(settings, discs, Report);
            await Task.Run(() => installer.Install(g));
            await InstallMods(g);
            Report(g.Name + " installed.", 100);
            if (installer.LastWarning != null) pendingWarnings.Add(installer.LastWarning);
            return true;
        }


        // Delete saves (for good) and/or reset the settings: the settings file is deleted and the launcher's defaults
        // are written straight away (III/VC: a complete file; SA: applied as soon as the game saves its settings)
        private async Task OnCleanup(GameDef g, bool saves, bool settingsFiles)
        {
            if (busy) return;
            if (Installer.IsRunning(settings, g)) { Dialog.Show(this, g.Name + " is running. Close it first.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); return; }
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
                    UserFiles.Delete(files);
                    if (settingsFiles)
                    {
                        if (g.Key == "gtasa") SaSettings.Prepare(UserFiles.Folder(g), dir);
                        else ClassicSettings.Prepare(g, UserFiles.Folder(g), dir);
                    }
                });
                Log.Write("Cleanup for " + g.Key + ": " + files.Count + " files deleted (saves: " + saves + ", settings reset: " + settingsFiles + ")");
                Status(g.Name + ": " + (saves && nSaves > 0 ? "saves deleted" : "") + (saves && nSaves > 0 && settingsFiles ? ", " : "") + (settingsFiles ? "settings reset to the defaults" : "") + ".");
            }
            catch (Exception e)
            {
                Log.Write("Cleanup for " + g.Key + " failed: " + e);
                Dialog.Show(this, "Couldn't finish this for " + g.Name + ":\n\n" + e.Message, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
                Status("Ready.");
            }
            finally { SetBusy(false); }
        }




        private async Task OnReinstall(GameDef g)
        {
            if (busy || !Installer.IsInstalled(settings, g)) return;
            string dir = Installer.InstallDir(settings, g);
            var answer = Dialog.Show(this, "Reinstall " + g.Name + "?\n\nEverything in\n" + dir + "\nis deleted and installed fresh from your disk, mods included. Your saved games are kept (they're in Documents).",
                App.Name, MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2);
            if (answer != DialogResult.Yes) return;
            SetBusy(true);
            try
            {
                Status("Removing " + g.Name + "...");
                await Task.Run(() => Installer.Uninstall(settings, g));
                await InstallOne(g);
                ShowPendingWarnings();
            }
            catch (Exception e)
            {
                Log.Write("Reinstall of " + g.Key + " failed: " + e);
                Dialog.Show(this, "Something went wrong reinstalling " + g.Name + ":\n\n" + e.Message + "\n\nIf the game is running, close it and try again.", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
                Status("Ready.");
            }
            finally { progress.Value = 0; SetBusy(false); }
        }

        private async Task OnGameButton(GameDef g)
        {
            if (busy) return;
            if (Installer.IsInstalled(settings, g)) { await Play(g); return; }
            if (!settings.InstallRootChosen && !SelectInstallRoot(true)) return;
            SetBusy(true);
            try { await InstallOne(g); ShowPendingWarnings(); }
            catch (Exception e)
            {
                Log.Write("Install of " + g.Key + " failed: " + e);
                Dialog.Show(this, "Something went wrong with " + g.Name + ":\n\n" + e.Message + "", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
                Status("Ready.");
            }
            finally { progress.Value = 0; SetBusy(false); }
        }

        private async Task OnInstallAll()
        {
            if (busy) return;
            var todo = Installable().ToList();
            if (todo.Count == 0) return;
            if (!settings.InstallRootChosen && !SelectInstallRoot(true)) return;
            SetBusy(true);
            var ok = new List<string>();
            var failed = new List<string>();
            foreach (var g in todo)
            {
                try { await InstallOne(g); ok.Add(g.Name); }
                catch (Exception e)
                {
                    Log.Write("Install of " + g.Key + " failed: " + e);
                    failed.Add(g.Name + ": " + e.Message);
                }
                progress.Value = 0;
                UpdateCards();
            }
            SetBusy(false);
            Status("Ready.");
            string msg = ok.Count > 0 ? "Installed: " + string.Join(", ", ok) + "." : "";
            if (failed.Count > 0) msg += "\n\nNot installed:\n" + string.Join("\n", failed) + "";
            if (pendingWarnings.Count > 0) { msg += "\n\n" + string.Join("\n\n", pendingWarnings); pendingWarnings.Clear(); }
            Dialog.Show(this, msg.Trim(), App.Name, MessageBoxButtons.OK, failed.Count > 0 ? MessageBoxIcon.Warning : MessageBoxIcon.Information);
        }

        private async Task Play(GameDef g)
        {
            string dir = Installer.InstallDir(settings, g);
            string exe = Path.Combine(dir, g.Exe);

            // One game's lines start here (the log's copy button copies from this line to the next game start)
            Log.Write("Starting " + g.Name);
            Log.Write("Exe: " + exe);
            var audio = AudioOut.Default();
            bool betterAudio = BetterAudio.IsOn(dir);
            if (audio != null) { string so = "Sound output: " + audio.Name + ", " + audio.SampleRate + " Hz" + (audio.Headphones ? ", headphones" : ""); if (!betterAudio) Log.Write(so); }   // with Better audio its own "Audio:" line says it
            if (betterAudio) { try { BetterAudio.Configure(dir, audio); } catch (Exception e) { Log.Write("Audio config failed: " + e.Message); } }
            if (audio == null) Log.Write("Sound output: none reported by Windows (" + AudioOut.LastResult + "); starting anyway");

            SetBusy(true);
            if (!Mods.Installed(g, dir)) await InstallMods(g);
            var wanted = Wanted(g);
            await Task.Run(() => ApplySwitches(g, dir, wanted));   // ticked = on, unticked = off, whatever happened to the folder
            await Task.Run(() => Mods.ApplySettings(g, dir));

            playing = true;
            WinApi.CloseButton(Handle, false);
            UseWaitCursor = false;
            try { Borderless.Configure(dir, Borderless.IsOn(dir)); } catch (Exception e) { Log.Write("dxwrapper config failed: " + e.Message); }
            WindowState = FormWindowState.Minimized;
            try
            {
                try
                {
                    Status("Playing " + g.Name + "...");
                    var started = DateTime.Now;
                    if (g.Key == "gtasa") { Looks.EnsurePs2Timecycle(dir); SaSettings.Prepare(UserFiles.Folder(g), dir); }
                    else ClassicSettings.Prepare(g, UserFiles.Folder(g), dir);
                    BetterAudio.Redirect(exe, false);   // v0.16.4's .local folder: removed (Windows 11 ignores it)
                    BetterAudio.PrepareLogs(dir);
                    Lod.PrepareLog(dir);
                    Borderless.PrepareLog(dir);
                    Plugin.Install(dir);
                    Plugin.PrepareLog(dir);
                    var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                    var proc = Launch.Start(exe, dir, g.Key, settings.CityLife, Ticked(g, SwCrt));
                    bool audioError = false;
                    string lastModules = null;   // what the game had loaded at the end, logged once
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
                    if (lastModules != null) Log.Write("Loaded: " + (lastModules.Length == 0 ? "(no sound libraries or plugins)" : lastModules));
                    BetterAudio.ReportLogs(dir);
                    Lod.ReportLog(dir);
                    Borderless.ReportLog(dir);
                    Plugin.ReportLog(dir);   // also the one line for all in-game changes (addresses in the detail log)
                    // their log files are read: delete them (owner: no log files left anywhere)
                    foreach (var sub in new[] { dir, Path.Combine(dir, "scripts") })
                        try { foreach (var f in Directory.GetFiles(sub, "*.log")) try { File.Delete(f); } catch { } } catch { }
                    SwitchCheck(g, dir, seen);
                    Log.Write(g.Name + " exited with code " + proc.ExitCode + " after " + (int)(DateTime.Now - started).TotalSeconds + " s" + (audioError ? " (audio device error)" : ""));
                    if (audioError) audioFix = true;

                    if (!audioError && proc.ExitCode != 0 && (DateTime.Now - started).TotalSeconds < 90)
                    {
                        var prot = Pe.Protection(exe);
                        if (prot.Contains("SafeDisc") || prot.Contains("SecuROM"))
                            blockedMessage = g.Name + " closed straight away. Its .exe has disk copy protection (" + string.Join(", ", prot) + "), which doesn't run on Windows 10/11.";
                    }
                }
                finally { }
            }
            catch (Exception e)
            {
                Log.Write("Play " + g.Key + " failed: " + e);
                Dialog.Show(this, "Could not start " + g.Name + ":\n\n" + e.Message + "", App.Name, MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            finally
            {
                playing = false;
                WinApi.CloseButton(Handle, true);
                WindowState = FormWindowState.Normal;
                Activate();
                SetBusy(false);
                Status("Ready.");
            }
            if (blockedMessage != null) { Dialog.Show(this, blockedMessage, App.Name, MessageBoxButtons.OK, MessageBoxIcon.Information); blockedMessage = null; }
            if (audioFix) { audioFix = false; ExplainSanAndreasAudio(); }
        }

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

        // No outline round a popup (Windows 11 draws one on rounded windows; DWMWA_BORDER_COLOR = DWMWA_COLOR_NONE)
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
            try { EnableMenuItem(GetSystemMenu(hwnd, false), 0xF060, enabled ? 0u : 1u); } catch { }
        }

        // Stops / restarts a control's painting (WM_SETREDRAW), so bulk changes don't show step by step
        public static void Redraw(IntPtr hwnd, bool on) { try { SendMessage(hwnd, 0x000B, new IntPtr(on ? 1 : 0), IntPtr.Zero); } catch { } }

        // Dark scroll bars on a text box (Windows 10 1809+; ignored elsewhere)
        public static void DarkScrollBars(IntPtr hwnd)
        {
            try { SetWindowTheme(hwnd, "DarkMode_Explorer", null); } catch { }
        }

        public static void DarkTitleBar(IntPtr hwnd)
        {
            Round(hwnd);
            try { int on = 1; if (DwmSetWindowAttribute(hwnd, 20, ref on, 4) != 0) DwmSetWindowAttribute(hwnd, 19, ref on, 4); } catch { }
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

    // Dark replacement for MessageBox, same calls
    internal static class Dialog
    {
        public static DialogResult Show(IWin32Window owner, string text, string caption, MessageBoxButtons buttons, MessageBoxIcon icon, MessageBoxDefaultButton def = MessageBoxDefaultButton.Button1)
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

            using (var f = new Form())
            {
                f.Text = caption; f.FormBorderStyle = FormBorderStyle.FixedDialog; f.MaximizeBox = f.MinimizeBox = false; f.ShowInTaskbar = false;
                f.StartPosition = owner != null ? FormStartPosition.CenterParent : FormStartPosition.CenterScreen;
                f.BackColor = bg; f.ForeColor = fg; f.Font = new Font("Segoe UI", 10F);
                f.AutoScaleDimensions = new SizeF(96F, 96F); f.AutoScaleMode = AutoScaleMode.Dpi;
                f.HandleCreated += (s, e) => WinApi.DarkTitleBar(f.Handle);

                var iconLabel = new Label { Text = glyph.ToString(), Font = new Font(MainForm.IconFont, 22F), ForeColor = tint, Location = new Point(22, 22), Size = new Size(40, 40) };
                var body = new Label { Text = text, Location = new Point(74, 24), MaximumSize = new Size(380, 0), AutoSize = true };
                f.Controls.Add(iconLabel); f.Controls.Add(body);
                int bodyBottom = Math.Max(62, 24 + body.PreferredSize.Height);

                var defs = new List<Tuple<string, DialogResult>>();
                switch (buttons)
                {
                    case MessageBoxButtons.YesNo: defs.Add(Tuple.Create("Yes", DialogResult.Yes)); defs.Add(Tuple.Create("No", DialogResult.No)); break;
                    case MessageBoxButtons.YesNoCancel: defs.Add(Tuple.Create("Yes", DialogResult.Yes)); defs.Add(Tuple.Create("No", DialogResult.No)); defs.Add(Tuple.Create("Cancel", DialogResult.Cancel)); break;
                    case MessageBoxButtons.OKCancel: defs.Add(Tuple.Create("OK", DialogResult.OK)); defs.Add(Tuple.Create("Cancel", DialogResult.Cancel)); break;
                    default: defs.Add(Tuple.Create("OK", DialogResult.OK)); break;
                }

                int width = Math.Max(400, 74 + body.PreferredSize.Width + 28);
                int bw = 96, gap = 8, y = bodyBottom + 24;
                var bar = new Panel { Location = new Point(0, y - 12), Size = new Size(width, 60), BackColor = Color.FromArgb(30, 32, 38) };
                int bx = width - 16 - defs.Count * bw - (defs.Count - 1) * gap;
                int defIndex = def == MessageBoxDefaultButton.Button2 ? 1 : def == MessageBoxDefaultButton.Button3 ? 2 : 0;
                for (int i = 0; i < defs.Count; i++)
                {
                    bool primary = i == 0;
                    Button b = primary ? (Button)new MainForm.IconButton() : new MainForm.GlyphButton();
                    b.Text = defs[i].Item1; b.DialogResult = defs[i].Item2; b.Cursor = Cursors.Hand;
                    b.Location = new Point(bx + i * (bw + gap), 12); b.Size = new Size(bw, 34);
                    b.Font = new Font("Segoe UI Semibold", 10F);
                    bar.Controls.Add(b);
                    if (i == Math.Min(defIndex, defs.Count - 1)) { f.AcceptButton = b; f.Shown += (s, e) => b.Focus(); }
                    if (defs[i].Item2 == DialogResult.Cancel || defs[i].Item2 == DialogResult.No || defs.Count == 1) f.CancelButton = b;
                }
                f.Controls.Add(bar);
                f.ClientSize = new Size(width, y + 48);
                System.Media.SystemSounds.Asterisk.Play();
                return owner != null ? f.ShowDialog(owner) : f.ShowDialog();
            }
        }
    }
}
