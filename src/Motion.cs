// Classic Trilogy Enhanced - movement (owner, 2026-12-17: "animations launcher-wide"): small eased steps of a number, all driven by
// one timer, and the base of every pop-up: a sheet over the dimmed launcher that fades in and out and can't be moved.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace Cte
{
    internal static class Motion
    {
        private sealed class Tween { public object Key; public string Name; public double From, To, Ms; public Func<double, double> Ease; public Action<double> Set; public Action Done; public Stopwatch Clock; }
        private static readonly List<Tween> live = new List<Tween>();
        private static readonly Timer timer = new Timer { Interval = 10 };

        [DllImport("winmm.dll")] private static extern uint timeBeginPeriod(uint ms);
        [DllImport("winmm.dll")] private static extern uint timeEndPeriod(uint ms);
        private static bool fine;
        // Windows' timer ticks every 15.6 ms unless asked for finer steps: asked only while something moves (smooth, owner 2026-12-18)
        private static void Fine(bool on) { if (on == fine) return; fine = on; try { if (on) timeBeginPeriod(1); else timeEndPeriod(1); } catch { } }

        static Motion() { timer.Tick += (s, e) => Step(); }

        public static double Out(double t) { return 1 - Math.Pow(1 - t, 3); }
        public static double InOut(double t) { return t < 0.5 ? 4 * t * t * t : 1 - Math.Pow(-2 * t + 2, 3) / 2; }
        public static double Bounce(double t) { const double k = 2.2; double u = t - 1; return 1 + (k + 1) * u * u * u + k * u * u; }   // goes a little past the end and settles

        [DllImport("user32.dll")] private static extern bool SystemParametersInfo(uint action, uint param, out int value, uint ini);
        // Windows' own "Animation effects" switch
        private static bool Wanted { get { int on; try { return !SystemParametersInfo(0x1042 /* SPI_GETCLIENTAREAANIMATION */, 0, out on, 0) || on != 0; } catch { return true; } } }

        // Moves a number from one value to another; a new move of the same thing takes over from the old one
        public static void Run(object key, string name, double from, double to, int ms, Func<double, double> ease, Action<double> set, Action done = null)
        {
            live.RemoveAll(t => t.Key == key && t.Name == name);
            if (from == to || !Wanted) { set(to); if (done != null) done(); return; }
            set(from);
            live.Add(new Tween { Key = key, Name = name, From = from, To = to, Ms = ms, Ease = ease, Set = set, Done = done, Clock = Stopwatch.StartNew() });
            Fine(true);
            timer.Start();
        }

        public static bool Moving(object key, string name) { return live.Any(t => t.Key == key && t.Name == name); }

        private static void Step()
        {
            foreach (var t in live.ToArray())
            {
                var c = t.Key as Control;
                if (c != null && c.IsDisposed) { live.Remove(t); continue; }
                double at = Math.Min(1, t.Clock.Elapsed.TotalMilliseconds / t.Ms);
                t.Set(at >= 1 ? t.To : t.From + (t.To - t.From) * t.Ease(at));
                if (at < 1) continue;
                live.Remove(t);
                if (t.Done != null) t.Done();
            }
            if (live.Count == 0) { timer.Stop(); Fine(false); }
        }

        public static Color Mix(Color a, Color b, double t)
        {
            t = Math.Max(0, Math.Min(1, t));
            return Color.FromArgb((int)(a.R + (b.R - a.R) * t), (int)(a.G + (b.G - a.G) * t), (int)(a.B + (b.B - a.B) * t));
        }
    }

    // How warm a button is: 0 = the pointer is elsewhere, 1 = on it, with a short fade between
    internal sealed class Glow
    {
        private readonly Control c;
        public double Heat { get; private set; }
        public bool Down { get; private set; }
        // A pop-up opens: nothing under it stays lit (owner, 2027-01-01), nor lights up while it's there
        private static readonly List<Glow> all = new List<Glow>();
        public static void Cool() { foreach (var g in all) if (!Sheet.Allows(g.c)) { g.Down = false; if (g.Heat > 0) g.To(0); } }
        public Glow(Control c)
        {
            this.c = c;
            all.Add(this);
            c.Disposed += (s, e) => all.Remove(this);
            c.MouseEnter += (s, e) => { if (Sheet.Allows(c)) To(1); };
            c.MouseLeave += (s, e) => { Down = false; To(0); };
            c.MouseDown += (s, e) => { Down = true; c.Invalidate(); };
            c.MouseUp += (s, e) => { Down = false; c.Invalidate(); };
            c.EnabledChanged += (s, e) => { if (!c.Enabled) { Down = false; To(0); } c.Invalidate(); };
        }
        private void To(double v) { Motion.Run(c, "glow", Heat, v, v > Heat ? 110 : 190, Motion.Out, x => { Heat = x; c.Invalidate(); }); }
    }

    // A pop-up: no title bar, always centred on the launcher (or exactly over it: Full), no taskbar icon of its own; the launcher is
    // dimmed behind it (not its log) and a click there closes it. The launcher's own title bar still moves the launcher, pop-ups with it
    // (owner, 2026-12-18).
    internal class Sheet : Form
    {
        private static readonly List<Sheet> open = new List<Sheet>();
        public static bool AnyOpen { get { return open.Count > 0; } }
        public static bool Allows(Control c) { return open.Count == 0 || c.FindForm() == open[open.Count - 1]; }   // not under a pop-up
        public static Form Main;                 // the launcher
        protected bool Full, OutsideCloses = true;
        private Form dim;
        private bool leaving, left;
        private DialogResult result;
        private const double Shade = 0.55;

        [DllImport("user32.dll")] private static extern bool EnableWindow(IntPtr hwnd, bool on);
        [DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int cx, int cy, uint flags);

        // The launcher hides what a full pop-up covers (owner, 2026-12-18: moving it with a game's settings open, its yellow buttons
        // flickered at the edge): true while one is fully shown
        public static Action<bool> Cover;
        private bool covering;
        private void CoverMain(bool on) { if (on == covering || Cover == null) return; covering = on; Cover(on); }

        // From the launcher, before it moves (WM_WINDOWPOSCHANGING): the pop-ups and their shade move in the same step, not after it
        public static void Shift(int dx, int dy)
        {
            if (dx == 0 && dy == 0) return;
            foreach (var s in open.ToArray())
                foreach (var f in new Form[] { s.dim, s })
                    if (f != null && !f.IsDisposed && f.IsHandleCreated)
                        SetWindowPos(f.Handle, IntPtr.Zero, f.Left + dx, f.Top + dy, 0, 0, 0x0001 | 0x0004 | 0x0010 /* NOSIZE, NOZORDER, NOACTIVATE */);
        }

        protected Sheet()
        {
            FormBorderStyle = FormBorderStyle.None;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.Manual;
            Font = new Font("Segoe UI", 10F);
            AutoScaleDimensions = new SizeF(96F, 96F); AutoScaleMode = AutoScaleMode.Dpi;
            KeyPreview = true;
            DoubleBuffered = true;
        }

        protected override CreateParams CreateParams { get { var cp = base.CreateParams; if (!Full) cp.ClassStyle |= 0x20000 /* DROPSHADOW */; cp.ExStyle |= 0x80 /* TOOLWINDOW: no taskbar icon, not in alt-tab */; return cp; } }
        protected override void OnHandleCreated(EventArgs e) { base.OnHandleCreated(e); if (!Full) WinApi.Round(Handle); WinApi.NoBorder(Handle); }   // Full: square, exactly over the window
        protected override void OnKeyDown(KeyEventArgs e) { if (e.KeyCode == Keys.Escape && !e.Handled) { e.Handled = true; Close(); } base.OnKeyDown(e); }

        // What lies exactly over the launcher leaves the window's own outline alone (owner, 2027-01-01: it was gone at the right and the bottom with a game's
        // settings open, and came back once the window had been moved): no shadow of its own (above), and Windows 11's round corners at the bottom stay
        // free, unless the log is open below it.
        private static void Corners(Form f)
        {
            int r = Environment.OSVersion.Version.Build >= 22000 && Main != null && f.Bottom >= Main.PointToScreen(new Point(0, Main.ClientSize.Height)).Y ? (int)Math.Round(8 * f.DeviceDpi / 96.0) : 0;
            var size = new Size(f.Width, f.Height);
            var key = Tuple.Create(size, r);
            if (key.Equals(f.Tag)) return;
            f.Tag = key;
            var old = f.Region;
            if (r == 0) f.Region = null;
            else using (var p = new System.Drawing.Drawing2D.GraphicsPath())
            {
                p.AddLine(0, 0, size.Width, 0);
                p.AddArc(size.Width - 2 * r, size.Height - 2 * r, 2 * r, 2 * r, 0, 90);
                p.AddArc(0, size.Height - 2 * r, 2 * r, 2 * r, 90, 90);
                p.CloseFigure();
                f.Region = new Region(p);
            }
            if (old != null) old.Dispose();
        }

        public DialogResult Open()
        {
            HintPopup.HideNow();
            Form under = open.Count > 0 ? open[open.Count - 1] : Main != null && !Main.IsDisposed && Main.IsHandleCreated && Main.Visible ? Main : null;
            if (under != null && Main.WindowState == FormWindowState.Minimized) Main.WindowState = FormWindowState.Normal;
            Opacity = 0;
            Action place = () =>
            {
                if (IsDisposed) return;
                // the launcher is minimized: Windows hides only the shade, so the pop-up waits off the screen, at its own size (owner: squashed in alt-tab)
                if (under != null && Main.IsHandleCreated && WinApi.Minimized(Main.Handle)) { Location = new Point(-32000, -32000); return; }
                var area = Place.OfLauncher();
                if (Full && under != null) { Bounds = area; Corners(this); }
                else Location = new Point(area.Left + (area.Width - Width) / 2, area.Top + (area.Height - Height) / 2);
                if (dim != null && !dim.IsDisposed) { dim.Bounds = under == Main ? area : under.Bounds; if (under == Main) Corners(dim); }
            };
            EventHandler follow = (s, e) => place();
            Load += (s, e) => place();
            Shown += (s, e) =>
            {
                if (dim != null) EnableWindow(dim.Handle, true);   // ShowDialog switched it off: it has to see the click that closes
                if (Main != null && !Main.IsDisposed) { EnableWindow(Main.Handle, true); Main.LocationChanged += follow; Main.SizeChanged += follow; }   // its title bar still works
                Motion.Run(this, "fade", 0, 1, 170, Motion.Out, v => Opacity = v, () => { if (Full && under == Main && !leaving) CoverMain(true); });
                // the pointer keeps the hand of the button that was clicked until it's moved (owner, 2027-01-01): an arrow, once something lies over the button
                if (dim != null) Motion.Run(dim, "fade", 0, Shade, 170, Motion.Out, v => { dim.Opacity = v; if (v > 0) Cursor.Current = Cursors.Default; }, () => Cursor.Current = Cursors.Default);
            };
            open.Add(this);
            Glow.Cool();
            try
            {
                if (under == null) return ShowDialog();
                // Full covers all there is to dim, except the open log
                dim = new Form { FormBorderStyle = FormBorderStyle.None, ShowInTaskbar = false, StartPosition = FormStartPosition.Manual, BackColor = Color.Black, Opacity = 0 };
                var shade = under == Main ? Place.OfLauncher() : under.Bounds;
                dim.Bounds = shade;
                if (under != Main) dim.HandleCreated += (s, e) => { WinApi.Round(dim.Handle); WinApi.NoBorder(dim.Handle); };
                dim.MouseDown += (s, e) => { if (OutsideCloses) Close(); else Activate(); };
                dim.Show(under);
                dim.Bounds = shade;
                if (under == Main) Corners(dim);
                return ShowDialog(dim);
            }
            finally
            {
                if (Main != null) { Main.LocationChanged -= follow; Main.SizeChanged -= follow; }
                CoverMain(false);
                open.Remove(this);
                if (dim != null) { dim.Dispose(); dim = null; }
                if (under != null && !under.IsDisposed) under.Activate();
            }
        }

        // Closed for good (the fade included): for what opens the next pop-up
        public new Task Leave()
        {
            var done = new TaskCompletionSource<bool>();
            FormClosed += (s, e) => done.TrySetResult(true);
            Close();
            return done.Task;
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            base.OnFormClosing(e);
            if (e.Cancel || left || e.CloseReason == CloseReason.WindowsShutDown) return;
            e.Cancel = true;   // after the fade
            if (leaving) return;
            leaving = true;
            result = DialogResult == DialogResult.None ? DialogResult.Cancel : DialogResult;
            CoverMain(false);   // back under the pop-up before it fades
            if (dim != null) { var d = dim; Motion.Run(d, "fade", d.Opacity, 0, 120, Motion.Out, v => d.Opacity = v); }
            Motion.Run(this, "fade", Opacity, 0, 120, Motion.Out, v => Opacity = v, () => BeginInvoke((Action)(() => { left = true; DialogResult = result; if (Modal) return; Close(); })));
        }
    }

    internal static class Place
    {
        public static Func<Rectangle> Launcher;   // the launcher without its log, on the screen
        public static Rectangle OfLauncher()
        {
            if (Sheet.Main != null && !Sheet.Main.IsDisposed && Launcher != null) return Launcher();
            return Screen.PrimaryScreen.WorkingArea;
        }
    }

    // Rows that don't fit scroll under a thin bar; everything round them stays in place
    internal sealed class ScrollArea : Panel
    {
        private readonly Panel inner = new Panel();
        private readonly Bar bar;
        private double at, goal;
        public Panel Inner { get { return inner; } }

        public ScrollArea(Color back)
        {
            BackColor = inner.BackColor = back;
            bar = new Bar(this) { BackColor = back };
            Controls.Add(bar);
            Controls.Add(inner);
        }

        private int Most { get { return Math.Max(0, inner.Height - Height); } }
        protected override void OnLayout(LayoutEventArgs e)
        {
            base.OnLayout(e);
            if (bar == null) return;
            int w = Math.Max(6, (int)Math.Round(8 * DeviceDpi / 96.0));
            bar.Bounds = new Rectangle(Width - w - w / 2, 0, w, Height);
            inner.Left = 0; inner.Width = Width - w - w / 2;   // up to the bar
            bar.Visible = Most > 0;
            goal = Math.Min(goal, Most); at = Math.Min(at, Most);
            inner.Top = -(int)Math.Round(at);
        }
        protected override void OnMouseWheel(MouseEventArgs e)
        {
            To(goal - e.Delta * 0.8 * DeviceDpi / 96.0, true);
            var h = e as HandledMouseEventArgs;
            if (h != null) h.Handled = true;
        }
        private void To(double v, bool smooth)
        {
            goal = Math.Max(0, Math.Min(Most, v));
            Action<double> set = x => { at = x; inner.Top = -(int)Math.Round(x); bar.Invalidate(); };
            if (smooth) Motion.Run(this, "scroll", at, goal, 200, Motion.Out, set);
            else { Motion.Run(this, "scroll", goal, goal, 1, Motion.Out, set); }
        }
        // A row reached with Tab comes into view
        public void Show(Control c)
        {
            int top = inner.PointToClient(c.PointToScreen(Point.Empty)).Y;
            if (top < goal) To(top - 8, true); else if (top + c.Height > goal + Height) To(top + c.Height + 8 - Height, true);
        }

        private sealed class Bar : Control
        {
            private readonly ScrollArea a;
            private readonly Glow glow;
            private int grab = -1;
            public Bar(ScrollArea a) { this.a = a; SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true); glow = new Glow(this); }
            private Rectangle Thumb
            {
                get
                {
                    int h = Math.Max(30, Height * Height / Math.Max(Height, a.inner.Height));
                    return new Rectangle(1, (int)((Height - h) * (a.Most == 0 ? 0 : a.at / a.Most)), Width - 3, h - 1);
                }
            }
            protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); var t = Thumb; grab = e.Y >= t.Top && e.Y <= t.Bottom ? e.Y - t.Top : t.Height / 2; Drag(e.Y); }
            protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); if (grab >= 0) Drag(e.Y); }
            protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); grab = -1; }
            private void Drag(int y) { var t = Thumb; a.To((double)(y - grab) / Math.Max(1, Height - t.Height) * a.Most, false); }
            protected override void OnPaint(PaintEventArgs e)
            {
                e.Graphics.Clear(BackColor);
                e.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                var t = Thumb;
                using (var p = MainForm.IconButton.Rounded(t, Math.Max(1, t.Width / 2)))
                using (var b = new SolidBrush(Motion.Mix(Color.FromArgb(62, 65, 76), Color.FromArgb(120, 124, 136), glow.Heat))) e.Graphics.FillPath(b, p);
            }
        }
    }
}
