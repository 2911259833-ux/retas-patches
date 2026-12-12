using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Windows.Forms;
using Microsoft.Win32;

namespace AdvancedTimeSheet
{
    internal sealed class AquaTheme
    {
        internal static readonly AquaTheme Light = new AquaTheme(false), Dark = new AquaTheme(true);
        private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<Control, AquaTheme> roots =
            new System.Runtime.CompilerServices.ConditionalWeakTable<Control, AquaTheme>();
        private sealed class Original
        {
            internal readonly Color Back, Fore;
            internal Original(Control control) { Back = control.BackColor; Fore = control.ForeColor; }
        }
        private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<Control, Original> originals =
            new System.Runtime.CompilerServices.ConditionalWeakTable<Control, Original>();

        internal readonly bool IsDark;
        internal readonly Color Caption, Toolbar, Sidebar, Header, Paper, Grid, Text, Muted, Edge,
            Input, Lane, Accent, Selection, SelectionText, Disabled, Pending, PendingFrame, PendingText, InbetweenText;
        internal readonly Color[] Metal, Button, Well;

        private static Color C(int rgb) { return Color.FromArgb(unchecked((int)0xff000000) | rgb); }
        private static Color[] Ramp(params int[] colors) { return Array.ConvertAll(colors, C); }

        private AquaTheme(bool dark)
        {
            IsDark = dark;
            Caption = C(dark ? 0x363e46 : 0xdfe6ed);
            Toolbar = C(dark ? 0x303840 : 0xe5ebf1);
            Sidebar = C(dark ? 0x293139 : 0xeaf0f4);
            Header = C(dark ? 0x223541 : 0xd3dfe8);
            Paper = C(dark ? 0x16242e : 0xffffff);
            Grid = C(dark ? 0x3a4b57 : 0xb5c2cc);
            Text = C(dark ? 0xf8fbff : 0x26323b);
            Muted = C(dark ? 0xc4d1dc : 0x515f6c);
            Edge = C(dark ? 0x687986 : 0x929ea9);
            Input = C(dark ? 0x172027 : 0xffffff);
            Lane = C(dark ? 0x222c35 : 0xeaf0f5);
            Accent = C(dark ? 0x57b5de : 0x008597);
            Selection = C(dark ? 0x7ec4e2 : 0xc2e5f1);
            SelectionText = C(dark ? 0x000000 : 0x142530);
            Disabled = C(dark ? 0xacb8c3 : 0x64717c);
            Pending = C(0x235976);
            PendingFrame = C(0x192e3e);
            PendingText = C(0xddf7ff);
            InbetweenText = C(dark ? 0xcfdde8 : 0x455461);
            Metal = dark ? Ramp(0x424b54, 0x363e46, 0x2b333b) : Ramp(0xfafcfe, 0xe8eef4, 0xd6dfe7);
            Button = dark ? Ramp(0x56616d, 0x414b56, 0x303942, 0x3a4652, 0x46525d) :
                Ramp(0xffffff, 0xeaeef1, 0xd1d8dd, 0xe1e5e8, 0xf5f7f9);
            Well = dark ? Ramp(0x111a22, 0x25333d) : Ramp(0xbfcdda, 0xe0e9f0);
        }

        internal static AquaTheme For(Control control)
        {
            while (control != null)
            {
                AquaTheme theme;
                if (roots.TryGetValue(control, out theme)) return theme;
                var popup = control as ToolStripDropDown;
                if (popup != null)
                {
                    var context = popup as ContextMenuStrip;
                    control = context != null && context.SourceControl != null ? context.SourceControl : popup.OwnerItem?.Owner;
                }
                else control = control.Parent;
            }
            return Light;
        }

        internal void Apply(Control root)
        {
            roots.Remove(root);
            roots.Add(root, this);
            Recolor(root);
        }

        internal void Recolor(Control control)
        {
            var original = originals.GetValue(control, value => new Original(value));
            if (!(control is DataGridView))
            {
                if (!IsDark)
                {
                    control.BackColor = original.Back;
                    control.ForeColor = original.Fore;
                }
                else
                {
                    string surface = control.Tag as string;
                    if (original.Back.A == 255)
                        control.BackColor = surface == "recent-memo-text" ? Toolbar :
                            surface == "shot-note-text" || surface == "note-scroll" ? Sidebar :
                            control is TextBoxBase || control is NumericUpDown || control is ComboBox ? Input :
                            surface == "caption" || surface == "menu" ? Caption :
                            surface == "sidebar" || surface == "navigation" ? Sidebar :
                            control is SheetScroll || control is ScrollableGridPage || surface == "scroll" ? Lane :
                            surface == "recent-card" ? Header : Toolbar;
                    control.ForeColor = original.Fore.R == 81 && original.Fore.G == 95 ? Muted : Text;
                }
            }
            if (control is Button button && !(button is AquaButton) && !(button is MetalCaptionButton) && IsDark)
            {
                button.FlatStyle = FlatStyle.Flat;
                button.FlatAppearance.BorderColor = Edge;
            }
            if (control is TextBoxBase text) AquaTextMenu.Install(text);
            foreach (Control child in control.Controls) Recolor(child);
            control.Invalidate();
        }

