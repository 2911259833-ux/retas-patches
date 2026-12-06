using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed class SheetScroll : Control
    {
        private readonly bool vertical;
        private int value, last, page = 1, grab;
        private bool dragging, hot;
        internal event EventHandler ValueChanged;
        internal int LargeChange { get { return page; } }
        internal int Last { get { return last; } }
        internal int Value {
            get { return value; }
            set
            {
                int next = Math.Max(0, Math.Min(last, value));
                if (next == this.value) return;
                this.value = next;
                Invalidate();
                ValueChanged?.Invoke(this, EventArgs.Empty);
            }
        }

        internal SheetScroll(bool vertical = false)
        {
            this.vertical = vertical;
            AccessibleRole = AccessibleRole.ScrollBar;
            TabStop = true;
            SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
            BackColor = Color.FromArgb(234, 240, 245);
        }

        internal void SetRange(int count, int visible)
        {
            page = Math.Max(1, visible);
            last = Math.Max(0, count - page);
            value = Math.Min(value, last);
            if (last == 0 && dragging) Capture = false;
            Invalidate();
        }

        private Rectangle Track
        {
            get { return Rectangle.Inflate(ClientRectangle, -2, -2); }
        }

        private Rectangle Thumb
        {
            get
            {
                var track = Track;
                int length = vertical ? track.Height : track.Width;
                if (length <= 0) return Rectangle.Empty;
                int size = Math.Min(length, Math.Max(16, (int)((long)length * page / (last + page))));
                int offset = last == 0 ? 0 : (int)Math.Round((long)(length - size) * Value / (double)last);
                return vertical ? new Rectangle(track.X, track.Y + offset, track.Width, size)
                    : new Rectangle(track.X + offset, track.Y, size, track.Height);
            }
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            var track = Track;
            if (track.Width < 2 || track.Height < 2) return;
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using (var path = AquaPaint.RoundedFace(track, Math.Min(track.Width, track.Height)))
            using (var well = new LinearGradientBrush(track, Color.FromArgb(191, 205, 218),
                Color.FromArgb(224, 233, 240), vertical ? 0 : 90))
                e.Graphics.FillPath(well, path);
            if (last != 0) AquaPaint.PaintThumb(e.Graphics, Thumb, vertical, hot, dragging);
            if (Focused && ShowFocusCues) ControlPaint.DrawFocusRectangle(e.Graphics, track);
        }

        private int Along(Point point) { return vertical ? point.Y : point.X; }
        private int Start(Rectangle box) { return vertical ? box.Top : box.Left; }

        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button != MouseButtons.Left || last == 0) return;
            Rectangle thumb = Thumb;
            if (!thumb.Contains(e.Location))
            {
                Value += Along(e.Location) < Start(thumb) ? -page : page;
                return;
            }
            grab = Along(e.Location) - Start(thumb);
            dragging = true;
            Capture = true;
            Invalidate();
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            if (dragging)
            {
                var thumb = Thumb;
                var track = Track;
                int travel = vertical ? track.Height - thumb.Height : track.Width - thumb.Width;
                if (travel > 0)
                    Value = (int)Math.Round((Along(e.Location) - Start(track) - grab) * last / (double)travel);
            }
            bool over = Thumb.Contains(e.Location);
            if (over != hot) { hot = over; Invalidate(); }
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            base.OnMouseLeave(e);
            hot = false;
            Invalidate();
        }

        protected override void OnMouseUp(MouseEventArgs e)
        {
            base.OnMouseUp(e);
            if (e.Button == MouseButtons.Left && dragging) Capture = false;
        }

        protected override void OnMouseCaptureChanged(EventArgs e)
        {
            base.OnMouseCaptureChanged(e);
            if (!Capture) { dragging = false; Invalidate(); }
        }

        protected override bool IsInputKey(Keys keyData)
        {
            switch (keyData & Keys.KeyCode)
            {
                case Keys.Left: case Keys.Right: case Keys.Up: case Keys.Down:
                case Keys.Home: case Keys.End: case Keys.PageUp: case Keys.PageDown: return true;
                default: return base.IsInputKey(keyData);
            }
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            switch (e.KeyCode)
            {
                case Keys.Left: case Keys.Up: Value--; break;
                case Keys.Right: case Keys.Down: Value++; break;
                case Keys.Home: Value = 0; break;
                case Keys.End: Value = last; break;
                case Keys.PageUp: Value -= page; break;
                case Keys.PageDown: Value += page; break;
                default: base.OnKeyDown(e); return;
            }
            e.Handled = true;
        }

        internal void ExerciseDrag()
        {
            if (last == 0) throw new InvalidOperationException("缺少可拖动的滑块。");
            Value = 0;
            var thumb = Thumb;
            var start = new Point(thumb.Left + thumb.Width / 2, thumb.Top + thumb.Height / 2);
            var end = new Point(Width + 10, Height + 10);
            OnMouseDown(new MouseEventArgs(MouseButtons.Left, 1, start.X, start.Y, 0));
            OnMouseMove(new MouseEventArgs(MouseButtons.Left, 0, end.X, end.Y, 0));
            if (Value != last || !Capture) throw new InvalidOperationException("滑块拖动未到达末端。");
            OnMouseUp(new MouseEventArgs(MouseButtons.Left, 1, end.X, end.Y, 0));
            if (Capture || dragging) throw new InvalidOperationException("松开后滑块仍捕获鼠标。");
        }
    }

    // List and statistics share the same draggable surface as the timing sheet.
    internal sealed class ScrollableGridPage : Panel
    {
        private readonly TimelineGrid grid;
        private readonly SheetScroll horizontal = new SheetScroll(), vertical = new SheetScroll(true);
        private bool syncing;
        private int wheelRemainder;

        internal ScrollableGridPage(TimelineGrid grid)
        {
            this.grid = grid;
            Dock = DockStyle.Fill;
            Margin = Padding.Empty;
            BackColor = horizontal.BackColor;
            grid.Dock = DockStyle.None;
            grid.ScrollBars = ScrollBars.None;
            horizontal.AccessibleName = "横向滚动";
            vertical.AccessibleName = "纵向滚动";
            Controls.AddRange(new Control[] { grid, horizontal, vertical });
            horizontal.ValueChanged += delegate {
                if (!syncing && grid.ColumnCount > 0) grid.HorizontalScrollingOffset = horizontal.Value;
            };
            vertical.ValueChanged += delegate {
                if (!syncing && grid.RowCount > 0) grid.FirstDisplayedScrollingRowIndex = vertical.Value;
            };
            grid.Scroll += delegate { UpdateViewport(); };
            grid.CurrentCellChanged += delegate { UpdateViewport(); };
            grid.ColumnWidthChanged += delegate { UpdateViewport(); };
            grid.RowsAdded += delegate { UpdateViewport(); };
            grid.RowsRemoved += delegate { UpdateViewport(); };
            grid.WheelInput += OnGridWheel;
            VisibleChanged += delegate { UpdateViewport(); };
        }

        private void OnGridWheel(object sender, MouseEventArgs e)
        {
            wheelRemainder += e.Delta;
            int ticks = wheelRemainder / 120;
            wheelRemainder %= 120;
            int lines = SystemInformation.MouseWheelScrollLines;
            if ((ModifierKeys & Keys.Shift) != 0)
                horizontal.Value -= ticks * Math.Max(1, grid.Font.Height * 3);
            else
                vertical.Value -= ticks * (lines < 0 ? vertical.LargeChange : lines);
        }

        protected override void OnLayout(LayoutEventArgs e)
        {
            base.OnLayout(e);
            UpdateViewport();
        }

        internal void UpdateViewport()
        {
            if (syncing || grid == null || !Visible || Width < 1 || Height < 1) return;
            syncing = true;
            try
            {
                int thickness = Math.Max(12, horizontal.Font.Height);
                int rowHeight = Math.Max(1, grid.RowTemplate.Height);
                int rowPixels = grid.RowCount * rowHeight + grid.ColumnHeadersHeight;
                int contentWidth = 0;
                foreach (DataGridViewColumn column in grid.Columns)
                    if (column.Visible) contentWidth += grid.AutoSizeColumnsMode == DataGridViewAutoSizeColumnsMode.Fill
                        ? column.MinimumWidth : column.Width;

                bool showHorizontal = contentWidth > ClientSize.Width;
                bool showVertical = rowPixels > ClientSize.Height - (showHorizontal ? thickness : 0);
                int width = Math.Max(1, ClientSize.Width - (showVertical ? thickness : 0));
                showHorizontal = contentWidth > width;
                showVertical = rowPixels > ClientSize.Height - (showHorizontal ? thickness : 0);
                width = Math.Max(1, ClientSize.Width - (showVertical ? thickness : 0));
                int height = Math.Max(1, ClientSize.Height - (showHorizontal ? thickness : 0));
                grid.SetBounds(0, 0, width, height);
                horizontal.SetBounds(0, height, width, thickness);
                vertical.SetBounds(width, 0, thickness, height);
                horizontal.Visible = showHorizontal;
                vertical.Visible = showVertical;
                horizontal.SetRange(contentWidth, width);
                vertical.SetRange(grid.RowCount, Math.Max(1, (height - grid.ColumnHeadersHeight) / rowHeight));
                if (grid.ColumnCount > 0 && grid.HorizontalScrollingOffset > horizontal.Last)
                    grid.HorizontalScrollingOffset = horizontal.Last;
                horizontal.Value = grid.HorizontalScrollingOffset;
                vertical.Value = Math.Max(0, grid.FirstDisplayedScrollingRowIndex);
            }
            finally { syncing = false; }
        }

        internal void ExerciseScroll(bool checkHorizontal, bool checkVertical)
        {
            UpdateViewport();
            if (checkHorizontal)
            {
                if (!horizontal.Visible) throw new InvalidOperationException("缺少横向滑槽。");
                horizontal.ExerciseDrag();
                if (grid.HorizontalScrollingOffset != horizontal.Last)
                    throw new InvalidOperationException("横向滑块未同步表格。");
                horizontal.Value = 0;
            }
            if (checkVertical)
            {
                if (!vertical.Visible) throw new InvalidOperationException("缺少纵向滑槽。");
                vertical.ExerciseDrag();
                if (grid.FirstDisplayedScrollingRowIndex != vertical.Last)
                    throw new InvalidOperationException("纵向滑块未同步表格。");
                vertical.Value = 0;
            }
        }
    }

    internal sealed class TimelineGrid : DataGridView
    {
        internal event MouseEventHandler WheelInput;
        internal TimelineGrid() { DoubleBuffered = true; }
        protected override void OnMouseWheel(MouseEventArgs e)
        {
            if (WheelInput == null) base.OnMouseWheel(e);
            else WheelInput(this, e);
        }
    }
}
