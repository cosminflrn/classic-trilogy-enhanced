// Classic Trilogy Enhanced - small windows: the dark hint by a button, and the live log window.

using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace Cte
{
    // A dark, rounded hint. It doesn't take the focus or close the menu.
    internal sealed class HintPopup : Form
    {
        private static HintPopup current;
        private static Control owner;
        private string text = "", mod = "";   // mod: the grey line under it
        private static readonly Font HintFont = new Font("Segoe UI", 9.5F);
        private static readonly Color Back = Color.FromArgb(42, 45, 54);   // lighter than the cards: it has no shadow to stand out with
        private static readonly Color Fore = Color.FromArgb(222, 223, 228), Grey = Color.FromArgb(146, 149, 160);
        public const char ModMark = '\f';   // what stands after it is the mod's name

        private HintPopup()
        {
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.Manual;
            BackColor = Back;
            DoubleBuffered = true;
            AutoScaleMode = AutoScaleMode.None;
        }

        protected override bool ShowWithoutActivation { get { return true; } }

        protected override CreateParams CreateParams
        {
            get
            {
                var cp = base.CreateParams;
                cp.ExStyle |= 0x08000000 /* NOACTIVATE */ | 0x00000080 /* TOOLWINDOW */ | 0x00000008 /* TOPMOST */ | 0x20 /* TRANSPARENT: clicks go through */;
                return cp;
            }
        }

        protected override void OnHandleCreated(EventArgs e) { base.OnHandleCreated(e); WinApi.Square(Handle); WinApi.NoBorder(Handle); }   // Windows gives a rounded window a shadow (owner, 2027-01-01: none), so the corners are cut below

        // painted dark here too: with the click-through style Windows could leave the default light grey (owner saw grey)
        protected override void OnPaintBackground(PaintEventArgs e) { using (var b = new SolidBrush(Back)) e.Graphics.FillRectangle(b, ClientRectangle); }

        protected override void OnPaint(PaintEventArgs e)
        {
            e.Graphics.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
            var pad = Px(12, 8);
            var f = TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.HorizontalCenter;
            int w = Width - pad.Width * 2, h = text.Length == 0 ? 0 : TextRenderer.MeasureText(text, HintFont, new Size(w, 1000), f).Height;
            TextRenderer.DrawText(e.Graphics, text, HintFont, new Rectangle(pad.Width, pad.Height, w, h), Fore, f);
            if (mod.Length > 0) TextRenderer.DrawText(e.Graphics, mod, HintFont, new Rectangle(pad.Width, pad.Height + h, w, Height - pad.Height * 2 - h), Grey, f);
        }

        private Size Px(int w, int h) { float k = DeviceDpi / 96f; return new Size((int)(w * k), (int)(h * k)); }

        // Same hint for a button: above it (below when there's no room), centred, inside the screen
        // part: by which part of it (null: all of it)
        public static void Attach(Control c, Func<string> text, Func<Rectangle> part = null)
        {
            c.MouseEnter += (s, e) => ShowNear(c, text(), part == null ? (Rectangle?)null : part());
            c.MouseLeave += (s, e) => { if (owner == c || owner == null) HideNow(); };   // a late "left" from the last one doesn't hide the next one's
            c.MouseDown += (s, e) => HideNow();
        }

        public static void ShowNear(Control c, string message, Rectangle? part = null)
        {
            if (string.IsNullOrEmpty(message) || !c.Visible || !Sheet.Allows(c)) { HideNow(); return; }
            owner = c;
            Show(c.RectangleToScreen(part ?? c.ClientRectangle), message, false);
        }

        // Under a part of the screen (the title bar's X)
        public static void ShowUnder(Rectangle at, string message) { owner = null; Show(at, message, true); }

        private static void Show(Rectangle at, string message, bool under)
        {
            if (current == null || current.IsDisposed) current = new HintPopup();
            var p = current;
            int cut = message.IndexOf(ModMark);
            p.text = cut < 0 ? message : message.Substring(0, cut); p.mod = cut < 0 ? "" : message.Substring(cut + 1);
            var pad = p.Px(12, 8);
            Func<string, Size> need = t => t.Length == 0 ? Size.Empty : TextRenderer.MeasureText(t, HintFont, new Size(p.Px(320, 0).Width, 1000), TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix);
            Size a = need(p.text), b = need(p.mod), size = new Size(Math.Max(a.Width, b.Width), a.Height + b.Height);
            var want = new Size(size.Width + pad.Width * 2 + 2, size.Height + pad.Height * 2);
            var area = Screen.FromRectangle(at).WorkingArea;
            int gap = (int)Math.Round(10 * p.DeviceDpi / 96f);   // the same everywhere, from the edge of what's lit (owner, 2027-01-01): over the launcher's lower buttons the hint ends level with the line above them
            int x = Math.Max(area.Left, Math.Min(area.Right - want.Width, at.Left + (at.Width - want.Width) / 2));
            int y = at.Top - gap - want.Height;
            if (under || y < area.Top) y = at.Bottom + gap;
            if (p.Size != want || p.Region == null)
            {
                var old = p.Region; int r = p.Px(5, 0).Width;
                using (var path = MainForm.IconButton.Rounded(new Rectangle(0, 0, want.Width, want.Height), r)) p.Region = new Region(path);
                if (old != null) old.Dispose();
            }
            p.Bounds = new Rectangle(x, y, want.Width, want.Height);
            if (!p.Visible) { p.Opacity = 0; p.Show(); p.Bounds = new Rectangle(x, y, want.Width, want.Height); /* the first time Windows makes it wider */ Motion.Run(p, "fade", 0, 1, 140, Motion.Out, v => p.Opacity = v); }
            p.Invalidate();
        }

        public static void HideNow() { owner = null; if (current != null && !current.IsDisposed && current.Visible) current.Hide(); }
    }

    // The launcher log, live, inside the launcher window (shown under the game cards with the log button): dark, coloured
    // by kind of line, selectable and copyable, opens at the bottom. A fixed button column on the right (never over the
    // text, so nothing moves while scrolling): previous / next game start, copy this game's log, go to the end.
    internal sealed class LogView : UserControl
    {
        private readonly RichTextBox box;
        private readonly Timer timer;
        private int readTo;   // lines of the in-memory log already shown
        private Font boldFont;
        private readonly System.Windows.Forms.Panel frame, side;
        public bool Clickable { get { return side.Enabled; } set { side.Enabled = value; } }   // its buttons
        private readonly MainForm.GlyphButton copyButton;

        private static readonly Color Panel = Color.FromArgb(24, 25, 30);
        private static readonly Color Time = Color.FromArgb(110, 114, 126);
        private static readonly Color Plain = Color.FromArgb(214, 215, 220);
        private static readonly Color Good = Color.FromArgb(110, 204, 140);
        private static readonly Color Bad = Color.FromArgb(240, 104, 104);
        private static readonly Color Warn = Color.FromArgb(246, 176, 72);
        private static readonly Color Start = Color.FromArgb(246, 196, 72);
        private static readonly Color Info = Color.FromArgb(120, 170, 240);
        private static readonly Color Addr = Color.FromArgb(190, 150, 240);

        public LogView()
        {
            BackColor = Panel;
            ForeColor = Plain;
            Font = new Font("Segoe UI", 10F);

            string mono = Array.Exists(System.Drawing.FontFamily.Families, f => f.Name == "Cascadia Mono") ? "Cascadia Mono" : "Consolas";
            frame = new System.Windows.Forms.Panel { Dock = DockStyle.Fill, Padding = new Padding(14, 10, 6, 10), BackColor = Panel };
            box = new RichTextBox
            {
                Dock = DockStyle.Fill,
                ReadOnly = true,
                BorderStyle = BorderStyle.None,
                BackColor = Panel,
                ForeColor = Plain,
                Font = new Font(mono, 10.5F),
                WordWrap = true,
                DetectUrls = false,
                HideSelection = false,
                ScrollBars = RichTextBoxScrollBars.Vertical,
                ShortcutsEnabled = true,
            };
            box.HandleCreated += (s, e) => WinApi.DarkScrollBars(box.Handle);
            var copyMenu = MainForm.DarkContextMenu();
            copyMenu.Items.Add(new ToolStripMenuItem("Copy", MainForm.MenuGlyph('\uE8C8'), (s, e) => box.Copy()) { ShortcutKeyDisplayString = "Ctrl+C" });
            copyMenu.Items.Add(new ToolStripMenuItem("Select all", MainForm.MenuGlyph('\uE8B3'), (s, e) => box.SelectAll()) { ShortcutKeyDisplayString = "Ctrl+A" });
            copyMenu.Opening += (s, e) => copyMenu.Items[0].Enabled = box.SelectionLength > 0;
            box.ContextMenuStrip = copyMenu;

            side = new System.Windows.Forms.Panel { Dock = DockStyle.Right, Width = 44, BackColor = Panel };
            MainForm.GlyphButton Side(char glyph, int y, string hint, Action click)
            {
                var b = new MainForm.GlyphButton { Text = glyph.ToString(), Font = new Font(MainForm.IconFont, 10F), Size = new Size(36, 30), Location = new Point(8, y), Cursor = Cursors.Hand, TabStop = false };
                b.Click += (s, e) => click();
                HintPopup.Attach(b, () => hint);
                side.Controls.Add(b);
                return b;
            }
            // the log is short (only what's needed): the copy button copies all of it (owner, 2026-12-12)
            copyButton = Side('\uE8C8', 0, "Copy the log", CopyAll);
            Side('\uE74B', 36, "Go to the end", ScrollToEnd);
            frame.Controls.Add(box);
            frame.Controls.Add(side);
            Controls.Add(frame);

            timer = new Timer { Interval = 500 };
            timer.Tick += (s, e) => ReadNew();
            VisibleChanged += (s, e) =>
            {
                if (Visible) { ReadNew(); ScrollToEnd(); timer.Start(); if (IsHandleCreated) BeginInvoke((Action)ScrollToEnd); }   // again once it has its final size
                else timer.Stop();
            };
            Disposed += (s, e) => timer.Dispose();
        }

        private void CopyAll()
        {
            string text = box.Text.Trim('\n');
            if (text.Length == 0) return;
            try { Clipboard.SetText(text.Replace("\n", "\r\n")); }
            catch { return; }
            copyButton.Text = "\uE73E";   // a tick for a moment
            var t = new Timer { Interval = 1200 };
            t.Tick += (s, e) => { t.Stop(); t.Dispose(); if (!copyButton.IsDisposed) copyButton.Text = "\uE8C8"; };
            t.Start();
        }

        // Adds what the launcher wrote since the last look; keeps the view at the bottom if it was there
        private void ReadNew()
        {
            var added = Log.Since(ref readTo);
            if (added.Count == 0) return;
            bool atEnd = !box.IsHandleCreated || !Visible || IsAtEnd();
            int selStart = box.SelectionStart, selLen = box.SelectionLength;
            if (box.IsHandleCreated) WinApi.Redraw(box.Handle, false);
            box.SuspendLayout();
            foreach (var raw in added) AppendLine(raw);
            if (atEnd) ScrollToEnd();
            else { box.SelectionStart = selStart; box.SelectionLength = selLen; }
            box.ResumeLayout();
            if (box.IsHandleCreated) { WinApi.Redraw(box.Handle, true); box.Invalidate(); }
        }

        private static readonly Regex Stamp = new Regex(@"^(\d{2}:\d{2}:\d{2})\s+(.*)$");
        private static readonly Regex Hex = new Regex(@"\b0x[0-9A-Fa-f]+\b");   // not the "0x1440" inside "3440x1440"

        private void AppendLine(string line)
        {
            var m = Stamp.Match(line);
            string time = m.Success ? m.Groups[1].Value : null;
            string msg = m.Success ? m.Groups[2].Value : line;
            bool starting = msg.StartsWith("Starting ", StringComparison.Ordinal);
            // a line ends where the next begins: no empty line left under the last one
            if (box.TextLength > 0) Add(starting ? "\n\n" : "\n", Plain, false);

            if (time != null) Add(time + "  ", Time, false);

            Color c = KindOf(msg);
            // addresses stand out inside the line
            int at = 0;
            foreach (Match h in Hex.Matches(msg))
            {
                if (h.Index > at) Add(msg.Substring(at, h.Index - at), c, starting);
                Add(h.Value, Addr, starting);
                at = h.Index + h.Length;
            }
            Add(msg.Substring(at), c, starting);
        }

        private static Color KindOf(string msg)
        {
            string l = msg.ToLowerInvariant();
            if (l.StartsWith("starting ") || Regex.IsMatch(l, @"^v\d+\.\d+")) return Start;
            if (l.StartsWith("problem:") || l.Contains("fail") || l.Contains("error") || l.Contains("couldn't") || l.Contains("crash") || l.Contains("exception")) return Bad;
            if (l.Contains("not changed") || l.Contains("not applied") || l.Contains("skipped") || l.Contains("warning") || l.Contains("doesn't") || l.Contains("different")) return Warn;
            if (l.Contains("\u00B7 all ok") || l.StartsWith("switches ok") || l.Contains(": applied") || l.Contains(" installed") || l.Contains(" on for ") || l.StartsWith("set ")) return Good;
            if (l.Contains(" closed after ") || l.Contains(" exited ") || l.Contains(" off for ") || l.StartsWith("audio:")) return Info;
            return Plain;
        }

        private void Add(string s, Color c, bool bold)
        {
            box.SelectionStart = box.TextLength;
            box.SelectionLength = 0;
            box.SelectionColor = c;
            if (bold && boldFont == null) boldFont = new Font(box.Font, FontStyle.Bold);
            box.SelectionFont = bold ? boldFont : box.Font;
            box.AppendText(s);
        }

        private bool IsAtEnd()
        {
            if (box.TextLength == 0) return true;
            var last = box.GetPositionFromCharIndex(box.TextLength - 1);
            return last.Y <= box.ClientSize.Height + box.Font.Height * 2;
        }

        private void ScrollToEnd()
        {
            box.SelectionStart = box.TextLength;
            box.SelectionLength = 0;
            box.ScrollToCaret();
            // ScrollToCaret can stop a line short at some heights: the scroll bar's own "bottom" doesn't (owner, 2026-12-17)
            if (box.IsHandleCreated) WinApi.Send(box.Handle, 0x0115 /* WM_VSCROLL */, (IntPtr)7 /* SB_BOTTOM */, IntPtr.Zero);
        }
    }
}
