using System;
using System.Drawing;
using System.Linq;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    // A clipped viewport with a single scroll axis. Child bounds never request native scrolling.
    internal sealed class RecentViewport : Panel
    {
        internal event EventHandler ViewChanged;
        internal int Offset { get; private set; }
        internal int Extent { get; private set; }
        internal int Last => Math.Max(0, Extent - ClientSize.Height);
        internal int Rail => SystemInformation.VerticalScrollBarWidth;
        internal float DpiScale { get; }
        private bool arranging;
        private int columns;

        internal RecentViewport(float scale)
        {
            DpiScale = scale;
            Padding = new Padding(Px(22), Px(32), Px(22), Px(18));
            SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        }

        internal int Px(int logical) => (int)Math.Round(logical * DpiScale);

        protected override void OnLayout(LayoutEventArgs e)
        {
            base.OnLayout(e);
            Arrange();
        }

        internal void ScrollTo(int value)
        {
            int next = Math.Max(0, Math.Min(Last, value));
            if (next == Offset) return;
            int delta = Offset - next;
            arranging = true;
            try
            {
                Offset = next;
                foreach (Control child in Controls) child.Top += delta;
            }
            finally { arranging = false; }
            ViewChanged?.Invoke(this, EventArgs.Empty);
        }

        private void Arrange()
        {
            if (arranging || IsDisposed || Disposing) return;
            arranging = true;
            try
            {
                var blocks = Controls.Cast<Control>().ToArray();
                int available = Math.Max(1, ClientSize.Width - Rail);
                int card = blocks.FirstOrDefault(block => Equals(block.Tag, "recent-card"))?.Width ?? Px(252);
                int minimumGap = Px(10), preferredGap = Px(15);
                int minimumMargins = Px(18) * 2;
                int feasible = Math.Max(1, (available - minimumMargins + minimumGap) / (card + minimumGap));
                if (columns == 0 || feasible < columns) columns = feasible;
                // Keep the current row count until a growing window has a little
                // spare room. A shrinking window never retains a row that clips.
                else if (feasible > columns)
                    columns = Math.Max(columns, (available - minimumMargins + minimumGap - Px(6)) / (card + minimumGap));
                int gaps = columns - 1;
                int margin = Math.Max(minimumMargins, Math.Min(Padding.Horizontal,
                    available - columns * card - gaps * minimumGap));
                int left = margin / 2;
                int gap = gaps == 0 ? preferredGap : Math.Max(minimumGap,
                    Math.Min(preferredGap, (available - margin - columns * card) / gaps));
                int width = Math.Max(1, available - margin);
                Extent = LayoutBlocks(blocks, left, width, gap, false);
                Offset = Math.Min(Offset, Last);
                LayoutBlocks(blocks, left, width, gap, true);
            }
            finally { arranging = false; }
            ViewChanged?.Invoke(this, EventArgs.Empty);
        }

        private int LayoutBlocks(Control[] blocks, int left, int width, int gap, bool place)
        {
            int index = 0, x = 0, y = Padding.Top, row = 0;
            foreach (var block in blocks)
            {
                if (Equals(block.Tag, "recent-card"))
                {
                    if (index == columns)
                    {
                        y += row;
                        index = x = row = 0;
                    }
                    if (place) block.Location = new Point(left + x, y - Offset);
                    index++;
                    x += block.Width + gap;
                    row = Math.Max(row, block.Height + Px(15));
                    continue;
                }

                int height = block is RecentEyes ? Math.Max(Px(97), Math.Min(Px(166), ClientSize.Height / 5)) :
                    Equals(block.Tag, "recent-recovery") ? block.GetPreferredSize(new Size(width, 0)).Height :
                    block.Height;
                if (place) block.SetBounds(left, y - Offset, width, height);
                y += height + block.Margin.Bottom;
            }
            return y + row + Padding.Bottom;
        }

    }
}
