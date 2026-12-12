// Classic Trilogy Enhanced - folder picker in the launcher's own dark style.

using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace Cte
{
    internal static class FolderPicker
    {
        [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)]
        private static extern int SetWindowTheme(IntPtr hwnd, string app, string idList);

        private static readonly Color Bg = Color.FromArgb(24, 25, 30);
        private static readonly Color Panel = Color.FromArgb(30, 32, 38);
        private static readonly Color Line = Color.FromArgb(52, 55, 64);
        private static readonly Color Fg = Color.FromArgb(236, 236, 238);
        private static readonly Color Muted = Color.FromArgb(140, 143, 152);
        private static readonly Color Accent = Color.FromArgb(246, 196, 72);
        private const string Dummy = "\u0000";

        // Returns the chosen folder, or null if cancelled
        public static string Pick(IWin32Window owner, string title, string initial, bool allowNew)
        {
            using (var f = new Form())
            {
                f.Text = App.Name; f.FormBorderStyle = FormBorderStyle.FixedDialog; f.MaximizeBox = f.MinimizeBox = false; f.ShowInTaskbar = false;
                f.StartPosition = FormStartPosition.CenterParent;
                f.BackColor = Bg; f.ForeColor = Fg; f.Font = new Font("Segoe UI", 10F);
                f.AutoScaleDimensions = new SizeF(96F, 96F); f.AutoScaleMode = AutoScaleMode.Dpi;
                f.ClientSize = new Size(560, 520);
                f.HandleCreated += (s, e) => WinApi.DarkTitleBar(f.Handle);

                var heading = new Label { Text = title, Font = new Font("Segoe UI Semibold", 12F), Location = new Point(20, 16), AutoSize = true };
                f.Controls.Add(heading);

                var tree = new QuietTree
                {
                    Location = new Point(10, 10), Size = new Size(500, 332), BackColor = Panel, ForeColor = Fg, BorderStyle = BorderStyle.None,
                    LineColor = Line, ShowLines = false, HideSelection = false, FullRowSelect = false, HotTracking = false, ItemHeight = 26, Indent = 18,
                    Font = new Font("Segoe UI", 10F),
                };
                tree.HandleCreated += (s, e) => SetWindowTheme(tree.Handle, "DarkMode_Explorer", null);
                tree.DrawMode = TreeViewDrawMode.OwnerDrawText;
                tree.DrawNode += (s, e) =>
                {
                    if (e.Node.Text == Dummy) return;
                    bool sel = (e.State & TreeNodeStates.Selected) != 0;
                    var r = new Rectangle(e.Bounds.X, e.Bounds.Y, Math.Max(e.Bounds.Width, tree.ClientSize.Width - e.Bounds.X), e.Bounds.Height);
                    using (var b = new SolidBrush(sel ? Color.FromArgb(58, 52, 34) : Panel)) e.Graphics.FillRectangle(b, r);
                    if (sel) using (var a = new SolidBrush(Accent)) e.Graphics.FillRectangle(a, r.X, r.Y + 4, 3, r.Height - 8);
                    TextRenderer.DrawText(e.Graphics, e.Node.Text, tree.Font, new Rectangle(r.X + 8, r.Y, r.Width - 8, r.Height), sel ? Accent : Fg,
                        TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine | TextFormatFlags.EndEllipsis | TextFormatFlags.NoPadding);
                };
                var treeHost = new MainForm.RoundPanel { Location = new Point(20, 52), Size = new Size(520, 352), BackColor = Bg, Fill = Panel, Radius = 10 };
                treeHost.Controls.Add(tree);
                f.Controls.Add(treeHost);

                var pathHost = new MainForm.RoundPanel { Location = new Point(20, 414), Size = new Size(520, 34), BackColor = Bg, Fill = Panel, Radius = 8, Padding = new Padding(12, 8, 12, 5) };
                var pathBox = new TextBox { Dock = DockStyle.Fill, BackColor = Panel, ForeColor = Fg, BorderStyle = BorderStyle.None };
                pathHost.Controls.Add(pathBox);
                f.Controls.Add(pathHost);

                var bar = new System.Windows.Forms.Panel { Location = new Point(0, 460), Size = new Size(560, 60), BackColor = Panel };
                var ok = new MainForm.IconButton { Text = "Select folder", DialogResult = DialogResult.OK, Location = new Point(316, 13), Size = new Size(124, 34), Font = new Font("Segoe UI Semibold", 10F), Cursor = Cursors.Hand };
                var cancel = new MainForm.GlyphButton { Text = "Cancel", DialogResult = DialogResult.Cancel, Location = new Point(448, 13), Size = new Size(96, 34), Font = new Font("Segoe UI Semibold", 10F), Cursor = Cursors.Hand };
                bar.Controls.Add(ok); bar.Controls.Add(cancel);
                f.Controls.Add(bar);
                f.AcceptButton = ok; f.CancelButton = cancel;

                // Quick places, then drives
                var places = new List<Tuple<string, string>>();
                string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
                places.Add(Tuple.Create("Desktop", Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory)));
                places.Add(Tuple.Create("Downloads", Path.Combine(home, "Downloads")));
                places.Add(Tuple.Create("Documents", Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments)));
                foreach (var p in places.Where(p => Directory.Exists(p.Item2))) AddNode(tree.Nodes, p.Item2, p.Item1);
                foreach (var d in DriveInfo.GetDrives().Where(d => d.IsReady && (d.DriveType == DriveType.Fixed || d.DriveType == DriveType.Removable)))
                {
                    string label = d.Name.TrimEnd('\\');
                    try { if (!string.IsNullOrEmpty(d.VolumeLabel)) label = d.VolumeLabel + " (" + label + ")"; } catch { }
                    AddNode(tree.Nodes, d.RootDirectory.FullName, label);
                }

                tree.BeforeExpand += (s, e) => Fill(e.Node);
                tree.AfterSelect += (s, e) => { if (e.Node.Tag is string) pathBox.Text = (string)e.Node.Tag; };
                pathBox.TextChanged += (s, e) => ok.Enabled = IsUsable(pathBox.Text, allowNew);

                pathBox.Text = initial ?? "";
                ok.Enabled = IsUsable(pathBox.Text, allowNew);
                // The box always shows what's selected: the starting folder (or the nearest folder above it that still
                // exists), else the first place in the list
                f.Shown += (s, e) =>
                {
                    string start = initial;
                    while (!string.IsNullOrEmpty(start) && !Directory.Exists(start)) start = Path.GetDirectoryName(start);
                    if (Reveal(tree, start) == null && tree.Nodes.Count > 0) tree.SelectedNode = tree.Nodes[0];
                    pathBox.Text = tree.SelectedNode != null ? (string)tree.SelectedNode.Tag : "";
                };

                if (f.ShowDialog(owner) != DialogResult.OK) return null;
                string chosen = pathBox.Text.Trim().TrimEnd('\\');
                if (chosen.Length == 2 && chosen[1] == ':') chosen += "\\";
                return IsUsable(chosen, allowNew) ? chosen : null;
            }
        }

        private static bool IsUsable(string path, bool allowNew)
        {
            try
            {
                path = (path ?? "").Trim();
                if (path.Length == 0 || !Path.IsPathRooted(path)) return false;
                if (Directory.Exists(path)) return true;
                return allowNew && Directory.Exists(Path.GetPathRoot(path));
            }
            catch { return false; }
        }

        private static TreeNode AddNode(TreeNodeCollection into, string path, string label)
        {
            var n = new TreeNode(label) { Tag = path };
            n.Nodes.Add(new TreeNode(Dummy));
            into.Add(n);
            return n;
        }

        private static void Fill(TreeNode n)
        {
            if (n.Nodes.Count != 1 || n.Nodes[0].Text != Dummy) return;
            n.Nodes.Clear();
            try
            {
                foreach (var d in new DirectoryInfo((string)n.Tag).GetDirectories()
                    .Where(d => (d.Attributes & (FileAttributes.Hidden | FileAttributes.System)) == 0)
                    .OrderBy(d => d.Name, StringComparer.OrdinalIgnoreCase))
                {
                    var child = new TreeNode(d.Name) { Tag = d.FullName };
                    try { if (d.EnumerateDirectories().Any()) child.Nodes.Add(new TreeNode(Dummy)); } catch { }
                    n.Nodes.Add(child);
                }
            }
            catch { }
        }

        // Opens the tree down to a starting folder, from the closest place in the list (Downloads before C:\)
        private static TreeNode Reveal(TreeView tree, string path)
        {
            if (string.IsNullOrEmpty(path) || !Directory.Exists(path)) return null;
            path = path.TrimEnd('\\');
            var node = tree.Nodes.Cast<TreeNode>()
                .Where(n => { string t = ((string)n.Tag).TrimEnd('\\'); return path.Equals(t, StringComparison.OrdinalIgnoreCase) || path.StartsWith(t + "\\", StringComparison.OrdinalIgnoreCase); })
                .OrderByDescending(n => ((string)n.Tag).Length).FirstOrDefault();
            if (node == null) return null;
            string rest = path.Length > ((string)node.Tag).TrimEnd('\\').Length ? path.Substring(((string)node.Tag).TrimEnd('\\').Length) : "";
            foreach (var part in rest.Split(new[] { '\\' }, StringSplitOptions.RemoveEmptyEntries))
            {
                Fill(node);
                node.Expand();
                var next = node.Nodes.Cast<TreeNode>().FirstOrDefault(n => string.Equals(n.Text, part, StringComparison.OrdinalIgnoreCase));
                if (next == null) break;
                node = next;
            }
            tree.SelectedNode = node;
            node.EnsureVisible();
            return node;
        }
    }

    // A press on a folder selects it at once, without Windows' own pressed look (a blue line while the button was held,
    // owner v0.16.45) or dragging; the expand arrow and double-click work as usual
    internal sealed class QuietTree : TreeView
    {
        protected override void WndProc(ref Message m)
        {
            if (m.Msg == 0x0201 /* WM_LBUTTONDOWN */)
            {
                var at = new Point((short)(m.LParam.ToInt64() & 0xFFFF), (short)((m.LParam.ToInt64() >> 16) & 0xFFFF));
                var hit = HitTest(at);
                if (hit.Node != null && hit.Location != TreeViewHitTestLocations.PlusMinus)
                {
                    Focus();
                    SelectedNode = hit.Node;
                    return;
                }
            }
            base.WndProc(ref m);
        }
    }
}