        internal void StyleGrid(DataGridView table, bool timing = false, bool selectable = true)
        {
            table.BackgroundColor = Paper;
            table.GridColor = Grid;
            var cells = table.DefaultCellStyle.Clone();
            cells.BackColor = Paper;
            cells.ForeColor = Text;
            cells.SelectionBackColor = selectable ? Selection : Paper;
            cells.SelectionForeColor = selectable ? SelectionText : Text;
            table.DefaultCellStyle = cells;
            foreach (var style in new[] { table.ColumnHeadersDefaultCellStyle, table.RowHeadersDefaultCellStyle })
            {
                style.BackColor = Header;
                style.ForeColor = Text;
                style.SelectionBackColor = Header;
                style.SelectionForeColor = timing ? Accent : Text;
            }
            table.Invalidate();
        }
    }

    internal static class AquaTextMenu
    {
        internal static void Install(TextBoxBase text)
        {
            if (text.ContextMenuStrip != null) return;
            var menu = new ContextMenuStrip { Renderer = new AquaMenu() };
            Func<string, Action, ToolStripMenuItem> add = (name, action) => {
                var item = new ToolStripMenuItem(name);
                item.Click += delegate {
                    if (!text.IsDisposed)
                        try { action(); }
                        catch (System.Runtime.InteropServices.ExternalException) { }
                };
                menu.Items.Add(item);
                return item;
            };
            var undo = add("撤销", text.Undo);
            menu.Items.Add(new ToolStripSeparator());
            var cut = add("剪切", text.Cut);
            var copy = add("复制", text.Copy);
            var paste = add("粘贴", text.Paste);
            var delete = add("删除", () => text.SelectedText = "");
            menu.Items.Add(new ToolStripSeparator());
            var select = add("全选", text.SelectAll);
            menu.Opening += delegate {
                var selected = text.SelectionLength > 0;
                undo.Enabled = !text.ReadOnly && text.CanUndo;
                cut.Enabled = delete.Enabled = !text.ReadOnly && selected;
                copy.Enabled = selected;
                select.Enabled = text.TextLength > 0;
                try { paste.Enabled = !text.ReadOnly && Clipboard.ContainsText(); }
                catch (System.Runtime.InteropServices.ExternalException) { paste.Enabled = false; }
            };
            text.ContextMenuStrip = menu;
            text.Disposed += delegate { menu.Dispose(); };
        }
    }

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

        internal static void PaintThumb(Graphics graphics, Rectangle bounds, bool vertical, bool hot, bool dragging, float opacity = 1f)
        {
            if (bounds.Width < 3 || bounds.Height < 3) return;
            int diameter = Math.Min(bounds.Width, bounds.Height);
            using (var path = RoundedFace(Rectangle.Inflate(bounds,-1,-1), diameter))
            using (var gradient = new LinearGradientBrush(bounds, Color.LightBlue, Color.CornflowerBlue, vertical ? 0 : 90))
            using (var border = new Pen(Color.FromArgb((int)(255 * opacity), 71, 132, 180)))
            {
                var colors = new[] { Color.FromArgb(185,220,255), Color.FromArgb(108,176,247),
                    Color.FromArgb(47,125,224), Color.FromArgb(77,156,242), Color.FromArgb(159,215,255) };
                if (dragging || hot)
                    for (int i = 0; i < colors.Length; i++)
                        colors[i] = dragging ? ControlPaint.Dark(colors[i], .07f) : ControlPaint.Light(colors[i], .12f);
                if (opacity < 1f)
                    for (int i = 0; i < colors.Length; i++) colors[i] = Color.FromArgb((int)(255 * opacity), colors[i]);
                gradient.InterpolationColors = new ColorBlend { Positions = new[] {0f,.42f,.50f,.78f,1f}, Colors = colors };
                graphics.FillPath(gradient,path);
                graphics.DrawPath(border,path);
            }
            var highlight = Rectangle.Inflate(bounds,-3,-3);
            if (highlight.Width < 2 || highlight.Height < 2) return;
            if (vertical) highlight.Width = Math.Max(2, highlight.Width / 2);
            else highlight.Height = Math.Max(2, highlight.Height / 2);
            using (var path = RoundedFace(highlight))
            using (var shine = new LinearGradientBrush(highlight, Color.FromArgb((int)(222 * opacity),Color.White),
                Color.FromArgb((int)(18 * opacity),Color.White), vertical ? 0 : 90))
                graphics.FillPath(shine,path);
        }

