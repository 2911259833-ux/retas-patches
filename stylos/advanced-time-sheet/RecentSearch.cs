using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Linq;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private Action openRecentSearch, closeRecentSearch, refreshRecentCards;
        private RecentQuery recentSearch;
        private bool exerciseRecentMotion;

        private static Color InterpolateColor(Color start, Color end, float amount) =>
            Color.FromArgb((int)(start.R + (end.R - start.R) * amount),
                (int)(start.G + (end.G - start.G) * amount), (int)(start.B + (end.B - start.B) * amount));

        private sealed class RecentQuery : TextBox
        {
            internal bool Composing;
            internal SearchCapsule Shell;
            protected override void WndProc(ref Message message)
            {
                if (message.Msg == 0x010d) Composing = true;
                if (message.Msg == 0x010e) Composing = false;
                base.WndProc(ref message);
            }
        }

        private sealed class SearchCapsule : Panel
        {
            private Bitmap pixels;
            private GraphicsPath outline;
            private const int ExtendedStyle = -20;
            private const int LayeredStyle = 0x80000;
            private bool layered, useAlpha = true;
            private int spread;
            internal Rectangle Face { get; private set; }
            internal Rectangle ClearArea { get; set; }
            internal Action Activate, Clear;
            internal Action<Graphics> DrawFace;
            internal int AlphaFrames { get; private set; }
            internal bool Hovering { get; private set; }
            internal bool ShowKeyboardFocus => ShowFocusCues;

            internal SearchCapsule()
            {
                SetStyle(ControlStyles.Selectable | ControlStyles.OptimizedDoubleBuffer, true);
                TabStop = true;
                AccessibleRole = AccessibleRole.PushButton;
                AccessibleName = "搜索最近项目";
            }

            protected override CreateParams CreateParams
            {
                get
                {
                    var parameters = base.CreateParams;
                    if (layered && IsHandleCreated) parameters.ExStyle |= LayeredStyle;
                    return parameters;
                }
            }

            internal void Place(Rectangle bounds, Rectangle face, int padding)
            {
                if (Face != face || outline == null)
                {
                    outline?.Dispose();
                    Face = face;
                    outline = AquaPaint.RoundedFace(face, face.Height);
                    if (!useAlpha) SetRecentRegion(this, outline);
                }
                spread = padding;
                Bounds = bounds;
            }

            internal void Render()
            {
                if (Face.Width < 2 || Face.Height < 2 || DrawFace == null || IsDisposed) return;
                if (!useAlpha) { Invalidate(); return; }
                // Create an ordinary child first. Some window configurations
                // reject WS_EX_LAYERED during CreateWindowEx.
                var window = Handle;
                if (!layered && !SetLayeredStyle(window, true))
                {
                    UseOrdinaryPainting();
                    return;
                }
                layered = true;
                if (pixels == null || pixels.Size != ClientSize)
                {
                    pixels?.Dispose();
                    pixels = new Bitmap(ClientSize.Width, ClientSize.Height, PixelFormat.Format32bppPArgb);
                }
                using (var g = Graphics.FromImage(pixels))
                {
                    g.Clear(Color.Transparent);
                    g.SmoothingMode = SmoothingMode.AntiAlias;
                    for (int i = spread - 1; i > 0; i--)
                    {
                        var shadow = Rectangle.Inflate(Face, i, i);
                        shadow.Offset(0, 1);
                        using (var path = AquaPaint.RoundedFace(shadow, shadow.Height))
                        using (var ink = new SolidBrush(Color.FromArgb(i == 1 ? 14 : 5, Color.Black)))
                            g.FillPath(ink, path);
                    }
                    DrawFace(g);
                }
                if (RecentNative.Overlay(window, pixels)) { AlphaFrames++; return; }
                UseOrdinaryPainting();
            }

            private void UseOrdinaryPainting()
            {
                useAlpha = false;
                bool hadLayeredStyle = layered;
                layered = false;
                pixels?.Dispose();
                pixels = null;
                if (hadLayeredStyle && !SetLayeredStyle(Handle, false)) RecreateHandle();
                SetRecentRegion(this, outline);
                Invalidate();
            }

            private static bool SetLayeredStyle(IntPtr window, bool enabled)
            {
                int style = GetWindowLong(window, ExtendedStyle);
                SetWindowLong(window, ExtendedStyle, enabled ? style | LayeredStyle : style & ~LayeredStyle);
                return ((GetWindowLong(window, ExtendedStyle) & LayeredStyle) != 0) == enabled;
            }

            [DllImport("user32.dll", EntryPoint = "GetWindowLongW")]
            private static extern int GetWindowLong(IntPtr window, int index);

            [DllImport("user32.dll", EntryPoint = "SetWindowLongW")]
            private static extern int SetWindowLong(IntPtr window, int index, int value);

            protected override void OnHandleDestroyed(EventArgs e)
            {
                layered = false;
                base.OnHandleDestroyed(e);
            }

            internal void PaintSnapshot(Graphics graphics, Point position)
            {
                if (pixels != null) { graphics.DrawImageUnscaled(pixels, position); return; }
                var state = graphics.Save();
                graphics.TranslateTransform(position.X, position.Y);
                DrawFace?.Invoke(graphics);
                graphics.Restore(state);
            }

            protected override void OnPaintBackground(PaintEventArgs e) { }

            protected override void OnPaint(PaintEventArgs e)
            {
                if (!layered) DrawFace?.Invoke(e.Graphics);
            }

            protected override void WndProc(ref Message message)
            {
                base.WndProc(ref message);
                if (message.Msg != 0x0084 || outline == null) return;
                long packed = message.LParam.ToInt64();
                if (!outline.IsVisible(PointToClient(new Point((short)packed, (short)(packed >> 16)))))
                    message.Result = new IntPtr(-1); // HTTRANSPARENT
            }

            protected override void Dispose(bool disposing)
            {
                if (disposing) { pixels?.Dispose(); outline?.Dispose(); }
                base.Dispose(disposing);
            }

            internal void ActivateAt(Point point)
            {
                if (ClearArea.Contains(point)) Clear();
                else Activate();
            }

            protected override void OnMouseUp(MouseEventArgs e)
            {
                base.OnMouseUp(e);
                if (e.Button == MouseButtons.Left && outline != null && outline.IsVisible(e.Location)) ActivateAt(e.Location);
            }

            protected override void OnMouseEnter(EventArgs e)
            { base.OnMouseEnter(e); Hovering = true; Render(); }

            protected override void OnMouseLeave(EventArgs e)
            { base.OnMouseLeave(e); Hovering = false; Render(); }

            protected override void OnKeyDown(KeyEventArgs e)
            {
                base.OnKeyDown(e);
                if (e.KeyCode == Keys.Enter || e.KeyCode == Keys.Space) { e.Handled = true; Activate(); }
            }

            protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Render(); }
            protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Render(); }
        }

        private sealed class RecentInput : IMessageFilter
        {
            internal Control Surface, Memo, Search, Empty;
            internal Action<int> Wheel;
            internal Action ExitSearch;

            public bool PreFilterMessage(ref Message message)
            {
                if (message.Msg != 0x020a && message.Msg != 0x0201) return false;
                var source = Control.FromChildHandle(message.HWnd);
                if (source == null || source.FindForm() != Surface.FindForm()) return false;
                long packed = message.LParam.ToInt64();
                var point = new Point((short)packed, (short)(packed >> 16));
                if (message.Msg == 0x0201)
                {
                    if (Search.Visible && IsBlank(source)) ExitSearch();
                    return false;
                }
                if (!Surface.RectangleToScreen(Surface.ClientRectangle).Contains(point) ||
                    Memo.RectangleToScreen(Memo.ClientRectangle).Contains(point)) return false;
                Wheel((short)(message.WParam.ToInt64() >> 16));
                return true;
            }

            private bool IsBlank(Control source)
            {
                if (source == Empty || source == Surface || source is RecentEyes) return true;
                if (!(source is Panel)) return false;
                for (Control container = source; container != null; container = container.Parent)
                {
                    if (container == Memo || container == Search || Equals(container.Tag, "recent-card")) return false;
                    if (container == Surface) return true;
                }
                return false;
            }
        }

        private static void SetRecentRegion(Control control, GraphicsPath shape)
        {
            var previous = control.Region;
            control.Region = new Region(shape);
            previous?.Dispose();
        }

        private void InstallRecentSearch(Panel host, RecentViewport surface, Control memo, Func<string,int> render)
        {
            int unit = Math.Max(28, surface.Px(30));
            int inset = Math.Max(8, unit / 2);
            int spread = Math.Max(3, surface.Px(5));
            var field = new SearchCapsule { BackColor = host.BackColor, Tag = "recent-search-field" };
            var query = new RecentQuery { BorderStyle = BorderStyle.None, AccessibleName = "搜索最近项目",
                Visible = false, Shell = field };
            recentSearch = query;
            var empty = new Label { Visible = false, Text = "未找到匹配的项目", TextAlign = ContentAlignment.MiddleCenter };
            var bar = new SheetScroll(true);
            host.Controls.AddRange(new Control[] { empty, field, query, bar });
            float progress = 0, from = 0;
            int previousY = 0, remainder = 0;
            bool syncing = false, expanded = false;
            var clock = new Stopwatch();
            var animation = new Timer { Interval = 15 };
            Rectangle appliedSize = Rectangle.Empty;
            float appliedProgress = -1;
            AquaTheme appliedTheme = null;
            int clearWidth = surface.Px(13);
            Action arrangeSearch = () => {
                int right = host.ClientSize.Width - surface.Rail - inset;
                int top = host.ClientSize.Height - inset - unit;
                int finalWidth = Math.Max(unit * 3, Math.Min(right - inset, unit * 7));
                int currentWidth = unit + (int)Math.Round((finalWidth - unit) * progress);
                var bounds = new Rectangle(right - finalWidth - spread, top - spread, finalWidth + 2 * spread, unit + 2 * spread);
                var face = Rectangle.Inflate(new Rectangle(spread + finalWidth - currentWidth, spread, currentWidth, unit), -2, -2);
                int clearX = face.Right + 2 - clearWidth - inset;
                bool showClear = expanded && progress == 1 && query.TextLength != 0;
                var clear = showClear ? new Rectangle(clearX - 3, spread + (unit - clearWidth)/2 - 3,
                    clearWidth + 6, clearWidth + 6) : Rectangle.Empty;
                var theme = AquaTheme.For(host);
                if (bounds == appliedSize && progress == appliedProgress && theme == appliedTheme && clear == field.ClearArea) return;
                appliedSize = bounds;
                appliedProgress = progress;
                appliedTheme = theme;
                field.Place(bounds, face, spread);
                field.ClearArea = clear;
                field.Render();
                int textTop = top + (unit - query.PreferredHeight)/2;
                int width = Math.Max(1, currentWidth - unit * 2 - surface.Px(3));
                // The EDIT keeps its native input and IME during animation, outside
                // the viewport until the plate has reached its final geometry.
                query.SetBounds(expanded && progress == 1 ? right - currentWidth + unit : host.ClientSize.Width,
                    textTop, width, query.PreferredHeight);
            };
            Action arrangeScrollbar = () => {
                if (syncing || host.IsDisposed || host.Disposing) return;
                syncing = true;
                try
                {
                    bar.Visible = surface.Last > 0;
                    int page = Math.Max(1, surface.ClientSize.Height);
                    if (bar.Last != surface.Last || bar.LargeChange != page) bar.SetRange(surface.Extent, page);
                    if (bar.Value != surface.Offset) bar.Value = surface.Offset;
                }
                finally { syncing = false; }
            };
            Action arrange = () => {
                int w = surface.Rail;
                bar.SetBounds(host.ClientSize.Width - w, 0, w, host.ClientSize.Height);
                empty.SetBounds(0, (host.ClientSize.Height - unit)/2, Math.Max(0, host.ClientSize.Width - w), unit);
                var theme = AquaTheme.For(host);
                empty.BackColor = surface.BackColor;
                empty.ForeColor = theme.Muted;
                query.BackColor = theme.Input;
                query.ForeColor = theme.Text;
                arrangeSearch();
                arrangeScrollbar();
            };
            Action advance = () => {
                float target = expanded ? 1 : 0;
                float duration = 200f * Math.Max(.20f,Math.Abs(target - from));
                float t = Math.Min(1,clock.ElapsedMilliseconds / duration);
                progress = from + (target - from) * t*t*(3 - 2*t);
                if (t == 1)
                {
                    progress = target;
                    animation.Stop();
                    if (!expanded) query.Hide();
                }
            };
            animation.Tick += delegate { advance(); arrangeSearch(); };
            Action animate = () => {
                from = progress;
                clock.Restart();
                if ((!exerciseRecentMotion && testMode) || (!testMode && !SystemInformation.IsMenuAnimationEnabled))
                {
                    progress = expanded ? 1 : 0;
                    if (!expanded) query.Hide();
                }
                else animation.Start();
                arrangeSearch();
            };
            surface.ViewChanged += (_, __) => arrangeScrollbar();
            host.SizeChanged += (_, __) => arrange();
            surface.BackColorChanged += (_, __) => arrange();
            bar.ValueChanged += (_, __) => { if (!syncing) surface.ScrollTo(bar.Value); };
            string closingText = "";
            field.DrawFace = graphics => {
                var theme = AquaTheme.For(host);
                var r = field.Face;
                if (r.Width < 2 || r.Height < 2) return;
                Color neutral = theme.Input;
                // Cheetah's recessed entry uses a shaded rim and a quiet, flat
                // center. Preserve that center for the native EDIT and bend the
                // rim around the pill with the same contour used by the face.
                var faceEdge = field.Focused || query.Focused
                    ? InterpolateColor(theme.Edge, theme.Text, field.ShowKeyboardFocus ? .16f : 0) : theme.Edge;
                float flatTop = Math.Max(.08f, (r.Height - query.PreferredHeight - 2f) / (2 * r.Height));
                var top = InterpolateColor(theme.Button[0], InterpolateColor(neutral, theme.Edge, .35f), progress);
                var shoulder = InterpolateColor(theme.Button[1], InterpolateColor(neutral, theme.Edge, .13f), progress);
                if (field.Hovering && progress == 0) shoulder = ControlPaint.Light(shoulder, .08f);
                using (var shape = AquaPaint.RoundedFace(r, r.Height))
                using (var fill = new LinearGradientBrush(r, top, neutral, 90f))
                using (var edge = new Pen(faceEdge))
                {
                    graphics.SmoothingMode = SmoothingMode.AntiAlias;
                    fill.WrapMode = WrapMode.TileFlipXY;
                    fill.InterpolationColors = new ColorBlend {
                        Positions = new[] { 0f, .40f * (1 - progress) + flatTop * .42f * progress,
                            .51f * (1 - progress) + flatTop * progress, .77f * (1 - progress) + (1 - flatTop) * progress, 1f },
                        Colors = new[] { top, shoulder, InterpolateColor(theme.Button[2], neutral, progress),
                            InterpolateColor(theme.Button[3], neutral, progress),
                            InterpolateColor(theme.Button[4], InterpolateColor(neutral, theme.IsDark ? theme.Text : theme.Edge, .08f), progress) }
                    };
                    graphics.FillPath(fill, shape);
                    graphics.DrawPath(edge, shape);
                }
                int side = surface.Px(16);
                float blend = progress * progress * (3 - 2 * progress);
                float iconX = r.Left + r.Width / 2f + (unit/2f - 2 - r.Width/2f) * blend;
                AquaMenu.PaintIcon(graphics, IconImage("search"),
                    new Rectangle((int)Math.Round(iconX - side/2f), r.Top + (r.Height-side)/2, side, side), theme, false, true);
                if (progress > .18f && progress < 1)
                {
                    string value = expanded ? query.Text : closingText;
                    string text = value.Length > 0 ? value : "搜索最近项目";
                    Color ink = value.Length > 0 ? theme.Text : theme.Muted;
                    float fade = (progress - .18f) / .82f;
                    int alpha = (int)(255 * fade * fade * (3 - 2 * fade));
                    var label = new RectangleF(r.Left + unit - 2, r.Top, Math.Max(0, r.Width - unit - inset), r.Height);
                    using (var format = new StringFormat { LineAlignment = StringAlignment.Center, FormatFlags = StringFormatFlags.NoWrap })
                    using (var brush = new SolidBrush(Color.FromArgb(alpha, ink)))
                        graphics.DrawString(text, query.Font, brush, label, format);
                }
                if (!field.ClearArea.IsEmpty)
                {
                    var area = field.ClearArea;
                    float x = area.X + area.Width / 2f, y = area.Y + area.Height / 2f;
                    float arm = Math.Max(2,clearWidth / 5f);
                    using (var ink = new Pen(theme.Muted,Math.Max(1,surface.DpiScale)))
                    {
                        graphics.DrawLine(ink,x-arm,y-arm,x+arm,y+arm);
                        graphics.DrawLine(ink,x-arm,y+arm,x+arm,y-arm);
                    }
                }
            };
            query.GotFocus += (_, __) => field.Render();
            query.LostFocus += (_, __) => field.Render();

            var input = new RecentInput { Surface = surface, Memo = memo, Search = field, Empty = empty };
            openRecentSearch = () => {
                if (!expanded)
                {
                    if (!animation.Enabled) previousY = surface.Offset;
                    expanded = true;
                    query.Show();
                    query.BringToFront();
                    animate();
                }
                NativeMethodsCue(query.Handle);
                query.Focus(); query.SelectAll();
            };
            closeRecentSearch = () => {
                if (!expanded) return;
                closingText = query.Text;
                expanded = false;
                query.Hide();
                query.Clear();
                empty.Hide();
                surface.ScrollTo(previousY);
                field.Focus();
                animate();
            };
            input.ExitSearch = closeRecentSearch;
            input.Wheel = delta => {
                remainder += delta;
                int ticks = remainder / 120;
                remainder %= 120;
                int lines = SystemInformation.MouseWheelScrollLines;
                surface.ScrollTo(surface.Offset - ticks * (lines < 0 ? surface.Height : lines * Font.Height));
            };
            Application.AddMessageFilter(input);
            host.Disposed += (_, __) => {
                Application.RemoveMessageFilter(input);
                animation.Dispose();
            };
            field.Activate = () => openRecentSearch();
            field.Clear = () => { query.Clear(); query.Focus(); };
            query.TextChanged += (_, __) => {
                empty.Visible = render(query.Text.Trim()) == 0 && query.TextLength != 0;
                surface.ScrollTo(0);
                arrangeSearch();
                if (expanded) NativeMethodsCue(query.Handle);
            };
            toolTips.SetToolTip(field,"搜索最近项目（Ctrl+F）");
            foreach (var control in new Control[] { empty, field, query, bar }) control.BringToFront();
            host.AllowDrop = surface.AllowDrop = true;
            DragEventHandler dragEnter = (_, e) => e.Effect = DroppedSheet(e.Data) == null ? DragDropEffects.None : DragDropEffects.Copy;
            DragEventHandler drop = (_, e) => {
                string file = DroppedSheet(e.Data);
                if (file != null) RunAction(() => { if (ResolveUnsaved()) OpenSheetFile(file); });
            };
            host.DragEnter += dragEnter; surface.DragEnter += dragEnter;
            host.DragDrop += drop; surface.DragDrop += drop;
            arrange();
        }

        [System.Runtime.InteropServices.DllImport("user32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode, EntryPoint="SendMessageW")]
        private static extern IntPtr SendRecentCue(IntPtr handle, int message, IntPtr showFocused, string text);
        private static void NativeMethodsCue(IntPtr handle) => SendRecentCue(handle, 0x1501, new IntPtr(1), "搜索最近项目");

        private static string DroppedSheet(IDataObject data)
        {
            var files = data?.GetData(DataFormats.FileDrop) as string[];
            if (files == null || files.Length != 1 || !File.Exists(files[0])) return null;
            string ext = Path.GetExtension(files[0]);
            return ext.Equals(".sxf", StringComparison.OrdinalIgnoreCase) || ext.Equals(".json", StringComparison.OrdinalIgnoreCase)
                ? files[0] : null;
        }
    }
}
