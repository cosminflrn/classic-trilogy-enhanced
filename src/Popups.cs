// Classic Trilogy Enhanced - small windows: the dark hint next to a menu, and the live log window.

using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace Cte
{
    // A dark, rounded hint beside the open menu, never under it. It doesn't take the focus or close the menu.
    internal sealed class HintPopup : Form
    {
        private static HintPopup current;
        private string text = "";
        private static readonly Font HintFont = new Font("Segoe UI", 9.5F);
        private static readonly Color Back = Color.FromArgb(30, 32, 38);
        private static readonly Color Edge = Color.FromArgb(62, 65, 76);
        private static readonly Color Fore = Color.FromArgb(222, 223, 228);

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

        protected override void OnHandleCreated(EventArgs e) { base.OnHandleCreated(e); WinApi.Round(Handle, true); }

        protected override void OnPaint(PaintEventArgs e)
        {
            e.Graphics.TextRenderingHint = System.Drawing.Text.TextRenderingHint.ClearTypeGridFit;
            using (var pen = new Pen(Edge)) e.Graphics.DrawRectangle(pen, 0, 0, Width - 1, Height - 1);
            var pad = Px(12, 8);
            TextRenderer.DrawText(e.Graphics, text, HintFont, new Rectangle(pad.Width, pad.Height, Width - pad.Width * 2, Height - pad.Height * 2), Fore,
                TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.Left | TextFormatFlags.VerticalCenter);
        }

        private Size Px(int w, int h) { float k = DeviceDpi / 96f; return new Size((int)(w * k), (int)(h * k)); }

        // Next to the item: right of its menu, or left when there's no room
        public static void ShowFor(ToolStripItem item, string message)
        {
            if (string.IsNullOrEmpty(message) || item.Owner == null || !item.Owner.Visible) { HideNow(); return; }
            if (current == null || current.IsDisposed) current = new HintPopup();
            var p = current;
            p.text = message;
            var pad = p.Px(12, 8);
            int maxText = p.Px(320, 0).Width;
            var size = TextRenderer.MeasureText(message, HintFont, new Size(maxText, 1000), TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix);
            var want = new Size(size.Width + pad.Width * 2 + 2, Math.Max(size.Height + pad.Height * 2, item.Height));

            var menu = item.Owner.RectangleToScreen(item.Owner.ClientRectangle);
            var row = item.Owner.RectangleToScreen(item.Bounds);
            var area = Screen.FromRectangle(menu).WorkingArea;
            int gap = p.Px(6, 0).Width;
            int x = menu.Right + gap;
            if (x + want.Width > area.Right) x = menu.Left - gap - want.Width;
            if (x < area.Left) x = Math.Max(area.Left, Math.Min(area.Right - want.Width, row.Left));
            int y = Math.Max(area.Top, Math.Min(area.Bottom - want.Height, row.Top + (row.Height - want.Height) / 2));
            p.Bounds = new Rectangle(x, y, want.Width, want.Height);
            if (!p.Visible) p.Show();
            p.Invalidate();
        }

        public static void HideNow() { if (current != null && !current.IsDisposed && current.Visible) current.Hide(); }
    }

    // The launcher log, live, inside the launcher window (shown under the game cards with "Show log"): dark, coloured by
    // kind of line, selectable and copyable, opens at the bottom. Was a separate window before v0.16.33 (owner: one window).
    internal sealed class LogView : UserControl
    {
        private readonly RichTextBox box;
        private readonly Timer timer, follow;
        private long readTo;
        private readonly string path;
        private Font boldFont;
        private readonly System.Windows.Forms.Panel frame;
        // A copy button at the right end of every "Starting ..." line: copies that line and everything below it
        private readonly List<int> starts = new List<int>();
        private readonly List<MainForm.GlyphButton> copyButtons = new List<MainForm.GlyphButton>();
        private const int CopyGap = 40;   // text wraps this much before the right edge, so the button covers nothing
        private int placedTop = -1, placedWidth = -1, placedLength = -1;

        private static readonly Color Panel = Color.FromArgb(24, 25, 30);
        private static readonly Color Time = Color.FromArgb(110, 114, 126);
        private static readonly Color Plain = Color.FromArgb(214, 215, 220);
        private static readonly Color Good = Color.FromArgb(110, 204, 140);
        private static readonly Color Bad = Color.FromArgb(240, 104, 104);
        private static readonly Color Warn = Color.FromArgb(246, 176, 72);
        private static readonly Color Start = Color.FromArgb(246, 196, 72);
        private static readonly Color Info = Color.FromArgb(120, 170, 240);
        private static readonly Color Addr = Color.FromArgb(190, 150, 240);

        public LogView(string file)
        {
            path = file;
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
                Font = new Font(mono, 9.5F),
                WordWrap = true,
                DetectUrls = false,
                HideSelection = false,
                ScrollBars = RichTextBoxScrollBars.Vertical,
                ShortcutsEnabled = true,
            };
            box.HandleCreated += (s, e) => WinApi.DarkScrollBars(box.Handle);
            box.SizeChanged += (s, e) => { box.RightMargin = Math.Max(100, box.ClientSize.Width - CopyGap); box.Invalidate(); PlaceCopyButtons(); };
            box.VScroll += (s, e) => PlaceCopyButtons();
            box.MouseWheel += (s, e) => { if (IsHandleCreated) BeginInvoke((Action)PlaceCopyButtons); };
            SizeChanged += (s, e) => { frame.Invalidate(); box.Invalidate(); };
            var copyMenu = MainForm.DarkContextMenu();
            copyMenu.Items.Add(new ToolStripMenuItem("Copy", MainForm.MenuGlyph('\uE8C8'), (s, e) => box.Copy()) { ShortcutKeyDisplayString = "Ctrl+C" });
            copyMenu.Items.Add(new ToolStripMenuItem("Select all", MainForm.MenuGlyph('\uE8B3'), (s, e) => box.SelectAll()) { ShortcutKeyDisplayString = "Ctrl+A" });
            copyMenu.Items.Add(new ToolStripMenuItem("Go to the end", MainForm.MenuGlyph('\uE74B'), (s, e) => ScrollToEnd()));
            copyMenu.Opening += (s, e) => copyMenu.Items[0].Enabled = box.SelectionLength > 0;
            box.ContextMenuStrip = copyMenu;
            frame.Controls.Add(box);
            Controls.Add(frame);

            timer = new Timer { Interval = 500 };
            timer.Tick += (s, e) => ReadNew();
            // Dragging the scroll bar's thumb doesn't always report a scroll: follow the view every 50 ms too (cheap when nothing moved)
            follow = new Timer { Interval = 50 };
            follow.Tick += (s, e) => PlaceCopyButtons();
            VisibleChanged += (s, e) =>
            {
                if (Visible) { ReadNew(); ScrollToEnd(); timer.Start(); follow.Start(); }
                else { timer.Stop(); follow.Stop(); }
            };
            Disposed += (s, e) => { timer.Dispose(); follow.Dispose(); };
        }

        // Adds what the launcher wrote since the last look; keeps the view at the bottom if it was there
        private void ReadNew()
        {
            string added;
            try
            {
                if (!File.Exists(path)) return;
                using (var f = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
                {
                    if (f.Length < readTo) { readTo = 0; box.Clear(); starts.Clear(); }
                    if (f.Length == readTo) return;
                    int skip = 0;
                    if (readTo == 0 && f.Length > 256 * 1024) readTo = f.Length - 256 * 1024;   // a long log: its last part
                    f.Seek(readTo, SeekOrigin.Begin);
                    var buf = new byte[f.Length - readTo];
                    int n = f.Read(buf, 0, buf.Length);
                    if (readTo > 0 && box.TextLength == 0) skip = Array.IndexOf(buf, (byte)'\n') + 1;   // start on a whole line
                    int end = Array.LastIndexOf(buf, (byte)'\n', Math.Max(0, n - 1));
                    if (end < 0 || end < skip) return;        // wait for the rest of the line
                    readTo += end + 1;
                    added = Encoding.UTF8.GetString(buf, skip, end + 1 - skip);
                }
            }
            catch { return; }

            bool atEnd = !box.IsHandleCreated || !Visible || IsAtEnd();
            int selStart = box.SelectionStart, selLen = box.SelectionLength;
            if (box.IsHandleCreated) WinApi.Redraw(box.Handle, false);
            box.SuspendLayout();
            foreach (var raw in added.Replace("\r", "").Split('\n'))
                if (raw.Length > 0) AppendLine(raw);
            if (atEnd) ScrollToEnd();
            else { box.SelectionStart = selStart; box.SelectionLength = selLen; }
            box.ResumeLayout();
            if (box.IsHandleCreated) { WinApi.Redraw(box.Handle, true); box.Invalidate(); }
            placedLength = -1;
            PlaceCopyButtons();
        }

        private void PlaceCopyButtons()
        {
            if (!box.IsHandleCreated || IsDisposed) return;
            int top = box.GetCharIndexFromPosition(new Point(0, 0));
            if (top == placedTop && box.ClientSize.Width == placedWidth && box.TextLength == placedLength) return;
            placedTop = top; placedWidth = box.ClientSize.Width; placedLength = box.TextLength;
            int lineH = box.Font.Height, used = 0;
            foreach (int idx in starts)
            {
                if (idx >= box.TextLength) continue;
                var p = box.GetPositionFromCharIndex(idx);
                if (p.Y < 0 || p.Y + lineH > box.ClientSize.Height) continue;
                if (used == copyButtons.Count)
                {
                    var nb = new MainForm.GlyphButton { Text = "\uE8C8", Font = new Font(MainForm.IconFont, 10F), Size = new Size(30, 26), Cursor = Cursors.Hand, TabStop = false };
                    nb.Click += (s, e) => CopyFrom(nb);
                    frame.Controls.Add(nb);
                    copyButtons.Add(nb);
                }
                var b = copyButtons[used++];
                b.Tag = idx;
                b.Location = new Point(box.Left + box.ClientSize.Width - b.Width - 4, box.Top + p.Y + (lineH - b.Height) / 2);
                b.Visible = true;
                b.BringToFront();
            }
            for (int i = used; i < copyButtons.Count; i++) copyButtons[i].Visible = false;
        }

        // Copies the "Starting ..." line and everything below it, as shown (time, message)
        private void CopyFrom(MainForm.GlyphButton b)
        {
            if (!(b.Tag is int)) return;
            int idx = (int)b.Tag;
            string text = box.Text;
            if (idx >= text.Length) return;
            try { Clipboard.SetText(text.Substring(idx).TrimEnd('\n').Replace("\n", "\r\n")); }
            catch { return; }
            b.Text = "\uE73E";   // a tick for a moment
            var t = new Timer { Interval = 1200 };
            t.Tick += (s, e) => { t.Stop(); t.Dispose(); if (!b.IsDisposed) b.Text = "\uE8C8"; };
            t.Start();
        }

        private static readonly Regex Stamp = new Regex(@"^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})\s+(.*)$");
        private static readonly Regex Hex = new Regex(@"0x[0-9A-Fa-f]+");

        private void AppendLine(string line)
        {
            var m = Stamp.Match(line);
            string time = m.Success ? m.Groups[1].Value.Substring(11) : null;   // today's lines show the time only
            string msg = m.Success ? m.Groups[2].Value : line;
            bool starting = msg.StartsWith("Starting ", StringComparison.Ordinal);
            if (starting && box.TextLength > 0) Add("\n", Plain, false);
            if (starting) starts.Add(box.TextLength);
            if (time != null) Add((m.Groups[1].Value.Substring(0, 10) == DateTime.Now.ToString("yyyy-MM-dd") ? time : m.Groups[1].Value) + "  ", Time, false);

            Color c = KindOf(msg);
            // addresses stand out inside the line
            int at = 0;
            foreach (Match h in Hex.Matches(msg))
            {
                if (h.Index > at) Add(msg.Substring(at, h.Index - at), c, starting);
                Add(h.Value, Addr, starting);
                at = h.Index + h.Length;
            }
            Add(msg.Substring(at) + "\n", c, starting);
        }

        private static Color KindOf(string msg)
        {
            string l = msg.ToLowerInvariant();
            if (l.StartsWith("starting ")) return Start;
            if (l.Contains("fail") || l.Contains("error") || l.Contains("couldn't") || l.Contains("crash") || l.Contains("exception")) return Bad;
            if (l.Contains("not changed") || l.Contains("skipped") || l.Contains("warning") || l.Contains("doesn't") || l.Contains("different")) return Warn;
            if (l.StartsWith("switch check: all") || l.Contains(": applied") || l.Contains(" installed") || l.Contains(" on for ") || l.StartsWith("set ")) return Good;
            if (l.Contains(" exited ") || l.Contains(" off for ") || l.StartsWith("audio:")) return Info;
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
        }
    }
}
