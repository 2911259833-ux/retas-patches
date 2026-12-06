using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Windows.Forms;
using Microsoft.Win32;

namespace AdvancedTimeSheet
{
    // The five-stop gel and separate specular cap are adapted from Igor Duca's Aqua button.
    internal static class AquaPaint
    {
        internal static readonly Color Edge = Color.FromArgb(146, 158, 169);
        internal static readonly Color Ice = Color.FromArgb(0, 133, 151);
        internal static readonly Color Selection = Color.FromArgb(194, 229, 241);

        internal static GraphicsPath RoundedFace(Rectangle bounds, int diameter = 9)
        {
            var path = new GraphicsPath();
            int d = Math.Max(1, Math.Min(diameter, Math.Min(bounds.Height, bounds.Width)));
            path.AddArc(bounds.X, bounds.Y, d, d, 180, 90);
            path.AddArc(bounds.Right - d, bounds.Y, d, d, 270, 90);
            path.AddArc(bounds.Right - d, bounds.Bottom - d, d, d, 0, 90);
            path.AddArc(bounds.X, bounds.Bottom - d, d, d, 90, 90);
            path.CloseFigure();
            return path;
        }

        internal static void PaintThumb(Graphics graphics, Rectangle bounds, bool vertical, bool hot, bool dragging)
        {
            if (bounds.Width < 3 || bounds.Height < 3) return;
            int diameter = Math.Min(bounds.Width, bounds.Height);
            using (var path = RoundedFace(Rectangle.Inflate(bounds,-1,-1), diameter))
            using (var gradient = new LinearGradientBrush(bounds, Color.LightBlue, Color.CornflowerBlue, vertical ? 0 : 90))
            using (var border = new Pen(Color.FromArgb(71, 132, 180)))
            {
                var colors = new[] { Color.FromArgb(185,220,255), Color.FromArgb(108,176,247),
                    Color.FromArgb(47,125,224), Color.FromArgb(77,156,242), Color.FromArgb(159,215,255) };
                if (dragging || hot)
                    for (int i = 0; i < colors.Length; i++)
                        colors[i] = dragging ? ControlPaint.Dark(colors[i], .07f) : ControlPaint.Light(colors[i], .12f);
                gradient.InterpolationColors = new ColorBlend { Positions = new[] {0f,.42f,.50f,.78f,1f}, Colors = colors };
                graphics.FillPath(gradient,path);
                graphics.DrawPath(border,path);
            }
            var highlight = Rectangle.Inflate(bounds,-3,-3);
            if (highlight.Width < 2 || highlight.Height < 2) return;
            if (vertical) highlight.Width = Math.Max(2, highlight.Width / 2);
            else highlight.Height = Math.Max(2, highlight.Height / 2);
            using (var path = RoundedFace(highlight))
            using (var shine = new LinearGradientBrush(highlight, Color.FromArgb(222,Color.White),
                Color.FromArgb(18,Color.White), vertical ? 0 : 90))
                graphics.FillPath(shine,path);
        }

