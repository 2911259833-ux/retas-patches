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
        private readonly Panel timelineSurface = new Panel();
        private bool syncingFrames;
        private int wheelRemainder;
        private readonly TableLayoutPanel bankBars = new TableLayoutPanel();
        private readonly ToolTip toolTips = new ToolTip();
        private FlowLayoutPanel navigationBar;
        private ToolStripButton sidebarToggle, notesButton;
        private Control notePane;

        [DllImport("user32.dll")] private static extern bool ReleaseCapture();
        [DllImport("user32.dll")] private static extern IntPtr SendMessage(IntPtr hwnd, int msg, IntPtr w, IntPtr l);
        private void ApplyWindowFrameTheme()
        {
            if (!IsHandleCreated) return;
            var color = AquaTheme.For(this).Metal[0];
            int darkFrame = dark ? 1 : 0, border = ColorTranslator.ToWin32(color);
            try
            {
                if (DwmSetWindowAttribute(Handle, 20, ref darkFrame, sizeof(int)) != 0)
                    DwmSetWindowAttribute(Handle, 19, ref darkFrame, sizeof(int));
                DwmSetWindowAttribute(Handle, 34, ref border, sizeof(int));
            }
            catch (DllNotFoundException) { }
            catch (EntryPointNotFoundException) { }
        }

        internal static void PaintMetal(object sender, PaintEventArgs e)
        {
            var surface = (Control)sender;
            var bounds = surface.ClientRectangle;
            if (bounds.Width <= 0 || bounds.Height <= 0) return;
            // Local buffers paint only their own pixels. Match the parent material
            // by position without asking WinForms to paint the parent into a child.
            int offset = 0;
            Control root = surface;
            while (root.Parent != null && (root.Tag as string) != "metal" && (root.Tag as string) != "caption")
            {
                offset += root.Top;
                root = root.Parent;
            }
            var theme = AquaTheme.For(surface);
            if ((root.Tag as string) != "metal" && (root.Tag as string) != "caption")
            {
                var background = root is AquaDialog ? root.BackColor :
                    surface.BackColor.A == 255 ? surface.BackColor : theme.Toolbar;
                using (var fill = new SolidBrush(background))
                    e.Graphics.FillRectangle(fill, bounds);
                return;
            }
            // Use the same vertical axis in every buffer regardless of control width.
            using (var fill = new LinearGradientBrush(new Point(0, -offset),
                new Point(0, Math.Max(1, root.ClientSize.Height) - offset), theme.Metal[0], theme.Metal[2]))
            {
                fill.InterpolationColors = new ColorBlend {
                    Positions = new[] { 0f, .43f, 1f },
                    Colors = theme.Metal
                };
                e.Graphics.FillRectangle(fill,bounds);
            }
        }

        private Control CreateCaption(Form target = null)
        {
            target = target ?? this;
            bool full = ReferenceEquals(target, this);
            const int lightSize = 23, lightGap = 4, captionInset = 4;
            int lightCount = full ? 3 : 1;
            var strip = new MetalRail { Dock = DockStyle.Top, Height = lightSize + 2 * captionInset, Tag = "caption" };
            var title = new MetalLabel { BackColor = Pale, Dock = DockStyle.Fill, Text = target.Text, TextAlign = ContentAlignment.MiddleCenter };
            strip.Controls.Add(title);
            title.MouseDown += (_, e) => {
                if (e.Button == MouseButtons.Left && e.Clicks == 1) {
                    ReleaseCapture(); SendMessage(target.Handle, 0xa1, (IntPtr)2, IntPtr.Zero);
                }
            };
            if (full) title.DoubleClick += delegate { ToggleMaximize(); };
            var lightsGroup = new MetalRail { Location = new Point(10, captionInset),
                Size = new Size(lightCount * lightSize + (lightCount - 1) * lightGap, lightSize),
                Tag = "metal-part", AccessibleName = "窗口控制", TabStop = false };
            strip.Controls.Add(lightsGroup);
            lightsGroup.BringToFront();
            Color[] rims = { Color.FromArgb(201,58,43), Color.FromArgb(207,147,37), Color.FromArgb(67,161,47) };
            Color[] lights = { Color.FromArgb(255,138,128), Color.FromArgb(255,224,130), Color.FromArgb(185,246,165) };
            Color[] tints = { Color.FromArgb(236,76,60), Color.FromArgb(245,183,49), Color.FromArgb(86,201,63) };
            string[] labels = { "关闭", "最小化", "最大化或还原" };
            for (int i = 0; i < lightCount; i++)
            {
                int index = i;
                var b = new MetalCaptionButton(i,rims[i],lights[i],tints[i]) {
                    Location = new Point(i * (lightSize + lightGap), 0), Size = new Size(lightSize, lightSize), AccessibleName = labels[i]
                };
                b.Click += delegate {
                    if (index == 0) target.Close();
                    else if (index == 1) WindowState = FormWindowState.Minimized;
                    else ToggleMaximize();
                };
                lightsGroup.Controls.Add(b);
            }
            bool active = Form.ActiveForm == target;
            Action refresh = () => {
                if (lightsGroup.IsDisposed) return;
                bool hot = lightsGroup.RectangleToScreen(lightsGroup.ClientRectangle).Contains(Cursor.Position);
                foreach (MetalCaptionButton light in lightsGroup.Controls) light.SetWindowVisual(active, hot);
            };
            EventHandler hover = (_, __) => refresh();
            lightsGroup.MouseEnter += hover;
            lightsGroup.MouseLeave += hover;
            foreach (MetalCaptionButton light in lightsGroup.Controls) { light.MouseEnter += hover; light.MouseLeave += hover; }
            EventHandler activate = (_, __) => { active = true; refresh(); };
            EventHandler deactivate = (_, __) => { active = false; refresh(); };
            target.Activated += activate;
            target.Deactivate += deactivate;
            strip.Disposed += (_, __) => { target.Activated -= activate; target.Deactivate -= deactivate; };
            if (full) FormClosed += delegate { toolTips.Dispose(); };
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

        private readonly ScrollableNote shotNote = new ScrollableNote {
            BackColor = Color.FromArgb(237,242,246), Tag = "shot-note-text",
            AccessibleName = "镜头备注"
        };
        private bool updatingNote;

        private void CommitNote()
        {
            if (updatingNote || shotNote.Text == (Current.Note ?? "")) return;
            bool reuse = catalogSheet == Current;
            bool reuseStats = summarySheet == Current;
            history.Edit(next => next.Note = shotNote.Text);
            if (reuse) catalogSheet = Current;
            if (reuseStats) summarySheet = Current;
            UpdateHeader(false);
        }

        private void RefreshNote()
        {
            if (shotNote.Text == (Current.Note ?? "")) return;
            updatingNote = true;
            try { shotNote.Text = Current.Note ?? ""; }
            finally { updatingNote = false; }
        }

        private Control CreateSidebar()
        {
            notePane = shotNote.AttachScrollbar();
            navigationBar = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.TopDown,
                WrapContents = false, Margin = Padding.Empty, Tag = "sidebar", BackColor = Color.FromArgb(237,242,246) };
            var rail = new ToolStrip { LayoutStyle = ToolStripLayoutStyle.VerticalStackWithOverflow,
                GripStyle = ToolStripGripStyle.Hidden, Renderer = new AquaMenu(), AutoSize = true, Padding = Padding.Empty, BackColor = navigationBar.BackColor, Tag = "navigation", ImageScalingSize = new Size(18,18) };
            var collapse = sidebarToggle = new ToolStripButton { Name = "sidebarToggle", AccessibleName = "切换侧栏",
                Image = IconImage("panel-left"), ImageAlign = ContentAlignment.MiddleCenter,
                AutoSize = false, Size = new Size(168, pencil.Height), Margin = new Padding(0, 3, 0, 3),
                DisplayStyle = ToolStripItemDisplayStyle.Image, ToolTipText = "收起侧栏" };
            pencil.SizeChanged += delegate { collapse.Height = pencil.Height; };
            bool compact = false;
            int expandedWidth = 168;
            rail.Items.Add(collapse);
            drawingTab.Text = "清单";
            var pages = new[] {timelineTab, drawingTab, summaryToggle};
            string[] pageIcons = { "film", "list", "chart-no-axes-column" };
            for (int i = 0; i < pages.Length; i++) {
                var tab = pages[i]; tab.Image = IconImage(pageIcons[i]); tab.AccessibleName = tab.Text; tab.AutoToolTip = false;
                tab.Font = Font;
                tab.DisplayStyle = ToolStripItemDisplayStyle.ImageAndText;
                tab.AutoSize = false; tab.Size = new Size(168,31);
                tab.TextImageRelation = TextImageRelation.ImageBeforeText;
                tab.TextAlign = ContentAlignment.MiddleLeft;
                tab.Padding = new Padding(8,0,6,0);
                rail.Items.Add(tab);
            }
            rail.Items.Add(new ToolStripSeparator());
            var notes = notesButton = new ToolStripButton("备注", IconImage("square-pen")) {
                AutoSize = false, AutoToolTip = false, Size = new Size(168,31), TextAlign = ContentAlignment.MiddleLeft,
                TextImageRelation = TextImageRelation.ImageBeforeText,
                Padding = new Padding(8,0,6,0), AccessibleName = "镜头备注"
            };
            rail.Items.Add(notes);
            navigationBar.SizeChanged += delegate {
                if (navigationBar.ClientSize.Width <= 0) return;
                int width = compact ? Math.Max(1, navigationBar.ClientSize.Width - 4) : navigationBar.ClientSize.Width;
                foreach (var item in pages.Concat(new[] { notes, collapse })) item.Width = width;
                int visualSize = (int)Math.Round(18 * pencil.Height / (float)AquaMetrics.ControlHeight);
                rail.ImageScalingSize = new Size(visualSize, visualSize);
                foreach (var tab in pages) tab.Height = Math.Max(pencil.Height, tab.Font.Height + 8);
            };
            notes.Click += delegate {
                notes.Checked = !notes.Checked;
                notePane.Visible = notes.Checked && !compact;
                if (shotNote.Visible) shotNote.Focus();
            };
            shotNote.Leave += delegate { RunAction(CommitNote); };
            shotNote.TextChanged += delegate { if (!updatingNote) ScheduleAutosave(); };
            collapse.Click += delegate {
                var listViewport = DrawingViewport.Read(drawingGrid);
                var summaryViewport = DrawingViewport.Read(drawingSummary);
                var peopleViewport = DrawingViewport.Read(personLayers);
                int keyOffset = keysScroll.Value, animationOffset = animationScroll.Value;
                int timingRow = grid.FirstDisplayedScrollingRowIndex;
                if (!compact) expandedWidth = navigationBar.Width;
                compact = !compact;
                int compactWidth = Math.Max(34, expandedWidth * 39 / 168);
                collapse.Width = compact ? compactWidth - 4 : expandedWidth;
                collapse.Checked = compact; collapse.ToolTipText = compact ? "展开侧栏" : "收起侧栏";
                foreach(var tab in pages.Concat(new[] {notes})) { tab.Width = collapse.Width;
                    tab.DisplayStyle = compact ? ToolStripItemDisplayStyle.Image : ToolStripItemDisplayStyle.ImageAndText; }
                notes.Visible = !compact;
                notePane.Visible = notes.Checked && !compact;
                navigationBar.Width = compact ? compactWidth : expandedWidth;
                navigationBar.PerformLayout();
                BeginInvoke(new Action(() => {
                    listViewport.Restore(drawingGrid);
                    summaryViewport.Restore(drawingSummary);
                    peopleViewport.Restore(personLayers);
                    keysScroll.Value = keyOffset;
                    animationScroll.Value = animationOffset;
                    if (timingRow >= 0 && timingRow < grid.RowCount) grid.FirstDisplayedScrollingRowIndex = timingRow;
                    UpdateFrameScroll();
                }));
            };
            navigationBar.Controls.Add(rail);
            navigationBar.Controls.Add(notePane);
            EventHandler sizeNote = (_, __) => {
                notePane.Height = Math.Max(76, navigationBar.ClientSize.Height - rail.Height - 16);
            };
            navigationBar.SizeChanged += sizeNote;
            rail.SizeChanged += sizeNote;
            notePane.Hide();
            return navigationBar;
        }

        private void InitializeNotePanel(string note)
        {
            notesButton.Checked = !string.IsNullOrWhiteSpace(note);
            if (notesButton.Checked && sidebarToggle.Checked) sidebarToggle.PerformClick();
            notePane.Visible = notesButton.Checked && !sidebarToggle.Checked;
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
            timelineSurface.Tag = "scroll";
            timelineSurface.BackColor = Color.FromArgb(234,240,245);
            grid.Dock = DockStyle.Fill;
            frameScroll.AccessibleName = "摄影表帧";
            frameScroll.Margin = Padding.Empty;
            frameScroll.Dock = DockStyle.Right;
            frameScroll.Width = 16;
            var scrollRail = new Panel { Dock = DockStyle.Bottom, Height = 17, Tag = "scroll" };
            var corner = new Panel { Dock = DockStyle.Right, Width = frameScroll.Width, Tag = "scroll" };
            frameScroll.SizeChanged += delegate {
                if (corner.Width != frameScroll.Width) corner.Width = frameScroll.Width;
            };
            scrollRail.Controls.Add(CreateBankScrolls());
            scrollRail.Controls.Add(corner);
            timelineSurface.Controls.Add(grid);
            timelineSurface.Controls.Add(frameScroll);
            timelineSurface.Controls.Add(scrollRail);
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
            bankBars.Tag = "scroll";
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

        private sealed class DrawingViewport
        {
            private int row, offset;
            internal static DrawingViewport Read(DataGridView table)
            {
                return new DrawingViewport { row = table.FirstDisplayedScrollingRowIndex,
                    offset = table.HorizontalScrollingOffset };
            }
            internal void Restore(DataGridView table)
            {
                if (!table.Visible) return;
                if (row >= 0 && row < table.RowCount) table.FirstDisplayedScrollingRowIndex = row;
                int maximum = Math.Max(0, table.Columns.GetColumnsWidth(DataGridViewElementStates.Visible) - table.ClientSize.Width);
                table.HorizontalScrollingOffset = Math.Min(offset, maximum);
            }
        }

        private int[] VisibleLayers()
        {
            return Enumerable.Range(0, Current.Layers.Count).Where(index => !hiddenLayers.Contains(Current.Layers[index].Name)).ToArray();
        }

        private void LayoutBanks()
        {
            int n = Current.Layers.Count;
            if (layingOut || n == 0 || grid.ColumnCount != 2*n || grid.ClientSize.Width < 100) return;
            layingOut = true;
            try {
                int width = Math.Max(2, grid.ClientSize.Width - grid.RowHeadersWidth);
                int[] layers = VisibleLayers();
                int count = Math.Min(layers.Length, Math.Max(1, width / 2 / Math.Max(45, 63 * zoom / 100)));
                if (count == 0) return;
                bankBars.Padding = new Padding(grid.RowHeadersWidth,0,0,0);
                foreach (var bar in new[] {keysScroll, animationScroll}) {
                    bar.SetRange(layers.Length,count);
                    int offset = bar == keysScroll ? 0 : n;
                    int[] shown = layers.Skip(bar.Value).Take(count).ToArray();
                    for (int i = 0; i < shown.Length; i++) {
                        var col = grid.Columns[offset + shown[i]]; col.Visible = true;
                        col.Width = width / (2 * count) + (i == shown.Length - 1 ? width / 2 % count : 0);
                    }
                    var cell = grid.CurrentCell;
                    if (cell != null && cell.ColumnIndex / n == offset / n && !shown.Contains(cell.ColumnIndex - offset))
                        grid.CurrentCell = grid[offset + shown[0], cell.RowIndex];
                    var displayed = new HashSet<int>(shown);
                    for (int i = 0; i < n; i++) if (!displayed.Contains(i)) grid.Columns[offset + i].Visible = false;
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
            int[] layers = VisibleLayers().Skip(bar.Value).Take(bar.LargeChange).ToArray();
            if (layers.Length == 0) return;
            int start = layers[0] + (column < n ? 0 : n);
            int end = layers[layers.Length - 1] + (column < n ? 0 : n);
            if (column < start || column > end) return;
            var first = grid.GetCellDisplayRectangle(start,-1,false);
            var last = grid.GetCellDisplayRectangle(end,-1,false);
            var group = new Rectangle(first.Left,bounds.Top,last.Right-first.Left,bounds.Height/2);
            var lower = new Rectangle(bounds.Left,group.Bottom,bounds.Width,bounds.Height-group.Height);
            var state = e.Graphics.Save();
            e.Graphics.SetClip(bounds, CombineMode.Intersect);
            var theme = AquaTheme.For(this);
            using (var bg = new LinearGradientBrush(bounds, theme.IsDark ? theme.Caption : Color.FromArgb(249,250,251),
                theme.Header, 90f))
                e.Graphics.FillRectangle(bg,bounds);
            using (var format = new StringFormat { Alignment = StringAlignment.Center, LineAlignment = StringAlignment.Center })
            using (var ink = new SolidBrush(theme.Text)) {
                e.Graphics.DrawString(column < n ? "原画" : "动画",timingFont ?? Font,ink,group,format);
                e.Graphics.DrawString(Current.Layers[LayerIndex(column)].Name,timingFont ?? Font,ink,lower,format);
            }
            using (var line = new Pen(theme.Grid))
            {
                e.Graphics.DrawLine(line,bounds.Left,group.Bottom,bounds.Right,group.Bottom);
                e.Graphics.DrawLine(line,bounds.Left,bounds.Bottom-1,bounds.Right,bounds.Bottom-1);
                e.Graphics.DrawLine(line,bounds.Right-1,column == end ? bounds.Top : group.Bottom,bounds.Right-1,bounds.Bottom);
            }
            e.Graphics.Restore(state);
            e.Handled=true;
        }

        private void GoToCell(int column, int frame)
        {
            var bar = IsDouga(column) ? animationScroll : keysScroll;
            if (!grid.Columns[column].Visible)
            {
                if (hiddenLayers.Remove(Current.Layers[LayerIndex(column)].Name)) LayoutBanks();
                int position = Array.IndexOf(VisibleLayers(), LayerIndex(column));
                if (position >= 0) bar.Value = Math.Min(position, bar.Last);
            }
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