        internal static void Gel(Graphics graphics, Rectangle bounds, bool blue, bool hover, bool pressed, bool enabled, int segment = 0, bool bondi = false, AquaTheme theme = null,
            bool compact = false)
        {
            if (bounds.Width < 10 || bounds.Height < 9) return;
            theme = theme ?? AquaTheme.Light;
            if (AquaControls.Button(graphics, bounds, theme, blue, hover, pressed, enabled, compact)) return;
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
                : (Color[])theme.Button.Clone();
            if (bondi && blue && enabled)
                colors = new[] { Color.FromArgb(229, 251, 255), Color.FromArgb(153, 231, 245),
                    Color.FromArgb(54, 170, 201), Color.FromArgb(85, 197, 219), Color.FromArgb(175, 237, 242) };
            if (!enabled) colors = new[] { theme.Toolbar, theme.Toolbar, theme.Caption, theme.Toolbar, theme.Toolbar };
            if (enabled && (hover || pressed))
                for (int i = 0; i < colors.Length; i++)
                    colors[i] = pressed ? ControlPaint.Dark(colors[i], 0.08f) : ControlPaint.Light(colors[i], 0.14f);
            using (var path = RoundedFace(body))
            using (var brush = new LinearGradientBrush(body, colors[0], colors[4], 90f))
            using (var rim = new Pen(blue && enabled ? Color.FromArgb(45, 154, 178) : theme.Edge))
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
                Color.FromArgb(!enabled ? 10 : blue ? 145 : theme.IsDark ? 62 : 110, Color.White), Color.FromArgb(7, Color.White), 90f))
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

    internal sealed class MetalRail : Panel
    {
        internal MetalRail()
        {
            Tag = "metal";
            DoubleBuffered = true;
            ResizeRedraw = true;
        }
        protected override void OnPaintBackground(PaintEventArgs e) { Editor.PaintMetal(this, e); }
    }

    internal sealed class MetalLabel : Label
    {
        protected override void OnPaintBackground(PaintEventArgs e) { Editor.PaintMetal(this,e); }

        protected override void OnPaint(PaintEventArgs e)
        {
            PaintText(e.Graphics, ClientRectangle);
        }

        internal void PaintText(Graphics graphics, Rectangle bounds)
        {
            var theme = AquaTheme.For(this);
            bounds = new Rectangle(bounds.X + Padding.Left, bounds.Y + Padding.Top,
                bounds.Width - Padding.Horizontal, bounds.Height - Padding.Vertical);
            var flags = AquaMetrics.Line | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPrefix |
                (AutoEllipsis ? TextFormatFlags.EndEllipsis : (TextFormatFlags)0) |
                (TextAlign == ContentAlignment.MiddleCenter ? TextFormatFlags.HorizontalCenter : TextFormatFlags.Left);
            TextRenderer.DrawText(graphics, Text, Font, bounds,
                theme.IsDark ? (Enabled ? theme.Text : theme.Disabled) : ForeColor, flags);
        }
    }

    // Shape, tint and specular cap adapted from Aqua's window.tsx TrafficLights.
    internal sealed class MetalCaptionButton : Button
    {
        private readonly Color rim, light, tint;
        private readonly int index;
        private bool active, groupHot, down;
        internal string VisualState => !active ? "inactive" : down ? "pressed" : groupHot ? "hover" : "normal";

        internal MetalCaptionButton(int index, Color rim, Color light, Color tint)
        {
            this.index = index;
            this.rim = rim; this.light = light; this.tint = tint;
            FlatStyle = FlatStyle.Flat;
            TabStop = false;
            SetStyle(ControlStyles.Opaque | ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw,true);
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Editor.PaintMetal(this,e);
            // The whole caption button is clickable. Its visible bead is smaller.
            int side = Math.Max(1, (int)Math.Round(Math.Min(Width, Height) * .70f));
            var artwork = new Rectangle((Width - side) / 2, (Height - side) / 2, side, side);
            if (AquaControls.Traffic(e.Graphics, artwork, index, active, groupHot, down)) return;
            int diameter = side;
            var face = new Rectangle((Width-diameter)/2,(Height-diameter)/2,diameter,diameter);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using (var outline = new GraphicsPath())
            {
                outline.AddEllipse(face);
                using (var fill = new PathGradientBrush(outline))
                using (var border = new Pen(rim))
                {
                    fill.CenterPoint = new PointF(face.X + diameter*.5f,face.Y + diameter*.3f);
                    fill.CenterColor = active ? (groupHot ? ControlPaint.Light(light,.22f) : light) : Color.Gainsboro;
                    fill.SurroundColors = new[] {active ? (down ? ControlPaint.Dark(tint,.12f) : tint) : Color.Gray};
                    e.Graphics.FillPath(fill,outline);
                    e.Graphics.DrawPath(border,outline);
                }
            }
            var cap = new Rectangle(face.X + diameter/4,face.Y+1,Math.Max(2,diameter/2),Math.Max(2,diameter/3));
            using (var shine = new LinearGradientBrush(cap,Color.FromArgb(220,Color.White),Color.FromArgb(26,Color.White),90f))
                e.Graphics.FillEllipse(shine,cap);
        }

        internal void SetWindowVisual(bool foreground, bool hot)
        {
            active = foreground;
            groupHot = foreground && hot;
            if (!foreground) down = false;
            Invalidate();
        }

        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); down = e.Button == MouseButtons.Left; Invalidate(); }
        protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); down = false; Invalidate(); }
        protected override void OnMouseCaptureChanged(EventArgs e) { base.OnMouseCaptureChanged(e); down = false; Invalidate(); }
    }

    internal static class AquaMetrics
    {
        internal const int ControlHeight = 30, HomeHeight = 35, Space = 4, GroupSpace = 12;
        internal const TextFormatFlags Line = TextFormatFlags.SingleLine | TextFormatFlags.NoPadding;

        internal static int TextWidth(string text, Font font) => TextRenderer.MeasureText(text, font, Size.Empty, Line).Width;

        internal static Rectangle FieldFace(Rectangle bounds, float dpi) =>
            Rectangle.Inflate(bounds, 0, -Math.Min((bounds.Height - 1) / 2, (int)Math.Round(3 * dpi / 96f)));
    }

    internal class AquaButton : Button
    {
        internal bool primary;
        internal bool Bondi;
        internal int Segment;
        private bool over, down;
        internal AquaButton(string text, int width, bool primary = false)
        {
            this.primary = primary;
            Text = text;
            Size = new Size(width, AquaMetrics.ControlHeight);
            MinimumSize = Size;
            AutoSizeMode = AutoSizeMode.GrowOnly;
            AutoSize = true;
            Margin = new Padding(2, 0, AquaMetrics.Space, 0);
            FlatStyle = FlatStyle.Flat;
            BackColor = Color.FromArgb(227,233,239);
            SetStyle(ControlStyles.Opaque | ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer, true);
        }

        public override Size GetPreferredSize(Size proposedSize)
        {
            int horizontalPadding = Math.Max(16, Font.Height + 3);
            var style = primary ? FontStyle.Bold : FontStyle.Regular;
            using (var face = new Font(Font, style))
                return new Size(Math.Max(MinimumSize.Width, AquaMetrics.TextWidth(Text, face) + horizontalPadding),
                    Math.Max(MinimumSize.Height, face.Height + 12));
        }

        protected override void OnPaint(PaintEventArgs e)
        {
            Editor.PaintMetal(this,e);
            var theme = AquaTheme.For(this);
            if (Segment == 0) PaintFace(e.Graphics, theme, over, down);
            else if (Segment != 0 && Parent != null && Parent.Controls.Count == 2)
            {
                var left = Parent.Controls[0].Bounds;
                var right = Parent.Controls[1].Bounds;
                left.Offset(-Left,-Top); right.Offset(-Left,-Top);
                AquaMenu.PaintPair(e.Graphics,left,right,primary ? Segment : 0, over, theme, Enabled, down);
            }
            if (Focused && ShowFocusCues)
                ControlPaint.DrawFocusRectangle(e.Graphics, Rectangle.Inflate(ClientRectangle, -4, -4),
                    AquaPaint.Ice, Color.Black);
            if (Image != null)
            {
                int side = Math.Min(Height - 4, (int)Math.Round(16 * e.Graphics.DpiX / 96));
                e.Graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
                bool highlighted = primary && (Enabled || Segment != 0);
                AquaMenu.PaintIcon(e.Graphics, Image,
                    new Rectangle((Width - side) / 2, (Height - side) / 2, side, side),
                    theme, highlighted, Enabled);
                return;
            }
            PaintContent(e.Graphics, theme);
        }

        protected virtual void PaintFace(Graphics graphics, AquaTheme theme, bool hover, bool pressed) =>
            AquaPaint.Gel(graphics, ClientRectangle, primary, hover, pressed, Enabled, bondi: Bondi, theme: theme);

        protected virtual void PaintContent(Graphics graphics, AquaTheme theme)
        {
            using (var face = new Font(Font, primary ? FontStyle.Bold : FontStyle.Regular))
                TextRenderer.DrawText(graphics, Text, face, ClientRectangle,
                    AquaControls.Ink(theme, Enabled, primary),
                    TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | AquaMetrics.Line |
                    (AutoEllipsis ? TextFormatFlags.EndEllipsis : 0));
        }

        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); over = true; Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); over = false; Invalidate(); }
        protected override void OnMouseDown(MouseEventArgs e) { base.OnMouseDown(e); down = true; Invalidate(); }
        protected override void OnMouseUp(MouseEventArgs e) { down = false; Invalidate(); base.OnMouseUp(e); }
        protected override void OnMouseCaptureChanged(EventArgs e) { base.OnMouseCaptureChanged(e); down = false; Invalidate(); }
    }

    internal class AquaEntry : UserControl
    {
        protected readonly TextBox edit = new TextBox { BorderStyle = BorderStyle.None, BackColor = Color.White };

        internal AquaEntry()
        {
            BackColor = Color.White;
            Height = AquaMetrics.ControlHeight;
            TabStop = false;
            Controls.Add(edit);
            edit.TextChanged += delegate { OnTextChanged(EventArgs.Empty); };
            edit.GotFocus += delegate { Invalidate(); };
            edit.LostFocus += delegate { Invalidate(); };
            edit.KeyDown += (_, e) => OnKeyDown(e);
        }

        public override string Text { get => edit.Text; set => edit.Text = value; }
        internal TextBox InputControl => edit;
        internal new bool Focus() => edit.Focus();
        internal void Select(int start, int length) => edit.Select(start, length);

        protected override void OnLayout(LayoutEventArgs e)
        {
            base.OnLayout(e);
            int padding = Math.Max(5, Font.Height / 3);
            edit.SetBounds(padding, Math.Max(0, (ClientSize.Height - edit.PreferredHeight) / 2),
                Math.Max(1, ClientSize.Width - padding * 2), edit.PreferredHeight);
        }

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            Editor.PaintMetal(this, e);
            var theme = AquaTheme.For(this);
            edit.BackColor = theme.IsDark
                ? Enabled ? Color.FromArgb(51,56,64) : Color.FromArgb(64,69,77)
                : Enabled ? Color.White : Color.FromArgb(237,242,247);
            edit.ForeColor = AquaControls.Ink(theme, Enabled);
            if (AquaControls.Entry(e.Graphics, ClientRectangle, theme, ContainsFocus, Enabled)) return;
            var face = AquaMetrics.FieldFace(ClientRectangle, e.Graphics.DpiY);
            using (var fill = new SolidBrush(edit.BackColor)) e.Graphics.FillRectangle(fill, face);
            ControlPaint.DrawBorder(e.Graphics, face, ContainsFocus ? theme.Accent : theme.Edge, ButtonBorderStyle.Solid);
        }
    }

    internal sealed class AquaNumber : AquaEntry
    {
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
        internal AquaNumber()
        {
            edit.TextAlign = HorizontalAlignment.Center;
            edit.MaxLength = 9;
        }
    }

    internal sealed class AquaChoice : AquaButton
    {
        internal readonly string[] Items;
        internal readonly ContextMenuStrip Popup = new ContextMenuStrip { Renderer = new AquaMenu() };
        internal bool ShowDisclosure;
        private int index;
        private int? triggerDismissedAt;
        internal int SelectedIndex {
            get { return index; }
            set { index = value; Text = Items[index]; }
        }
        internal event EventHandler SelectionChangeCommitted;

        private string ClosedText
        {
            get
            {
                int details = Text.IndexOf(" · ", StringComparison.Ordinal);
                return details < 0 ? Text : Text.Substring(0, details);
            }
        }

        public override Size GetPreferredSize(Size proposedSize)
        {
            if (!ShowDisclosure) return base.GetPreferredSize(proposedSize);
            return new Size(Math.Max(MinimumSize.Width, AquaMetrics.TextWidth(ClosedText, Font) + Font.Height * 2 + 4),
                Math.Max(MinimumSize.Height, Font.Height + 12));
        }

        protected override void PaintFace(Graphics graphics, AquaTheme theme, bool hover, bool pressed)
        {
            if (!ShowDisclosure)
            {
                base.PaintFace(graphics, theme, hover, pressed);
                return;
            }
            if (AquaControls.Choice(graphics, ClientRectangle, theme, hover, pressed || Popup.Visible, Enabled))
                return;
            base.PaintFace(graphics, theme, hover, pressed);
            int scale = Math.Max(1, (int)Math.Round(graphics.DpiX / 96));
            int right = ClientSize.Width - 9 * scale, center = ClientSize.Height / 2;
            using (var fill = new SolidBrush(AquaControls.Ink(theme, Enabled)))
                graphics.FillPolygon(fill, new[] {
                    new Point(right - 8 * scale, center - 2 * scale),
                    new Point(right, center - 2 * scale),
                    new Point(right - 4 * scale, center + 2 * scale)
                });
        }

        protected override void PaintContent(Graphics graphics, AquaTheme theme)
        {
            if (!ShowDisclosure)
            {
                base.PaintContent(graphics, theme);
                return;
            }
            float scale = graphics.DpiX / 96f;
            int padding = (int)Math.Round(9 * scale);
            var ink = AquaControls.Ink(theme, Enabled);
            var label = new Rectangle(padding, 0,
                Math.Max(0, ClientSize.Width - (int)Math.Round(31 * scale)), ClientSize.Height);
            TextRenderer.DrawText(graphics, ClosedText, Font, label, ink,
                TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | AquaMetrics.Line);
        }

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
                Invalidate();
                foreach (ToolStripItem entry in Popup.Items)
                    if (entry is ToolStripMenuItem item) {
                        int i = (int)item.Tag;
                        item.Text = Items[i];
                        item.Checked = i == index;
                    }
            };
            Popup.Closed += (_, e) => {
                Invalidate();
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
            var theme = AquaTheme.For(this);
            if (!AquaControls.Check(e.Graphics, square, Checked, hover, Enabled))
            {
                AquaPaint.Gel(e.Graphics, square, Checked, hover, false, Enabled, theme: theme);
                if (Checked)
                    using (var pen = new Pen(Color.FromArgb(19, 49, 72), Math.Max(1.4f, size * .12f)) {
                        StartCap = LineCap.Round, EndCap = LineCap.Round, LineJoin = LineJoin.Round })
                    {
                        e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
                        e.Graphics.DrawLines(pen, new[] { new PointF(size * .28f, square.Y + size * .50f),
                            new PointF(size * .43f, square.Y + size * .65f), new PointF(size * .72f, square.Y + size * .35f) });
                    }
            }
            var label = new Rectangle(size + 7, 0, Width - size - 7, Height);
            TextRenderer.DrawText(e.Graphics, Text, Font, label, AquaControls.Ink(theme, Enabled),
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
        protected override void Initialize(ToolStrip toolStrip)
        {
            base.Initialize(toolStrip);
            if (toolStrip is ToolStripDropDown popup) GlassPopup.For(popup);
        }
        // Aqua tabs.tsx uses a shared capsule, a one-pixel seam and a second
        // gel gradient for the selected segment. Each child clips the same face.
        internal static void PaintPair(Graphics graphics, Rectangle left, Rectangle right,
            int selected = 0, bool hot = false, AquaTheme theme = null, bool enabled = true, bool pressed = false)
        {
            var bounds = Rectangle.Union(left,right);
            theme = theme ?? AquaTheme.Light;
            AquaPaint.Gel(graphics,bounds,false,false,false,enabled, theme: theme);
            var face = Rectangle.Inflate(bounds,-2,-2);
            if (face.Width < 8 || face.Height < 8) return;
            if (selected != 0)
            {
                var state = graphics.Save();
                using (var border = AquaPaint.RoundedFace(Rectangle.Inflate(face,-1,-1)))
                {
                    graphics.SetClip(border, CombineMode.Intersect);
                    graphics.SetClip(selected == 1 ? left : right, CombineMode.Intersect);
                    if (!AquaControls.Button(graphics,bounds,theme,true,hot,pressed,enabled))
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
            using (var seam = new Pen(theme.Edge))
                graphics.DrawLine(seam,right.Left,bounds.Top+3,right.Left,bounds.Bottom-3);
        }

        internal static void PaintIcon(Graphics graphics, Image image, Rectangle bounds,
            AquaTheme theme, bool onBlue, bool enabled)
        {
            if (image == null || bounds.Width < 1 || bounds.Height < 1) return;
            if (!theme.IsDark && enabled)
            {
                graphics.DrawImage(image, bounds);
                return;
            }
            var ink = AquaControls.Ink(theme, enabled, onBlue);
            using (var recolor = new ImageAttributes())
            {
                recolor.SetColorMatrix(new ColorMatrix(new[] {
                    new float[5], new float[5], new float[5], new[] {0f, 0f, 0f, 1f, 0f},
                    new[] {ink.R / 255f, ink.G / 255f, ink.B / 255f, 0f, 1f}
                }));
                graphics.DrawImage(image, bounds, 0, 0, image.Width, image.Height, GraphicsUnit.Pixel, recolor);
            }
        }

        protected override void OnRenderItemImage(ToolStripItemImageRenderEventArgs e)
        {
            var theme = AquaTheme.For(e.ToolStrip);
            var bounds = e.ImageRectangle;
            if (Equals(e.ToolStrip.Tag, "commands") || e.Item.Name == "sidebarToggle" || e.Item.Name == "focusLamp")
            {
                int logical = e.Item.Name == "focusLamp" ? 21 : 20;
                int side = Math.Min((int)Math.Round(logical * e.Graphics.DpiX / 96f), Math.Min(e.Item.Width, e.Item.Height) - 4);
                bounds = new Rectangle(bounds.X + (bounds.Width - side) / 2, bounds.Y + (bounds.Height - side) / 2, side, side);
            }
            else if (!theme.IsDark && e.Item.Enabled) { base.OnRenderItemImage(e); return; }
            var button = e.Item as ToolStripButton;
            bool blue = button != null && button.Checked && button.Enabled &&
                !Equals(e.ToolStrip.Tag, "navigation");
            e.Graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            PaintIcon(e.Graphics, e.Image, bounds, theme, blue, e.Item.Enabled);
        }

        protected override void OnRenderToolStripBorder(ToolStripRenderEventArgs e) { }

        protected override void OnRenderToolStripBackground(ToolStripRenderEventArgs e)
        {
            var theme = AquaTheme.For(e.ToolStrip);
            if (e.ToolStrip is ToolStripDropDown popup)
            {
                GlassPopup.For(popup).Paint(e.Graphics, popup, theme);
                return;
            }
            if (Equals(e.ToolStrip.Tag,"commands"))
            {
                Editor.PaintMetal(e.ToolStrip,new PaintEventArgs(e.Graphics,e.AffectedBounds));
                var left = e.ToolStrip.Items["undo"]; var right = e.ToolStrip.Items["redo"];
                if (left != null && right != null)
                    PaintPair(e.Graphics,left.Bounds,right.Bounds, theme: theme);
                return;
            }
            if (e.ToolStrip.BackColor == Color.Transparent || Equals(e.ToolStrip.Tag,"navigation")) return;
            var area = e.AffectedBounds;
            if (area.Width <= 0 || area.Height <= 0) return;
            using (var brush = new LinearGradientBrush(area,ControlPaint.Light(e.ToolStrip.BackColor, theme.IsDark ? .10f : .55f),
                e.ToolStrip.BackColor,90f)) e.Graphics.FillRectangle(brush,area);
        }

        protected override void OnRenderImageMargin(ToolStripRenderEventArgs e) { }

        protected override void OnRenderSeparator(ToolStripSeparatorRenderEventArgs e)
        {
            var theme = AquaTheme.For(e.ToolStrip);
            if (!(e.ToolStrip is ToolStripDropDown)) { base.OnRenderSeparator(e); return; }
            using (var edge = new Pen(Color.FromArgb(theme.IsDark ? 100 : 84, theme.Edge)))
            {
                if (e.Vertical) e.Graphics.DrawLine(edge, e.Item.Width / 2, 5, e.Item.Width / 2, e.Item.Height - 5);
                else e.Graphics.DrawLine(edge, 7, e.Item.Height / 2, e.Item.Width - 7, e.Item.Height / 2);
            }
        }

        protected override void OnRenderItemCheck(ToolStripItemImageRenderEventArgs e)
        {
            var bounds = e.ImageRectangle;
            using (var pen = new Pen(e.Item.Selected ? Color.White : AquaTheme.For(e.ToolStrip).Text, 2))
            {
                e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
                e.Graphics.DrawLines(pen,new[] {new Point(bounds.Left+2,bounds.Top+bounds.Height/2),
                    new Point(bounds.Left+bounds.Width/3,bounds.Bottom-4),new Point(bounds.Right-2,bounds.Top+3)});
            }
        }

        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
        {
            var theme = AquaTheme.For(e.ToolStrip);
            e.TextColor = e.ToolStrip is ToolStripDropDown
                ? e.Item.Enabled ? (e.Item.Selected ? Color.White : theme.Text) : theme.Disabled
                : Equals(e.ToolStrip.Tag, "menu") && e.Item is ToolStripDropDownButton && (e.Item.Selected || e.Item.Pressed)
                    ? Color.White : AquaControls.Ink(theme, e.Item.Enabled, e.Item.Text == "自动转记");
            base.OnRenderItemText(e);
        }

        protected override void OnRenderMenuItemBackground(ToolStripItemRenderEventArgs e)
        {
            if (e.ToolStrip is ToolStripDropDown popup) GlassPopup.For(popup).PaintItem(e.Graphics, e.Item.Bounds);
            if (!e.Item.Selected && !e.Item.Pressed) return;
            var bounds = new Rectangle(Point.Empty, e.Item.Size);
            if (bounds.Width <= 4 || bounds.Height <= 2) return;
            bounds.Inflate(-3, -1);
            var state = e.Graphics.Save();
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using (var path = AquaPaint.RoundedFace(bounds, 7))
            using (var brush = new LinearGradientBrush(bounds, Color.FromArgb(65, 135, 196), Color.FromArgb(32, 90, 147), 90f))
                e.Graphics.FillPath(brush, path);
            e.Graphics.Restore(state);
        }

        protected override void OnRenderButtonBackground(ToolStripItemRenderEventArgs e)
        {
            var theme = AquaTheme.For(e.ToolStrip);
            var button = (ToolStripButton)e.Item;
            if (Equals(e.ToolStrip.Tag,"navigation") && button.Name != "sidebarToggle")
            {
                if (button.Checked || button.Selected)
                    using (var fill = new SolidBrush(theme.IsDark ? (button.Checked ? theme.Header : theme.Toolbar) :
                        (button.Checked ? Color.FromArgb(220,231,239) : Color.FromArgb(228,236,242))))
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
                AquaPaint.Gel(e.Graphics, new Rectangle(Point.Empty, button.Size),
                    (button.Checked && button.Name != "sidebarToggle") || (button.Enabled && button.Text == "自动转记"),
                    button.Selected, button.Pressed, button.Enabled,
                    bondi: button.Name == "focusLamp", theme: theme, compact: button.DisplayStyle == ToolStripItemDisplayStyle.Image &&
                        !Equals(e.ToolStrip.Tag, "commands") && button.Name != "sidebarToggle");
        }

        protected override void OnRenderDropDownButtonBackground(ToolStripItemRenderEventArgs e)
        {
            if (Equals(e.ToolStrip.Tag, "menu"))
            {
                if (!e.Item.Enabled || (!e.Item.Selected && !e.Item.Pressed)) return;
                var bounds = new Rectangle(0, -e.Item.Bounds.Top, e.Item.Width, e.ToolStrip.ClientSize.Height);
                if (!AquaControls.MenuTitle(e.Graphics, bounds))
                    using (var fill = new SolidBrush(Color.FromArgb(37, 112, 208))) e.Graphics.FillRectangle(fill, bounds);
                return;
            }
            if (e.Item.DisplayStyle == ToolStripItemDisplayStyle.Image || e.Item.Selected || e.Item.Pressed)
                AquaPaint.Gel(e.Graphics, new Rectangle(Point.Empty, e.Item.Size), false, e.Item.Selected, e.Item.Pressed, e.Item.Enabled,
                    theme: AquaTheme.For(e.ToolStrip));
        }

        protected override void OnRenderArrow(ToolStripArrowRenderEventArgs e)
        {
            e.ArrowColor = AquaTheme.For(e.Item.Owner).Accent;
            base.OnRenderArrow(e);
        }
    }
    internal sealed partial class Editor
    {
        private static bool testMode;
        private const string PreferenceKey = @"Software\RETAS\AdvancedTimeSheet";
        internal static int Preference(string name, int fallback, int maximum, int minimum = 0)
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

        internal static void SavePreference(string name, int value)
        {
            if (testMode) return;
            try { Registry.SetValue(@"HKEY_CURRENT_USER\" + PreferenceKey, name, value, RegistryValueKind.DWord); }
            catch (Exception ex) when (ex is System.Security.SecurityException || ex is UnauthorizedAccessException ||
                ex is System.IO.IOException) { }
        }

        private static AquaChoice BeatsChoice()
        {
            return new AquaChoice(84, "自动", "拍一", "拍二", "拍三", "其他…") { ShowDisclosure = true };
        }
    }
}