        internal static void Gel(Graphics graphics, Rectangle bounds, bool blue, bool hover, bool pressed, bool enabled, int segment = 0)
        {
            if (bounds.Width < 10 || bounds.Height < 9) return;
            var state = graphics.Save();
            graphics.SmoothingMode = SmoothingMode.AntiAlias;
            var body = Rectangle.Inflate(bounds, -2, -2);
            if (segment == 1) body.Width += 3;
            if (segment == 2) { body.X -= 3; body.Width += 3; }
            if (pressed && segment == 0) body.Offset(0, 1);
            var shadow = body;
            shadow.Offset(0, 2);
            using (var path = RoundedFace(shadow))
            using (var brush = new SolidBrush(Color.FromArgb(34, 37, 62, 86)))
                graphics.FillPath(brush, path);

            Color[] colors = blue && enabled
                ? new[] { Color.FromArgb(240, 249, 255), Color.FromArgb(222, 238, 249),
                    Color.FromArgb(193, 219, 240), Color.FromArgb(201, 225, 243), Color.FromArgb(223, 240, 250) }
                : new[] { Color.White, Color.FromArgb(234, 238, 241),
                    Color.FromArgb(209, 216, 221), Color.FromArgb(225, 229, 232), Color.FromArgb(245, 247, 249) };
            if (hover || pressed)
                for (int i = 0; i < colors.Length; i++)
                    colors[i] = pressed ? ControlPaint.Dark(colors[i], 0.08f) : ControlPaint.Light(colors[i], 0.14f);
            using (var path = RoundedFace(body))
            using (var brush = new LinearGradientBrush(body, colors[0], colors[4], 90f))
            using (var rim = new Pen(blue && enabled ? Color.FromArgb(45, 154, 178) : Edge))
            {
                brush.InterpolationColors = new ColorBlend {
                    Positions = new[] { 0f, .42f, .51f, .78f, 1f }, Colors = colors
                };
                graphics.FillPath(brush, path);
                graphics.DrawPath(rim, path);
            }
            var cap = Rectangle.Inflate(body, -Math.Max(3, body.Width * 7 / 100), 0);
            cap.Y += 2;
            cap.Height = Math.Max(3, body.Height * 46 / 100);
            using (var path = RoundedFace(cap))
            using (var brush = new LinearGradientBrush(cap,
                Color.FromArgb(blue && enabled ? 145 : 110, Color.White), Color.FromArgb(7, Color.White), 90f))
                graphics.FillPath(brush, path);
            graphics.Restore(state);
        }
    }

    internal sealed class MetalPanel : FlowLayoutPanel
    {
        internal MetalPanel(bool surface = true)
        {
            Tag = surface ? "metal" : "metal-part";
            BackColor = Color.FromArgb(227,233,239);
            DoubleBuffered = true; ResizeRedraw = true;
        }
        protected override void OnPaintBackground(PaintEventArgs e) { Editor.PaintMetal(this,e); }
    }

    internal sealed class MetalLabel : Label
    {
        protected override void OnPaintBackground(PaintEventArgs e) { Editor.PaintMetal(this,e); }
    }

    // Shape, tint and specular cap adapted from Aqua's window.tsx TrafficLights.
    internal sealed class MetalCaptionButton : Button
    {
        private readonly Color rim, light, tint;
        private bool hover, down;

