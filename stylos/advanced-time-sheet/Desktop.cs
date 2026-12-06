using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private readonly ToolStripButton completion = new ToolStripButton("完成状态");
        private readonly AquaButton pencil = new AquaButton("", 48), loopMode = new AquaButton("∞", 48);
        private bool looping, lastAnimation, layingOut;
        private readonly SheetScroll keysScroll = new SheetScroll(), animationScroll = new SheetScroll();
        private readonly SheetScroll frameScroll = new SheetScroll(true);
        private readonly TableLayoutPanel timelineSurface = new TableLayoutPanel();
        private bool syncingFrames;
        private int wheelRemainder;
        private readonly TableLayoutPanel bankBars = new TableLayoutPanel();
        private readonly ToolTip toolTips = new ToolTip();
        private FlowLayoutPanel navigationBar;

        [DllImport("user32.dll")] private static extern bool ReleaseCapture();
        [DllImport("user32.dll")] private static extern IntPtr SendMessage(IntPtr hwnd, int msg, IntPtr w, IntPtr l);

        internal static void PaintMetal(object sender, PaintEventArgs e)
        {
            var surface = (Control)sender;
            var bounds = surface.ClientRectangle;
            if (bounds.Width <= 0 || bounds.Height <= 0) return;
            // Local buffers paint only their own pixels. Match the parent material
            // by position without asking WinForms to paint the parent into a child.
            int offset = 0;
            Control root = surface;
            while (root.Parent != null && (root.Tag as string) != "metal")
            {
                offset += root.Top;
                root = root.Parent;
            }
            if ((root.Tag as string) != "metal")
            {
                using (var fill = new SolidBrush(surface.BackColor.A == 255 ? surface.BackColor : Pale))
                    e.Graphics.FillRectangle(fill, bounds);
                return;
            }
            var ramp = new Rectangle(0, -offset, Math.Max(1,bounds.Width), Math.Max(1,root.ClientSize.Height));
            using (var fill = new LinearGradientBrush(ramp, Color.FromArgb(246,249,252),
                Color.FromArgb(214,223,231),90f))
            {
                fill.InterpolationColors = new ColorBlend {
                    Positions = new[] { 0f, .43f, 1f },
                    Colors = new[] { Color.FromArgb(250,252,254), Color.FromArgb(232,238,244), Color.FromArgb(214,223,231) }
                };
                e.Graphics.FillRectangle(fill,bounds);
            }
        }

        private Control CreateCaption()
        {
            var strip = new Panel { Dock = DockStyle.Top, Height = 26, BackColor = Color.FromArgb(212, 220, 228) };
            strip.Tag = "metal";
            strip.Paint += PaintMetal;
            var title = new MetalLabel { BackColor = Pale, Dock = DockStyle.Fill, Text = Text, TextAlign = ContentAlignment.MiddleCenter };
            strip.Controls.Add(title);
            title.MouseDown += (_, e) => {
                if (e.Button == MouseButtons.Left && e.Clicks == 1) {
                    ReleaseCapture(); SendMessage(Handle, 0xa1, (IntPtr)2, IntPtr.Zero);
                }
            };
            title.DoubleClick += delegate { ToggleMaximize(); };
            Color[] rims = { Color.FromArgb(201,58,43), Color.FromArgb(207,147,37), Color.FromArgb(67,161,47) };
            Color[] lights = { Color.FromArgb(255,138,128), Color.FromArgb(255,224,130), Color.FromArgb(185,246,165) };
            Color[] tints = { Color.FromArgb(236,76,60), Color.FromArgb(245,183,49), Color.FromArgb(86,201,63) };
            string[] labels = { "关闭", "最小化", "最大化或还原" };
            for (int i = 0; i < 3; i++)
            {
                int index = i;
                var b = new MetalCaptionButton(rims[i],lights[i],tints[i]) {
                    Location = new Point(8 + i * 23, 3), Size = new Size(21, 20), AccessibleName = labels[i]
                };
                b.Click += delegate {
                    if (index == 0) Close();
                    else if (index == 1) WindowState = FormWindowState.Minimized;
                    else ToggleMaximize();
                };
                toolTips.SetToolTip(b, labels[i]); strip.Controls.Add(b); b.BringToFront();
            }
            FormClosed += delegate { toolTips.Dispose(); };
            return strip;
        }

        private void ToggleMaximize()
        {
            WindowState = WindowState == FormWindowState.Maximized ? FormWindowState.Normal : FormWindowState.Maximized;
        }

        private static readonly Dictionary<string, Bitmap> icons = new Dictionary<string, Bitmap>();

        private static Bitmap IconImage(string name)
        {
            Bitmap icon;
            if (icons.TryGetValue(name,out icon)) return icon;
            using (var stream = typeof(Editor).Assembly.GetManifestResourceStream("Lucide." + name + ".png"))
            using (var image = Image.FromStream(stream))
                icons.Add(name, icon = new Bitmap(image));
            return icon;
        }

        private static void SetIcon(ToolStripItem item, string icon)
        {
            item.AccessibleName = item.ToolTipText = item.Text;
            item.Image = IconImage(icon);
            item.DisplayStyle = ToolStripItemDisplayStyle.Image;
            item.AutoSize = false; item.Size = new Size(34,25);
        }

        private Control CreateSidebar()
        {
            navigationBar = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.TopDown,
                WrapContents = false, AutoSize = true, Margin = Padding.Empty, BackColor = Color.FromArgb(237,242,246) };
            var rail = new ToolStrip { LayoutStyle = ToolStripLayoutStyle.VerticalStackWithOverflow,
                GripStyle = ToolStripGripStyle.Hidden, Renderer = new AquaMenu(), AutoSize = true, BackColor = navigationBar.BackColor, Tag = "navigation", ImageScalingSize = new Size(16,16) };
            var collapse = new ToolStripButton { AccessibleName = "切换侧栏", Image = IconImage("panel-left"),
                DisplayStyle = ToolStripItemDisplayStyle.Image, ToolTipText = "收起侧栏" };
            bool compact = false;
            rail.Items.Add(collapse);
            drawingTab.Text = "清单";
            var pages = new[] {timelineTab, drawingTab, summaryToggle};
            string[] pageIcons = { "film", "list", "chart-no-axes-column" };
            for (int i = 0; i < pages.Length; i++) {
                var tab = pages[i]; tab.Image = IconImage(pageIcons[i]); tab.ToolTipText = tab.Text;
                tab.DisplayStyle = ToolStripItemDisplayStyle.ImageAndText;
                tab.AutoSize = false; tab.Size = new Size(112,31);
                tab.TextImageRelation = TextImageRelation.ImageBeforeText;
                tab.TextAlign = ContentAlignment.MiddleLeft;
                tab.BackColor = tab.Checked ? Color.FromArgb(220,231,239) : navigationBar.BackColor;
                tab.CheckedChanged += delegate {
                    tab.BackColor = tab.Checked ? Color.FromArgb(220,231,239) : navigationBar.BackColor;
                };
                tab.Padding = new Padding(8,0,6,0);
                rail.Items.Add(tab);
            }
            collapse.Click += delegate {
                compact = !compact;
                collapse.Checked = compact; collapse.ToolTipText = compact ? "展开侧栏" : "收起侧栏";
                foreach(var tab in pages) { tab.Width = compact ? 34 : 112;
                    tab.DisplayStyle = compact ? ToolStripItemDisplayStyle.Image : ToolStripItemDisplayStyle.ImageAndText; }
                navigationBar.PerformLayout();
            };
            navigationBar.Controls.Add(rail);
            return navigationBar;
        }

        private void ShowPage(bool drawing, bool summary)
        {
            SwitchDrawingView(drawing, !summary);
            summaryToggle.Checked = summary;
            assignments.Enabled = !summary;
            drawingTab.Checked = drawing && !summary;
            drawingPage.Visible = drawing && !summary;
            RefreshDrawingSummary();
            UpdateLocation();
            UpdateCompletion();
        }

        private void UpdateCompletion()
        {
            if (grid.ColumnCount != Current.Layers.Count * 2 || drawingSummary == null || layingOut) return;
            var ids = SelectedDrawings();
            bool any = false, all = true;
            foreach (var layer in Current.Layers)
                foreach (var id in ids) {
                    Drawing d;
                    if (layer.Drawings.TryGetValue(id, out d)) { any |= d.Complete; all &= d.Complete; }
                }
            completion.Enabled = ids.Count != 0 && !summaryToggle.Checked;
            completion.CheckState = ids.Count == 0 || !any ? CheckState.Unchecked :
                all ? CheckState.Checked : CheckState.Indeterminate;
            completion.ToolTipText = all && any ? "取消完成" : "标记完成";
        }

        private Control CreateTimelineSurface()
        {
            timelineSurface.Dock = DockStyle.Fill;
            timelineSurface.Margin = Padding.Empty;
            timelineSurface.BackColor = Color.FromArgb(234,240,245);
            timelineSurface.ColumnCount = 2; timelineSurface.RowCount = 2;
            timelineSurface.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,100));
            timelineSurface.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute,16));
            timelineSurface.RowStyles.Add(new RowStyle(SizeType.Percent,100));
            timelineSurface.RowStyles.Add(new RowStyle(SizeType.Absolute,17));
            timelineSurface.Controls.Add(grid,0,0);
            grid.Dock = DockStyle.Fill;
            frameScroll.AccessibleName = "摄影表帧";
            frameScroll.Margin = Padding.Empty;
            frameScroll.Dock = DockStyle.Fill;
            timelineSurface.Controls.Add(frameScroll,1,0);
            timelineSurface.Controls.Add(CreateBankScrolls(),0,1);
            return timelineSurface;
        }

        private void ConfigureFrameScroll()
        {
            frameScroll.ValueChanged += delegate {
                if (!syncingFrames && grid.RowCount > 0)
                    grid.FirstDisplayedScrollingRowIndex = frameScroll.Value;
            };
            grid.Scroll += delegate { UpdateFrameScroll(); };
            grid.SizeChanged += delegate { UpdateFrameScroll(); };
            grid.CurrentCellChanged += delegate { UpdateFrameScroll(); };
            grid.WheelInput += (_, e) => {
                wheelRemainder += e.Delta;
                int ticks = wheelRemainder / 120;
                wheelRemainder %= 120;
                int lines = SystemInformation.MouseWheelScrollLines;
                frameScroll.Value -= ticks * (lines < 0 ? frameScroll.LargeChange : lines);
            };
        }

        private void UpdateFrameScroll()
        {
            if (syncingFrames || grid.RowCount == 0 || grid.RowTemplate.Height <= 0) return;
            syncingFrames = true;
            try
            {
                int page = Math.Max(1, (grid.ClientSize.Height - grid.ColumnHeadersHeight) / grid.RowTemplate.Height);
                frameScroll.SetRange(grid.RowCount,page);
                frameScroll.Value = Math.Max(0,grid.FirstDisplayedScrollingRowIndex);
            }
            finally { syncingFrames = false; }
        }

        private Control CreateBankScrolls()
        {
            bankBars.Dock = DockStyle.Fill;
            bankBars.BackColor = Color.FromArgb(234,240,245);
            bankBars.Margin = Padding.Empty; bankBars.ColumnCount = 2; bankBars.RowCount = 1;
            bankBars.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,50));
            bankBars.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,50));
            foreach (var bar in new[] {keysScroll, animationScroll}) {
                bar.AccessibleName = bar == keysScroll ? "原画图层" : "动画图层";
                bar.Dock = DockStyle.Fill; bar.Margin = Padding.Empty; bankBars.Controls.Add(bar);
                bar.ValueChanged += delegate { LayoutBanks(); };
            }
            return bankBars;
        }

        private void LayoutBanks()
        {
            int n = Current.Layers.Count;
            if (layingOut || n == 0 || grid.ColumnCount != 2*n || grid.ClientSize.Width < 100) return;
            layingOut = true;
            try {
                int width = Math.Max(2, grid.ClientSize.Width - grid.RowHeadersWidth);
                int count = Math.Min(n, Math.Max(1, width / 2 / 63));
                bankBars.Padding = new Padding(grid.RowHeadersWidth,0,0,0);
                foreach (var bar in new[] {keysScroll, animationScroll}) {
                    bar.SetRange(n,count);
                    int offset = bar == keysScroll ? 0 : n;
                    for (int i = bar.Value; i < bar.Value + count; i++) {
                        var col = grid.Columns[offset+i]; col.Visible = true;
                        col.Width = width/(2*count) + (i == bar.Value + count - 1 ? width/2 % count : 0);
                    }
                    var cell = grid.CurrentCell;
                    if (cell != null && cell.ColumnIndex / n == offset/n &&
                        (cell.ColumnIndex-offset < bar.Value || cell.ColumnIndex-offset >= bar.Value+count))
                        grid.CurrentCell = grid[offset+bar.Value, cell.RowIndex];
                    for(int i=0;i<n;i++) if(i<bar.Value || i>=bar.Value+count) grid.Columns[offset+i].Visible=false;
                }
            } finally { layingOut=false; }
            grid.Invalidate();
        }

        private void PaintGroupHeader(DataGridViewCellPaintingEventArgs e)
        {
            var bounds = e.CellBounds;
            int column = e.ColumnIndex;
            int n = Current.Layers.Count;
            var bar = column < n ? keysScroll : animationScroll;
            int start = bar.Value + (column < n ? 0 : n);
            int end = Math.Min(grid.ColumnCount-1, start + bar.LargeChange-1);
            if (start >= grid.ColumnCount || column < start || column > end) return;
            var first = grid.GetCellDisplayRectangle(start,-1,false);
            var last = grid.GetCellDisplayRectangle(end,-1,false);
            var group = new Rectangle(first.Left,bounds.Top,last.Right-first.Left,bounds.Height/2);
            var lower = new Rectangle(bounds.Left,group.Bottom,bounds.Width,bounds.Height-group.Height);
            var state = e.Graphics.Save();
            e.Graphics.SetClip(bounds, CombineMode.Intersect);
            using (var bg = new LinearGradientBrush(bounds, Color.FromArgb(249,250,251), Pale,90f))
                e.Graphics.FillRectangle(bg,bounds);
            using (var format = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
            using (var ink = new SolidBrush(Ink)) {
                e.Graphics.DrawString(column < n ? "原画" : "动画",Font,ink,group,format);
                e.Graphics.DrawString(Current.Layers[LayerIndex(column)].Name,Font,ink,lower,format);
            }
            e.Graphics.DrawLine(Pens.Silver,bounds.Left,group.Bottom,bounds.Right,group.Bottom);
            e.Graphics.DrawLine(Pens.Silver,bounds.Left,bounds.Bottom-1,bounds.Right,bounds.Bottom-1);
            e.Graphics.DrawLine(Pens.Silver,bounds.Right-1,column == end ? bounds.Top : group.Bottom,bounds.Right-1,bounds.Bottom);
            e.Graphics.Restore(state);
            e.Handled=true;
        }

        private void GoToCell(int column, int frame)
        {
            var bar = IsDouga(column) ? animationScroll : keysScroll;
            if (!grid.Columns[column].Visible)
                bar.Value = Math.Min(LayerIndex(column), bar.Last);
            grid.CurrentCell = grid[column, frame];
        }

        private void SetLoop(bool value)
        {
            looping = value;
            UpdateFillAnchor();
            (value ? fillLoops : fillCount).Focus();
        }

        private void UpdateModes(bool animation)
        {
            pencil.Enabled = !animation; pencil.primary = !looping; loopMode.primary = looping;
            pencil.Invalidate(); loopMode.Invalidate();
            keyFillStrip.Visible = !looping; animationFillStrip.Visible = looping;
            UpdateRepeatControls();
        }

        private bool SelectedSpan(out int first, out int last)
        {
            first = int.MaxValue; last = -1;
            if (!looping || grid.CurrentCell == null || grid.SelectedColumns.Count != 0 || grid.SelectedCells.Count < 2) return false;
            foreach(DataGridViewCell cell in grid.SelectedCells) {
                if(cell.ColumnIndex != grid.CurrentCell.ColumnIndex) return false;
                first = Math.Min(first,cell.RowIndex); last = Math.Max(last,cell.RowIndex);
            }
            return last-first+1 == grid.SelectedCells.Count;
        }

        private void UpdateRepeatControls()
        {
            if (!looping || fillFirst.Parent == null) return;
            int first,last;
            bool span = SelectedSpan(out first,out last);
            foreach(var field in new Control[] {fillFirst.Parent, fillLast.Parent, fillStart.Parent, animationBeatChoice})
                field.Visible = !span;
            fillLoops.Parent.Controls[0].Text = span ? "再重复" : "循环";
        }
    }
}
