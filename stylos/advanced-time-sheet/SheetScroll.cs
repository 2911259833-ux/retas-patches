using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed class SheetScroll : Control
    {
        private readonly bool vertical, slider, miniature;
        private readonly Timer thumbAnimation;
        private readonly System.Diagnostics.Stopwatch thumbClock;
        private long lastTick, lastMotion = -1000;
        private float emphasis;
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

        internal SheetScroll(bool vertical = false, bool slider = false, bool miniature = false)
        {
            this.vertical = vertical;
            this.slider = slider;
            this.miniature = miniature;
            AccessibleRole = slider ? AccessibleRole.Slider : AccessibleRole.ScrollBar;
            TabStop = true;
            SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
            BackColor = Color.FromArgb(234, 240, 245);
            if (miniature)
            {
                thumbClock = System.Diagnostics.Stopwatch.StartNew();
                thumbAnimation = new Timer { Interval = 16 };
                thumbAnimation.Tick += (_, __) => AnimateThumb();
            }
        }

        internal void PulseThumb()
        {
            if (!miniature || last == 0) return;
            lastMotion = thumbClock.ElapsedMilliseconds;
            StartThumbAnimation();
        }

        private void StartThumbAnimation()
        {
            if (!miniature || !Visible || thumbAnimation.Enabled) return;
            lastTick = thumbClock.ElapsedMilliseconds;
            thumbAnimation.Start();
        }

        private void AnimateThumb()
        {
            long now = thumbClock.ElapsedMilliseconds;
            bool moving = now - lastMotion < 240;
            float goal = dragging || moving ? 1 : hot ? .77f : 0;
            float step = Math.Max(1, now - lastTick) / 150f;
            lastTick = now;
            float next = emphasis < goal ? Math.Min(goal, emphasis + step) : Math.Max(goal, emphasis - step);
            if (next != emphasis) { emphasis = next; Invalidate(); }
            if (emphasis == goal && !moving) thumbAnimation.Stop();
        }

        protected override void OnVisibleChanged(EventArgs e)
        {
            base.OnVisibleChanged(e);
            if (!Visible && thumbAnimation != null) { thumbAnimation.Stop(); emphasis = 0; }
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing) thumbAnimation?.Dispose();
            base.Dispose(disposing);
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
            var theme = AquaTheme.For(this);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            if (miniature)
            {
                if (last == 0) return;
                var thumb = Thumb;
                int width = Math.Max(4, (int)Math.Round(4 + (thumb.Width - 4) * emphasis));
                thumb.X = thumb.Right - width;
                thumb.Width = width;
                AquaPaint.PaintThumb(e.Graphics, thumb, true, hot, dragging, .40f + .60f * emphasis);
                return;
            }
            if (slider || !AquaControls.ScrollPart(e.Graphics, track, theme, vertical, false))
                using (var path = AquaPaint.RoundedFace(track, Math.Min(track.Width, track.Height)))
                using (var well = new LinearGradientBrush(track, theme.Well[0], theme.Well[1], vertical ? 0 : 90))
                    e.Graphics.FillPath(well, path);
            if (last != 0 && (slider || !AquaControls.ScrollPart(e.Graphics, Thumb, theme, vertical, true, hot || dragging)))
                AquaPaint.PaintThumb(e.Graphics, Thumb, vertical, hot, dragging);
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
                if (slider)
                {
                    int travel = (vertical ? Track.Height - thumb.Height : Track.Width - thumb.Width);
                    grab = (vertical ? thumb.Height : thumb.Width) / 2;
                    if (travel > 0)
                        Value = (int)Math.Round((Along(e.Location) - Start(Track) - grab) * last / (double)travel);
                    dragging = true;
                    Capture = true;
                    Invalidate();
                    return;
                }
                Value += Along(e.Location) < Start(thumb) ? -page : page;
                return;
            }
            grab = Along(e.Location) - Start(thumb);
            dragging = true;
            Capture = true;
            PulseThumb();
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
            if (over != hot) { hot = over; StartThumbAnimation(); Invalidate(); }
        }

        protected override void OnMouseLeave(EventArgs e)
        {
            base.OnMouseLeave(e);
            hot = false;
            StartThumbAnimation();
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
            if (!Capture) { dragging = false; StartThumbAnimation(); Invalidate(); }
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
                int contentWidth = 0, frozenWidth = 0;
                foreach (DataGridViewColumn column in grid.Columns)
                {
                    if (!column.Visible) continue;
                    int columnWidth = column.InheritedAutoSizeMode == DataGridViewAutoSizeColumnMode.Fill
                        ? column.MinimumWidth : column.Width;
                    contentWidth += columnWidth;
                    if (column.Frozen) frozenWidth += columnWidth;
                }

                bool showHorizontal = contentWidth > ClientSize.Width;
                bool showVertical = rowPixels > ClientSize.Height - (showHorizontal ? thickness : 0);
                int width = Math.Max(1, ClientSize.Width - (showVertical ? thickness : 0));
                showHorizontal = contentWidth > width;
                showVertical = rowPixels > ClientSize.Height - (showHorizontal ? thickness : 0);
                width = Math.Max(1, ClientSize.Width - (showVertical ? thickness : 0));
                int height = Math.Max(1, ClientSize.Height - (showHorizontal ? thickness : 0));
                grid.SetBounds(0, 0, width, height);
                horizontal.SetBounds(frozenWidth, height, Math.Max(0, width - frozenWidth), thickness);
                vertical.SetBounds(width, 0, thickness, height);
                horizontal.Visible = showHorizontal;
                vertical.Visible = showVertical;
                horizontal.SetRange(contentWidth - frozenWidth, width - frozenWidth);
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

    internal sealed class ScrollableNote : TextBox
    {
        private const int GetFirstVisibleLine = 0x00CE, GetLineCount = 0x00BA, LineScroll = 0x00B6, SetMargins = 0x00D3;
        private readonly SheetScroll bar;
        private readonly bool fadeOnly;
        private bool syncing;
        private int wheelRemainder;

        [DllImport("user32.dll", EntryPoint = "SendMessageW")]
        private static extern IntPtr SendEditMessage(IntPtr window, int message, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern bool GetUpdateRect(IntPtr window, out NativeRect rectangle, bool erase);

        [StructLayout(LayoutKind.Sequential)]
        private struct NativeRect
        {
            public int Left, Top, Right, Bottom;
        }

        internal ScrollableNote(bool fadeOnly = false)
        {
            this.fadeOnly = fadeOnly;
            Multiline = AcceptsReturn = WordWrap = true;
            ScrollBars = ScrollBars.None;
            BorderStyle = BorderStyle.None;
            Dock = DockStyle.Fill;
            if (!fadeOnly)
            {
                bar = new SheetScroll(true, miniature: true) { Width = 14, Tag = "note-scroll", Visible = false,
                    AccessibleName = "备注滚动", TabStop = false };
                bar.ValueChanged += delegate { if (!syncing) ScrollToLine(bar.Value); };
            }
        }

        internal Control AttachScrollbar()
        {
            var frame = new Panel { Size = new Size(152, 146), Margin = new Padding(8, 3, 8, 0) };
            frame.Controls.Add(this);
            frame.Controls.Add(bar);
            bar.BackColor = BackColor;
            bar.SetBounds(frame.Width - bar.Width, 0, bar.Width, frame.Height);
            bar.Anchor = AnchorStyles.Top | AnchorStyles.Bottom | AnchorStyles.Right;
            bar.BringToFront();
            return frame;
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            if (bar != null) SendEditMessage(Handle, SetMargins, (IntPtr)2, (IntPtr)(bar.Width << 16));
        }

        private int ReadPosition(int message) => SendEditMessage(Handle, message, IntPtr.Zero, IntPtr.Zero).ToInt32();
        private int PageLines => Math.Max(1, ClientSize.Height / Math.Max(1, Font.Height));
        internal int FirstLine => IsHandleCreated ? ReadPosition(GetFirstVisibleLine) : 0;
        internal int LastLine => IsHandleCreated ? Math.Max(0, ReadPosition(GetLineCount) - PageLines) : 0;
        internal bool MiniatureVisible => bar?.Visible == true;

        internal void ScrollToLine(int line)
        {
            if (!IsHandleCreated) return;
            int delta = Math.Max(0, Math.Min(LastLine, line)) - FirstLine;
            if (delta == 0) return;
            SendEditMessage(Handle, LineScroll, IntPtr.Zero, (IntPtr)delta);
            SyncScrollbar();
            Invalidate();
        }

        private void SyncScrollbar()
        {
            if (bar == null || syncing || !IsHandleCreated || ClientSize.Height <= 0) return;
            syncing = true;
            try
            {
                int page = PageLines;
                int count = ReadPosition(GetLineCount);
                if (page != bar.LargeChange || Math.Max(0, count - page) != bar.Last) bar.SetRange(count, page);
                bar.Visible = bar.Last > 0;
                bar.Value = FirstLine;
            }
            finally { syncing = false; }
        }

        private void PaintFade(Graphics graphics)
        {
            if (ClientSize.Width < 2 || ClientSize.Height < 10) return;
            int first = FirstLine, last = LastLine;
            if (last == 0) return;
            int caret = Focused ? GetLineFromCharIndex(SelectionStart + SelectionLength) : -1;
            int band = Math.Max(6, Font.Height - 1);
            var solid = BackColor;
            var clear = Color.FromArgb(0, BackColor);
            if (first > 0 && caret != first)
            {
                using (var gradient = new LinearGradientBrush(new Point(0, -1), new Point(0, band), solid, clear))
                    graphics.FillRectangle(gradient, 0, 0, ClientSize.Width, band);
            }
            if (first < last && caret != first + PageLines - 1)
            {
                int edge = Math.Min(ClientSize.Height, PageLines * Font.Height + 1);
                using (var gradient = new LinearGradientBrush(new Point(0, edge - band), new Point(0, edge),
                    clear, solid))
                    graphics.FillRectangle(gradient, 0, edge - band, ClientSize.Width, band);
                if (edge < ClientSize.Height)
                    using (var brush = new SolidBrush(solid))
                        graphics.FillRectangle(brush, 0, edge, ClientSize.Width, ClientSize.Height - edge);
            }
        }

        internal void ScrollWheel(int delta)
        {
            wheelRemainder += delta;
            int ticks = wheelRemainder / 120;
            wheelRemainder %= 120;
            int lines = SystemInformation.MouseWheelScrollLines;
            ScrollToLine(FirstLine - ticks * (lines < 0 ? PageLines : lines));
            bar?.PulseThumb();
        }

        protected override void OnGotFocus(EventArgs e)
        {
            base.OnGotFocus(e);
            if (fadeOnly) Invalidate();
        }

        protected override void OnLostFocus(EventArgs e)
        {
            base.OnLostFocus(e);
            if (fadeOnly) Invalidate();
        }

        protected override void WndProc(ref Message message)
        {
            if (message.Msg == 0x020A)
            {
                ScrollWheel((short)(message.WParam.ToInt64() >> 16));
                return;
            }
            NativeRect dirty = default(NativeRect);
            bool hasDirtyArea = fadeOnly && message.Msg == 0x000F && GetUpdateRect(message.HWnd, out dirty, false);
            base.WndProc(ref message);
            if (message.Msg == 0x000F)
            {
                SyncScrollbar();
                if (hasDirtyArea)
                    using (var graphics = Graphics.FromHwnd(message.HWnd))
                    {
                        graphics.SetClip(Rectangle.FromLTRB(dirty.Left, dirty.Top, dirty.Right, dirty.Bottom));
                        PaintFade(graphics);
                    }
            }
            else if (fadeOnly && message.Msg == 0x0318 && message.WParam != IntPtr.Zero)
                using (var graphics = Graphics.FromHdc(message.WParam)) PaintFade(graphics);
        }

        internal void ExerciseScrollbar()
        {
            SyncScrollbar();
            if (bar.Last < 3 || !bar.Visible) throw new InvalidOperationException("Long shot notes did not start the Aqua scrollbar.");
            ScrollToLine(3);
            bar.PulseThumb();
            if (bar.Value != 3 || FirstLine != 3)
                throw new InvalidOperationException("The Aqua scrollbar did not move the note to the requested line.");
        }
    }

    internal sealed class TimelineGrid : DataGridView
    {
        internal event MouseEventHandler ZoomWheel;
        internal event MouseEventHandler WheelInput;
        internal TimelineGrid() { DoubleBuffered = true; }
        internal void PaintBackdrop(Graphics graphics, Point origin)
        {
            var dirty = Rectangle.Intersect(Rectangle.Ceiling(graphics.VisibleClipBounds), new Rectangle(origin, Size));
            if (dirty.IsEmpty) return;
            dirty.Offset(-origin.X, -origin.Y);
            // Keep the same client coordinates as normal painting. Native text
            // drawing and GDI+ both see the viewport origin.
            IntPtr dc = graphics.GetHdc();
            try
            {
                SetViewportOrgEx(dc, origin.X, origin.Y, out Point previous);
                try
                {
                    using (var local = Graphics.FromHdc(dc))
                    {
                        local.SetClip(dirty, CombineMode.Intersect);
                        var args = new PaintEventArgs(local, dirty);
                        OnPaintBackground(args);
                        OnPaint(args);
                    }
                }
                finally { SetViewportOrgEx(dc, previous.X, previous.Y, out _); }
            }
            finally { graphics.ReleaseHdc(dc); }
        }
        [DllImport("gdi32.dll")]
        private static extern bool SetViewportOrgEx(IntPtr dc, int x, int y, out Point previous);
        protected override void OnMouseWheel(MouseEventArgs e)
        {
            if ((ModifierKeys & Keys.Control) != 0 && ZoomWheel != null) { ZoomWheel(this, e); return; }
            if (WheelInput == null) base.OnMouseWheel(e);
            else WheelInput(this, e);
        }
    }
}