        internal MetalCaptionButton(Color rim, Color light, Color tint)
        {
            this.rim = rim; this.light = light; this.tint = tint;
            FlatStyle = FlatStyle.Flat;
            TabStop = false;
            SetStyle(ControlStyles.Opaque | ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw,true);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Editor.PaintMetal(this,e);
            int diameter = Math.Max(4, Math.Min(Width,Height) * 7 / 10);
            var face = new Rectangle((Width-diameter)/2,(Height-diameter)/2,diameter,diameter);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using (var outline = new GraphicsPath())
            {
                outline.AddEllipse(face);
                using (var fill = new PathGradientBrush(outline))
                using (var border = new Pen(rim))
                {
                    fill.CenterPoint = new PointF(face.X + diameter*.5f,face.Y + diameter*.3f);
                    fill.CenterColor = hover ? ControlPaint.Light(light,.22f) : light;
                    fill.SurroundColors = new[] {down ? ControlPaint.Dark(tint,.12f) : tint};
                    e.Graphics.FillPath(fill,outline);
                    e.Graphics.DrawPath(border,outline);
                }
            }
            var cap = new Rectangle(face.X + diameter/4,face.Y+1,Math.Max(2,diameter/2),Math.Max(2,diameter/3));
            using (var shine = new LinearGradientBrush(cap,Color.FromArgb(220,Color.White),Color.FromArgb(26,Color.White),90f))
                e.Graphics.FillEllipse(shine,cap);
        }

        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); hover = true; Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover = false; Invalidate(); }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); down = e.Button == MouseButtons.Left; Invalidate(); }
        protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); down = false; Invalidate(); }
        protected override void OnMouseCaptureChanged(EventArgs e) { base.OnMouseCaptureChanged(e); down = false; Invalidate(); }
    }

    internal class AquaButton : Button
    {
        internal bool primary;
        internal int Segment;
        private bool over, down;
        internal AquaButton(string text, int width, bool primary = false)
        {
            this.primary = primary;
            Text = text;
            Size = new Size(width, 27);
            Margin = new Padding(2, 0, 3, 1);
            FlatStyle = FlatStyle.Flat;
            BackColor = Color.FromArgb(227,233,239);
            SetStyle(ControlStyles.Opaque | ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Editor.PaintMetal(this,e);
            if (Segment == 0) AquaPaint.Gel(e.Graphics, ClientRectangle, primary, over, down, Enabled);
            else if (Parent != null && Parent.Controls.Count == 2)
            {
                var left = Parent.Controls[0].Bounds;
                var right = Parent.Controls[1].Bounds;
                left.Offset(-Left,-Top); right.Offset(-Left,-Top);
                AquaMenu.PaintPair(e.Graphics,left,right,primary ? Segment : 0, over || down);
            }
            if (Focused && ShowFocusCues)
                ControlPaint.DrawFocusRectangle(e.Graphics, Rectangle.Inflate(ClientRectangle, -4, -4),
                    AquaPaint.Ice, Color.Black);
            if (Image != null)
            {
                int side = Math.Min(Height - 4, (int)Math.Round(16 * e.Graphics.DpiX / 96));
                e.Graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
                e.Graphics.DrawImage(Image, new Rectangle((Width - side) / 2, (Height - side) / 2, side, side));
                return;
            }
            using (var face = new Font(Font, primary ? FontStyle.Bold : FontStyle.Regular))
                TextRenderer.DrawText(e.Graphics, Text, face, ClientRectangle,
                    Enabled ? Color.Black : Color.DarkGray,
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        }

        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); over = true; Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); over = false; Invalidate(); }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); down = true; Invalidate(); }
        protected override void OnMouseUp(MouseEventArgs e) { down = false; Invalidate(); base.OnMouseUp(e); }
        protected override void OnMouseCaptureChanged(EventArgs e) { base.OnMouseCaptureChanged(e); down = false; Invalidate(); }
    }

    internal sealed class AquaNumber : UserControl
    {
        private readonly TextBox edit = new TextBox {
            BorderStyle = BorderStyle.None, TextAlign = HorizontalAlignment.Center,
            BackColor = Color.White, MaxLength = 9
        };
        private int value;
        internal int Minimum { get; set; }
        internal int Maximum { get; set; }
        internal int Value {
            get {
                int number;
                return int.TryParse(edit.Text,out number) && number >= Minimum && number <= Maximum ? number : value;
            }
            set { this.value = value; edit.Text = value.ToString(); }
        }
        public override string Text { get { return edit.Text; } set { edit.Text = value; } }
        internal new bool Focus() { return edit.Focus(); }
        internal void Select(int start, int length) { edit.Select(start,length); }

        internal AquaNumber()
        {
            BackColor = Color.White;
            Height = 26;
            TabStop = false;
            Controls.Add(edit);
            edit.TextChanged += delegate { OnTextChanged(EventArgs.Empty); };
            edit.GotFocus += delegate { Invalidate(); };
            edit.LostFocus += delegate { Invalidate(); };
            edit.KeyDown += (_, e) => OnKeyDown(e);
        }

        protected override void OnLayout(LayoutEventArgs e)
        {
            base.OnLayout(e);
            edit.SetBounds(4, Math.Max(1,(ClientSize.Height-edit.PreferredHeight)/2),
                Math.Max(1,ClientSize.Width-8),edit.PreferredHeight);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            var border = ContainsFocus ? Color.FromArgb(39,123,220) : Color.FromArgb(142,154,168);
            ControlPaint.DrawBorder(e.Graphics,ClientRectangle,border,ButtonBorderStyle.Solid);
            if (ContainsFocus) ControlPaint.DrawBorder(e.Graphics,Rectangle.Inflate(ClientRectangle,-1,-1),
                Color.FromArgb(178,216,252),ButtonBorderStyle.Solid);
        }
    }

    internal sealed class AquaChoice : AquaButton
    {
        internal readonly string[] Items;
        internal readonly ContextMenuStrip Popup = new ContextMenuStrip { Renderer = new AquaMenu(), Opacity = .97 };
        private int index;
        private int? triggerDismissedAt;
        internal int SelectedIndex {
            get { return index; }
            set { index = value; Text = Items[index]; }
        }
        internal event EventHandler SelectionChangeCommitted;
        internal AquaChoice(int width, params string[] options) : base(options[0], width)
        {
            Items = options;
            Popup.ShowImageMargin = false;
            Popup.ShowCheckMargin = true;
            for (int i = 0; i < options.Length; i++)
            {
                if (i == options.Length - 1) Popup.Items.Add(new ToolStripSeparator());
                int selected = i;
                var item = new ToolStripMenuItem(options[i]) { Tag = i };
                item.Click += delegate {
                    SelectedIndex = selected;
                    SelectionChangeCommitted?.Invoke(this, EventArgs.Empty);
                    Text = Items[index];
                };
                Popup.Items.Add(item);
            }
            Popup.Opening += delegate {
                foreach (ToolStripItem entry in Popup.Items)
                    if (entry is ToolStripMenuItem item) {
                        int i = (int)item.Tag;
                        item.Text = Items[i];
                        item.Checked = i == index;
                    }
            };
            Popup.Closed += (_, e) => {
                if (e.CloseReason != ToolStripDropDownCloseReason.AppClicked ||
                    !ClientRectangle.Contains(PointToClient(Cursor.Position))) return;
                triggerDismissedAt = Environment.TickCount;
            };
            Click += delegate {
                int? dismissedAt = triggerDismissedAt;
                triggerDismissedAt = null;
                if (dismissedAt.HasValue && unchecked(Environment.TickCount - dismissedAt.Value) <= SystemInformation.DoubleClickTime)
                    return;
                if (Popup.Visible) Popup.Close();
                else Popup.Show(this, new Point(0, Height));
            };
            Disposed += delegate { Popup.Dispose(); };
        }
    }

    internal sealed class AquaCheck : CheckBox
    {
        private bool hover;
        internal AquaCheck()
        {
            FlatStyle = FlatStyle.Flat;
            BackColor = Color.FromArgb(227,233,239);
            SetStyle(ControlStyles.UserPaint | ControlStyles.Opaque | ControlStyles.AllPaintingInWmPaint |
                ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
        }

        public override Size GetPreferredSize(Size proposedSize)
        {
            var textSize = TextRenderer.MeasureText(Text,Font,Size.Empty,TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
            int glyph = Font.Height;
            return new Size(glyph + 7 + textSize.Width + 4, Math.Max(textSize.Height + 9, glyph + 8));
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Editor.PaintMetal(this,e);
            int size = Math.Min(Height - 4, Font.Height);
            var square = new Rectangle(0, (Height - size) / 2, size, size);
            AquaPaint.Gel(e.Graphics, square, Checked, hover, false, Enabled);
            if (Checked)
                TextRenderer.DrawText(e.Graphics, "✓", Font, square, Color.Black,
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            var label = new Rectangle(size + 7, 0, Width - size - 7, Height);
            TextRenderer.DrawText(e.Graphics, Text, Font, label, Enabled ? Color.Black : Color.Gray,
                TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding | TextFormatFlags.SingleLine);
            if (Focused && ShowFocusCues) ControlPaint.DrawFocusRectangle(e.Graphics, label);
        }

        protected override void OnCheckedChanged(EventArgs e) { base.OnCheckedChanged(e); Invalidate(); }
        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); hover = true; Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover = false; Invalidate(); }

        internal void ExerciseHover(bool enter)
        {
            if (enter) OnMouseEnter(EventArgs.Empty);
            else OnMouseLeave(EventArgs.Empty);
            Update();
        }
    }

    internal sealed class AquaMenu : ToolStripProfessionalRenderer
    {
        private sealed class Palette : ProfessionalColorTable
        {
            public override Color ToolStripDropDownBackground { get { return Color.FromArgb(249, 250, 252); } }
            public override Color MenuBorder { get { return AquaPaint.Edge; } }
            public override Color MenuItemBorder { get { return AquaPaint.Edge; } }
            public override Color ImageMarginGradientBegin { get { return ToolStripDropDownBackground; } }
            public override Color ImageMarginGradientMiddle { get { return ToolStripDropDownBackground; } }
            public override Color ImageMarginGradientEnd { get { return ToolStripDropDownBackground; } }
            public override Color SeparatorDark { get { return AquaPaint.Edge; } }
        }

        public AquaMenu() : base(new Palette()) { RoundedEdges = false; }
        // Aqua tabs.tsx uses a shared capsule, a one-pixel seam and a second
        // gel gradient for the selected segment. Each child clips the same face.
        internal static void PaintPair(Graphics graphics, Rectangle left, Rectangle right,
            int selected = 0, bool hot = false)
        {
            var bounds = Rectangle.Union(left,right);
            AquaPaint.Gel(graphics,bounds,false,false,false,true);
            var face = Rectangle.Inflate(bounds,-2,-2);
            if (face.Width < 8 || face.Height < 8) return;
            if (selected != 0)
            {
                var state = graphics.Save();
                using (var border = AquaPaint.RoundedFace(Rectangle.Inflate(face,-1,-1)))
                {
                    graphics.SetClip(border, CombineMode.Intersect);
                    graphics.SetClip(selected == 1 ? left : right, CombineMode.Intersect);
                    using (var sheen = new LinearGradientBrush(face,Color.White,Color.LightBlue,90f))
                    {
                        sheen.InterpolationColors = new ColorBlend {
                            Positions = new[] {0f,.42f,.50f,1f},
                            Colors = new[] {Color.FromArgb(223,244,255),
                                Color.FromArgb(hot ? 171 : 151,213,247),
                                Color.FromArgb(100,174,228),Color.FromArgb(189,229,251)}
                        };
                        graphics.FillRectangle(sheen,face);
                    }
                }
                graphics.Restore(state);
            }
            using (var seam = new Pen(Color.FromArgb(151,169,185)))
                graphics.DrawLine(seam,right.Left,bounds.Top+3,right.Left,bounds.Bottom-3);
        }

        protected override void OnRenderToolStripBorder(ToolStripRenderEventArgs e)
        {
            if (e.ToolStrip is ToolStripDropDown) base.OnRenderToolStripBorder(e);
        }
        protected override void OnRenderToolStripBackground(ToolStripRenderEventArgs e)
        {
            if (e.ToolStrip is ToolStripDropDown) { base.OnRenderToolStripBackground(e); return; }
            if (Equals(e.ToolStrip.Tag,"commands"))
            {
                Editor.PaintMetal(e.ToolStrip,new PaintEventArgs(e.Graphics,e.AffectedBounds));
                var left = e.ToolStrip.Items["undo"]; var right = e.ToolStrip.Items["redo"];
                if (left != null && right != null)
                    PaintPair(e.Graphics,left.Bounds,right.Bounds);
                return;
            }
            if (e.ToolStrip.BackColor == Color.Transparent || Equals(e.ToolStrip.Tag,"navigation")) return;
            var area = e.AffectedBounds;
            if (area.Width <= 0 || area.Height <= 0) return;
            using (var brush = new LinearGradientBrush(area,ControlPaint.LightLight(e.ToolStrip.BackColor),
                e.ToolStrip.BackColor,90f)) e.Graphics.FillRectangle(brush,area);
        }

        protected override void OnRenderItemCheck(ToolStripItemImageRenderEventArgs e)
        {
            var bounds = e.ImageRectangle;
            using (var pen = new Pen(e.Item.Selected ? Color.White : Color.FromArgb(37,45,53), 2))
            {
                e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
                e.Graphics.DrawLines(pen,new[] {new Point(bounds.Left+2,bounds.Top+bounds.Height/2),
                    new Point(bounds.Left+bounds.Width/3,bounds.Bottom-4),new Point(bounds.Right-2,bounds.Top+3)});
            }
        }
        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
        {
            e.TextColor = e.Item.Enabled ? (e.Item.Selected && e.ToolStrip is ToolStripDropDown ? Color.White : Color.FromArgb(34, 44, 53)) : Color.Gray;
            base.OnRenderItemText(e);
        }
        protected override void OnRenderMenuItemBackground(ToolStripItemRenderEventArgs e)
        {
            if (!e.Item.Selected && !e.Item.Pressed) return;
            using (var brush = new LinearGradientBrush(new Rectangle(Point.Empty, e.Item.Size), Color.FromArgb(85, 162, 239), Color.FromArgb(40, 104, 193), 90f))
                e.Graphics.FillRectangle(brush, new Rectangle(Point.Empty, e.Item.Size));
        }
        protected override void OnRenderButtonBackground(ToolStripItemRenderEventArgs e)
        {
            var button = (ToolStripButton)e.Item;
            if (Equals(e.ToolStrip.Tag,"navigation") && button.AccessibleName != "切换侧栏")
            {
                if (button.Checked || button.Selected)
                    using (var fill = new SolidBrush(button.Checked ? Color.FromArgb(220,231,239) : Color.FromArgb(228,236,242)))
                        e.Graphics.FillRectangle(fill,new Rectangle(Point.Empty,button.Size));
                return;
            }
            if (button.Name == "undo" || button.Name == "redo")
            {
                if (button.Enabled && (button.Selected || button.Pressed))
                    using (var tint = new SolidBrush(Color.FromArgb(button.Pressed ? 84 : 43,128,184,225)))
                        e.Graphics.FillRectangle(tint,Rectangle.Inflate(new Rectangle(Point.Empty, button.Size),-3,-4));
                return;
            }
            if (button.DisplayStyle == ToolStripItemDisplayStyle.Image || button.Checked || button.Selected || button.Pressed || button.Text == "自动转记")
                AquaPaint.Gel(e.Graphics, new Rectangle(Point.Empty, button.Size), button.Checked,
                    button.Selected, button.Pressed, button.Enabled);
        }
        protected override void OnRenderDropDownButtonBackground(ToolStripItemRenderEventArgs e)
        {
            if (e.Item.DisplayStyle == ToolStripItemDisplayStyle.Image || e.Item.Selected || e.Item.Pressed)
                AquaPaint.Gel(e.Graphics, new Rectangle(Point.Empty, e.Item.Size), false, true, e.Item.Pressed, e.Item.Enabled);
        }

        protected override void OnRenderArrow(ToolStripArrowRenderEventArgs e)
        {
            e.ArrowColor = AquaPaint.Ice;
            base.OnRenderArrow(e);
        }
    }

    internal sealed partial class Editor
    {
        private static bool testMode;
        private const string PreferenceKey = @"Software\RETAS\AdvancedTimeSheet";
        private static int Preference(string name, int fallback, int maximum, int minimum = 0)
        {
            if (testMode) return fallback;
            try
            {
                var value = Registry.GetValue(@"HKEY_CURRENT_USER\" + PreferenceKey, name, fallback);
                if (value is int number && number >= minimum && number <= maximum) return number;
            }
            catch (Exception ex) when (ex is System.Security.SecurityException || ex is UnauthorizedAccessException ||
                ex is System.IO.IOException) { }
            return fallback;
        }

        private static void SavePreference(string name, int value)
        {
            if (testMode) return;
            try { Registry.SetValue(@"HKEY_CURRENT_USER\" + PreferenceKey, name, value, RegistryValueKind.DWord); }
            catch (Exception ex) when (ex is System.Security.SecurityException || ex is UnauthorizedAccessException ||
                ex is System.IO.IOException) { }
        }

        private static AquaChoice BeatsChoice()
        {
            return new AquaChoice(74, "自动", "拍一", "拍二", "拍三", "其他…");
        }
    }
}
