using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed class GlassSettings
    {
        private static readonly string[] Keys = { "Opacity", "Blur", "Displacement", "Shine", "Shadow", "RefractionWidth",
            "MirrorRefraction", "Dispersion" };
        internal const int DefaultWidth = 28, MinWidth = 2, MaxWidth = 80;
        internal readonly int[] Values;
        internal static event EventHandler Changed;
        internal static void ThemeChanged(Control owner) => Changed?.Invoke(owner, EventArgs.Empty);
        internal GlassSettings(int[] values)
        { Values = values.Concat(new[] { DefaultWidth, 72, 1 }.Skip(Math.Max(0, values.Length - 5))).ToArray(); }

        internal static int Minimum(int index) => index == 5 ? MinWidth : 0;
        internal static int Maximum(int index) => index == 2 ? 120 : index == 5 ? MaxWidth : index == 7 ? 8 : 100;

        internal static GlassSettings Default(AquaTheme theme) => new GlassSettings(new[] { 43, 9, 41, 100, 36, 15, 53, 4 });

        internal static GlassSettings Load(AquaTheme theme)
        {
            var defaults = Default(theme);
            string prefix = theme.IsDark ? "GlassDark" : "GlassLight";
            defaults.Values[2] = Editor.Preference(prefix + "Refraction", defaults.Values[2], 100, 0);
            return new GlassSettings(Keys.Select((key, index) =>
                Editor.Preference(prefix + key, defaults.Values[index], Maximum(index), Minimum(index))).ToArray());
        }

        internal void Save(AquaTheme theme)
        {
            string prefix = theme.IsDark ? "GlassDark" : "GlassLight";
            for (int i = 0; i < Keys.Length; i++) Editor.SavePreference(prefix + Keys[i], Values[i]);
            Changed?.Invoke(theme, EventArgs.Empty);
        }
    }

    internal sealed class GlassBackdrop
    {
        internal readonly Rectangle Bounds;
        private readonly int[] pixels;
        private readonly GlassBackdrop underneath;

        internal GlassBackdrop(Bitmap bitmap, Point screenOrigin, GlassBackdrop underneath = null)
        {
            Bounds = new Rectangle(screenOrigin, bitmap.Size);
            pixels = MenuGlass.Pixels(bitmap);
            this.underneath = underneath;
        }

        internal static GlassBackdrop Capture(Rectangle area)
        {
            if (area.Width < 1 || area.Height < 1 || (long)area.Width * area.Height > 16000000) return null;
            try
            {
                using (var bitmap = new Bitmap(area.Width, area.Height, PixelFormat.Format32bppArgb))
                using (var graphics = Graphics.FromImage(bitmap))
                {
                    graphics.CopyFromScreen(area.Location, Point.Empty, area.Size, CopyPixelOperation.SourceCopy);
                    return new GlassBackdrop(bitmap, area.Location);
                }
            }
            catch (Exception ex) when (ex is ExternalException || ex is ArgumentException) { return null; }
        }

        internal bool HasDetail(Rectangle area)
        {
            area = Rectangle.Intersect(Bounds, area);
            if (area.IsEmpty) return false;
            int middle = At(area.Left + area.Width / 2, area.Top + area.Height / 2, 0);
            for (int y = 1; y < 8; y++)
            for (int x = 1; x < 8; x++)
                if (At(area.Left + area.Width * x / 8, area.Top + area.Height * y / 8, 0) != middle) return true;
            return false;
        }

        internal static GlassBackdrop CaptureWindow(Form form, GlassBackdrop underneath = null, Rectangle? requested = null)
        {
            if (form == null || !form.Visible || form.ClientSize.Width < 1 || form.ClientSize.Height < 1) return null;
            var client = form.RectangleToScreen(form.ClientRectangle);
            var area = requested.HasValue ? Rectangle.Intersect(client, requested.Value) : client;
            if (area.Width == 0 || area.Height == 0) return null;
            using (var bitmap = new Bitmap(area.Width, area.Height, PixelFormat.Format32bppArgb))
            using (var graphics = Graphics.FromImage(bitmap))
            {
                graphics.Clear(form.BackColor);
                Editor.PaintEditorChildren(form, graphics, new Point(client.X - area.X, client.Y - area.Y), requested.HasValue);
                return new GlassBackdrop(bitmap, area.Location, underneath);
            }
        }

        internal int At(int screenX, int screenY, int fallback)
        {
            if (!Bounds.Contains(screenX, screenY)) return underneath?.At(screenX, screenY, fallback) ?? fallback;
            return (pixels[(screenY - Bounds.Y) * Bounds.Width + screenX - Bounds.X] & 0x00ffffff) | unchecked((int)0xff000000);
        }

        internal int[] Read(Rectangle area, int fallback)
        {
            var target = new int[area.Width * area.Height];
            for (int y = 0; y < area.Height; y++)
            {
                int screenY = area.Top + y, row = y * area.Width;
                int insideStart = Math.Max(area.Left, Bounds.Left), insideEnd = Math.Min(area.Right, Bounds.Right);
                if (screenY >= Bounds.Top && screenY < Bounds.Bottom && insideStart < insideEnd)
                {
                    for (int x = area.Left; x < insideStart; x++) target[row + x - area.Left] = underneath?.At(x, screenY, fallback) ?? fallback;
                    Array.Copy(pixels, (screenY - Bounds.Y) * Bounds.Width + insideStart - Bounds.X,
                        target, row + insideStart - area.Left, insideEnd - insideStart);
                    for (int x = insideEnd; x < area.Right; x++) target[row + x - area.Left] = underneath?.At(x, screenY, fallback) ?? fallback;
                }
                else
                    for (int x = 0; x < area.Width; x++) target[row + x] = underneath?.At(area.Left + x, screenY, fallback) ?? fallback;
            }
            return target;
        }

        internal bool DiffersFrom(GlassBackdrop previous, Rectangle sample)
        {
            if (previous == null || Bounds != previous.Bounds) return true;
            var overlap = Rectangle.Intersect(Bounds, sample);
            for (int y = overlap.Top; y < overlap.Bottom; y++)
            {
                int first = (y - Bounds.Y) * Bounds.Width + overlap.Left - Bounds.X;
                for (int i = first; i < first + overlap.Width; i++)
                    if (pixels[i] != previous.pixels[i]) return true;
            }
            return false;
        }
    }

    // The same continuous contour supplies the region, screen rendering and projection mask.
    internal sealed class GlassContour
    {
        internal readonly Size Size;
        internal readonly float Scale;
        private readonly float radius, halfWidth, halfHeight;
        private readonly int[] lefts, rights;

        internal GlassContour(Size size, float scale)
        {
            Size = size;
            Scale = scale;
            halfWidth = size.Width / 2f;
            halfHeight = size.Height / 2f;
            radius = Math.Min(12f * scale, Math.Min(halfWidth, halfHeight) - .5f);
            lefts = new int[size.Height];
            rights = new int[size.Height];
            for (int y = 0; y < size.Height; y++)
            {
                int left = 0;
                while (left < halfWidth && Distance(left + .5f, y + .5f) > 0) left++;
                lefts[y] = left;
                rights[y] = Math.Max(left, size.Width - left);
            }
        }

        internal float Distance(float x, float y)
        {
            float dx = Math.Abs(x - halfWidth) - halfWidth + radius;
            float dy = Math.Abs(y - halfHeight) - halfHeight + radius;
            float a = Math.Max(0f, dx), b = Math.Max(0f, dy);
            a *= a; b *= b;
            return (float)Math.Sqrt(Math.Sqrt(a * a + b * b)) + Math.Min(0f, Math.Max(dx, dy)) - radius;
        }

        internal Region CreateRegion()
        {
            var region = new Region();
            region.MakeEmpty();
            for (int top = 0; top < Size.Height;)
            {
                int bottom = top + 1;
                while (bottom < Size.Height && lefts[bottom] == lefts[top]) bottom++;
                region.Union(Rectangle.FromLTRB(lefts[top], top, rights[top], bottom));
                top = bottom;
            }
            return region;
        }
    }

    internal sealed class GlassPopup
    {
        // One clean, event-driven backdrop per visible chain of menus. A
        // refreshed client image never contains a top-level menu or its shadow.
        private sealed class Scene : IDisposable
        {
            private readonly Form source;
            private readonly GlassBackdrop screen;
            private readonly GlassBackdrop initial;
            private readonly System.Collections.Generic.List<Control> watched =
                new System.Collections.Generic.List<Control>();
            private readonly System.Collections.Generic.Dictionary<ToolStripDropDown, GlassPopup> menus =
                new System.Collections.Generic.Dictionary<ToolStripDropDown, GlassPopup>();
            private readonly Timer timer;
            private bool capturing, rendering, dirty, disposed;
            internal GlassBackdrop Current { get; private set; }
            internal AquaTheme Theme { get; private set; }
            internal GlassSettings Settings { get; private set; }

            internal Scene(Form source, Control anchor, GlassBackdrop screen, GlassBackdrop initial)
            {
                this.source = source;
                this.screen = screen;
                this.initial = initial;
                Current = initial;
                Theme = AquaTheme.For((Control)source ?? anchor);
                Settings = TestSettings ?? GlassSettings.Load(Theme);
                GlassSettings.Changed += MaterialChanged;
                if (source == null) return;
                timer = new Timer { Interval = 33 };
                timer.Tick += Capture;
                Watch(source);
            }

            private void MaterialChanged(object sender, EventArgs args)
            {
                if (disposed) return;
                if (sender is AquaTheme saved && saved != Theme || sender is Control owner && owner != source) return;
                Theme = source == null ? Theme : AquaTheme.For(source);
                Settings = TestSettings ?? GlassSettings.Load(Theme);
                foreach (var pair in menus.ToArray())
                    if (pair.Key.Visible)
                    {
                        pair.Value.Refresh(pair.Key);
                        pair.Key.Invalidate();
                    }
            }

            private void Watch(Control control)
            {
                watched.Add(control);
                control.Invalidated += Invalidated;
                control.LocationChanged += Changed;
                control.SizeChanged += Changed;
                if (control is DataGridView grid) grid.Scroll += Changed;
                foreach (Control child in control.Controls) Watch(child);
            }

            private void Changed(object sender, EventArgs args)
            {
                if (capturing || disposed || menus.Count == 0) return;
                dirty = true;
                if (!rendering && !timer.Enabled) timer.Start();
            }

            private void Invalidated(object sender, InvalidateEventArgs args)
            {
                if (capturing || menus.Count == 0 || !(sender is Control control) || !control.Visible) return;
                var dirty = control.RectangleToScreen(args.InvalidRect.IsEmpty ? control.ClientRectangle : args.InvalidRect);
                if (menus.Values.Any(menu => {
                    int margin = menu.optics?.Margin ?? 0;
                    return Rectangle.Inflate(menu.rasterAt, margin, margin).IntersectsWith(dirty);
                }))
                    Changed(sender, args);
            }

            private async void Capture(object sender, EventArgs args)
            {
                timer.Stop();
                if (disposed || source.IsDisposed || !source.Visible || menus.Count == 0 || rendering) return;
                dirty = false;
                capturing = true;
                var requests = new System.Collections.Generic.List<Tuple<ToolStripDropDown, GlassPopup, MenuGlass.Optics, Rectangle>>();
                GlassBackdrop next;
                var clock = System.Diagnostics.Stopwatch.StartNew();
                try
                {
                    Rectangle area = menus.Keys.Where(popup => popup.Visible && !popup.IsDisposed)
                        .Select(popup => popup.RectangleToScreen(popup.ClientRectangle))
                        .Aggregate(Rectangle.Empty, (a, b) => a.IsEmpty ? b : Rectangle.Union(a, b));
                    if (area.IsEmpty) return;
                    int margin = menus.Values.Max(item => item.optics?.Margin ?? 0);
                    next = GlassBackdrop.CaptureWindow(source, screen ?? initial, Rectangle.Inflate(area, margin, margin));
                    if (next == null) return;
                    Current = next;
                    foreach (var pair in menus.ToArray())
                    {
                        var item = pair.Value;
                        var popup = pair.Key;
                        if (!item.opened || !popup.Visible || popup.IsDisposed) continue;
                        item.PlaceSubmenu(popup);
                        var bounds = popup.RectangleToScreen(popup.ClientRectangle);
                        if (item.rasterAt != bounds || item.optics == null)
                        {
                            item.backdrop = next;
                            item.Refresh(popup, backdropChanged: true);
                            popup.Invalidate();
                        }
                        else if (next.DiffersFrom(item.backdrop, Rectangle.Inflate(bounds, margin, margin)))
                            requests.Add(Tuple.Create(popup, item, item.optics, bounds));
                    }
                }
                finally { capturing = false; }
                if (requests.Count == 0) return;
                double captureMs = clock.Elapsed.TotalMilliseconds;
                rendering = true;
                try
                {
                    foreach (var request in requests)
                    {
                        var popup = request.Item1;
                        var item = request.Item2;
                        var plan = request.Item3;
                        var bounds = request.Item4;
                        clock.Restart();
                        Bitmap image = await Task.Run(() => plan.Render(next, bounds.Location));
                        if (disposed || !item.opened || popup.IsDisposed || item.scene != this ||
                            item.optics != plan || item.rasterAt != bounds)
                        {
                            image.Dispose();
                            continue;
                        }
                        item.surface?.Dispose();
                        item.surface = image;
                        item.backdrop = next;
                        item.RasterCount++;
                        popup.Invalidate();
                        if (Environment.GetEnvironmentVariable("ATS_GLASS_TIMINGS") == "1")
                            Console.WriteLine("GLASS capture {0:F1} ms, raster {1:F1} ms", captureMs, clock.Elapsed.TotalMilliseconds);
                    }
                }
                catch (Exception error) when (error is ExternalException || error is InvalidOperationException || error is ArgumentException)
                { System.Diagnostics.Trace.TraceWarning("Glass backdrop: {0}", error.Message); }
                finally
                {
                    rendering = false;
                    if (!disposed && dirty && menus.Count > 0) timer.Start();
                }
            }

            internal void Add(ToolStripDropDown menu, GlassPopup state)
            {
                menus[menu] = state;
                if (menus.Count > 1 && timer != null)
                {
                    var bounds = menu.RectangleToScreen(menu.ClientRectangle);
                    if (Current != null && !Current.Bounds.Contains(bounds)) Changed(menu, EventArgs.Empty);
                }
            }
            internal void Remove(ToolStripDropDown menu) => menus.Remove(menu);

            internal GlassBackdrop BackdropFor(Rectangle bounds, int margin)
            {
                Rectangle required = Rectangle.Inflate(bounds, margin, margin);
                if (source == null || Current == null || Current.Bounds.Contains(required)) return Current;
                // A newly opened child can be outside the last dynamic capture.
                // Paint the uncovered client region from its owner, never from
                // the screen while the parent menu is already visible.
                return GlassBackdrop.CaptureWindow(source, screen ?? initial, required) ?? Current;
            }

            public void Dispose()
            {
                disposed = true;
                GlassSettings.Changed -= MaterialChanged;
                if (timer == null) return;
                timer.Stop();
                timer.Dispose();
                foreach (var control in watched)
                {
                    control.Invalidated -= Invalidated;
                    control.LocationChanged -= Changed;
                    control.SizeChanged -= Changed;
                    if (control is DataGridView grid) grid.Scroll -= Changed;
                }
                watched.Clear();
                menus.Clear();
            }
        }

        private static readonly ConditionalWeakTable<ToolStripDropDown, GlassPopup> Menus =
            new ConditionalWeakTable<ToolStripDropDown, GlassPopup>();
        [DllImport("user32.dll")]
        private static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y,
            int width, int height, uint flags);
        private GlassBackdrop backdrop;
        private Scene scene;
        private bool ownsScene;
        private Bitmap surface;
        private Rectangle rasterAt;
        private GlassContour contour;
        private MenuGlass.Optics optics;
        private Region region;
        private GlassShadow shadow;
        private GlassSettings settings;
        private AquaTheme theme;
        private bool opened, initialized, pending, preparingFirstPaint;
        private System.Diagnostics.Stopwatch openingClock;
        private double backdropMilliseconds;
        private static readonly bool ProfileOpening = Environment.GetEnvironmentVariable("ATS_GLASS_TIMINGS") == "1";
        internal static bool RawDiagnostics;
        internal static bool TestFullOpeningCapture;
        internal static GlassSettings TestSettings;
        internal int RasterCount { get; private set; }
        internal GlassBackdrop Backdrop => backdrop;
        internal Rectangle RasterBounds => rasterAt;
        internal Bitmap Surface => surface;
        internal bool ShadowShown => shadow != null;
        internal MenuGlass.ShadowMask Projection { get; private set; }
        internal bool SharesScene(GlassPopup other) => scene != null && ReferenceEquals(scene, other.scene);
        internal bool SharesMaterial(GlassPopup other) => settings != null && ReferenceEquals(settings, other.settings);

        internal static GlassPopup For(ToolStripDropDown popup) => Menus.GetValue(popup, menu => new GlassPopup(menu));

        private GlassPopup(ToolStripDropDown popup)
        {
            popup.DropShadowEnabled = false;
            popup.Opening += (_, args) => {
                if (args.Cancel && popup.Items.Count == 0) return;
                if (ProfileOpening) openingClock = System.Diagnostics.Stopwatch.StartNew();
                Prepare(popup);
                if (openingClock != null) backdropMilliseconds = openingClock.Elapsed.TotalMilliseconds;
                // A later Opening handler may cancel without a Closed event.
                if (popup.IsHandleCreated)
                    popup.BeginInvoke(new Action(() => {
                        if (!opened && !popup.IsDisposed && initialized) Release(popup, false);
                    }));
            };
            popup.Opened += (_, args) => {
                double openedAt = openingClock?.Elapsed.TotalMilliseconds ?? 0;
                opened = true;
                PlaceSubmenu(popup);
                scene?.Add(popup, this);
                Refresh(popup);
                popup.Invalidate();
                if (openingClock != null)
                {
                    if (ownsScene && popup.OwnerItem is ToolStripDropDownButton)
                        Console.WriteLine("TOP GLASS '{0}' backdrop={1:F1}ms opened={2:F1}ms surface={3:F1}ms",
                            popup.OwnerItem.Text, backdropMilliseconds, openedAt, openingClock.Elapsed.TotalMilliseconds);
                    openingClock = null;
                }
            };
            popup.LocationChanged += (_, args) => QueueRefresh(popup);
            popup.SizeChanged += (_, args) => QueueRefresh(popup);
            popup.Closed += (_, args) => Release(popup, false);
            popup.Disposed += (_, args) => Release(popup, true);
        }

        private static Control PopupSource(ToolStripDropDown popup) =>
            (popup as ContextMenuStrip)?.SourceControl ?? popup.OwnerItem?.Owner;

        private void Prepare(ToolStripDropDown popup)
        {
            Release(popup, false);
            initialized = true;
            // A submenu inherits the original screen pixels. The parent and its shadow cannot enter its sample.
            var source = PopupSource(popup);
            if (source is ToolStripDropDown parent)
            {
                var owner = For(parent);
                scene = owner.scene;
                backdrop = scene?.Current ?? owner.backdrop;
                return;
            }
            var anchor = Cursor.Position;
            if (popup.OwnerItem?.Owner != null)
                anchor = popup.OwnerItem.Owner.PointToScreen(popup.OwnerItem.Bounds.Location);
            else if (source != null && !source.RectangleToScreen(source.ClientRectangle).Contains(anchor))
                anchor = source.PointToScreen(new Point(source.Width / 2, source.Height / 2));
            var screen = Screen.FromPoint(anchor).Bounds;
            var area = Rectangle.Intersect(Rectangle.Inflate(screen, 256, 256), SystemInformation.VirtualScreen);
            bool topMenu = !RawDiagnostics && !TestFullOpeningCapture &&
                popup.OwnerItem is ToolStripDropDownButton && popup.OwnerItem.Owner != null;
            if (topMenu)
            {
                var preferred = popup.GetPreferredSize(Size.Empty);
                var around = new Rectangle(anchor, preferred);
                around.Inflate(140, 140);
                if (screen.Right - around.Right < 0 || screen.Bottom - around.Bottom < 0)
                    around = Rectangle.Union(around, new Rectangle(
                        anchor.X - preferred.Width - 140, anchor.Y - preferred.Height - 140, preferred.Width + 280, preferred.Height + 280));
                area = Rectangle.Intersect(area, around);
            }
            var capture = GlassBackdrop.Capture(area) ?? GlassBackdrop.Capture(screen);
            var form = source?.FindForm() ?? Form.ActiveForm;
            if (form != null && capture != null && !capture.HasDetail(form.RectangleToScreen(form.ClientRectangle)))
                capture = null;
            backdrop = capture ?? GlassBackdrop.CaptureWindow(form, requested: topMenu ? (Rectangle?)area : null);
            scene = new Scene(RawDiagnostics ? null : form, source, capture, backdrop);
            ownsScene = true;
        }

        internal static Point SubmenuPosition(Rectangle item, Rectangle parent, Size size, Rectangle work)
        {
            int right = parent.Right - 4, left = parent.Left + 4 - size.Width;
            int x = right + size.Width <= work.Right || left < work.Left && work.Right - right >= parent.Left - work.Left
                ? right : left;
            int y = item.Top - 3;
            return new Point(Math.Max(work.Left, Math.Min(work.Right - size.Width, x)),
                Math.Max(work.Top, Math.Min(work.Bottom - size.Height, y)));
        }

        private void PlaceSubmenu(ToolStripDropDown popup)
        {
            if (!(popup.OwnerItem?.Owner is ToolStripDropDown parent) || popup.ClientSize.IsEmpty) return;
            var item = parent.RectangleToScreen(popup.OwnerItem.Bounds);
            var parentBounds = parent.RectangleToScreen(parent.ClientRectangle);
            var screen = Screen.FromRectangle(item).WorkingArea;
            Point position = SubmenuPosition(item, parentBounds, popup.Size, screen);
            if (position != popup.RectangleToScreen(popup.ClientRectangle).Location)
                SetWindowPos(popup.Handle, IntPtr.Zero, position.X, position.Y, 0, 0, 0x0015);
        }

        private void QueueRefresh(ToolStripDropDown popup)
        {
            if (!opened || pending || !popup.IsHandleCreated || popup.IsDisposed) return;
            pending = true;
            popup.BeginInvoke(new Action(() => {
                pending = false;
                if (!opened || popup.IsDisposed) return;
                PlaceSubmenu(popup);
                Refresh(popup);
                popup.Invalidate();
            }));
        }

        private void Release(ToolStripDropDown popup, bool disposing)
        {
            opened = initialized = false;
            scene?.Remove(popup);
            if (ownsScene) scene?.Dispose();
            scene = null;
            ownsScene = false;
            surface?.Dispose();
            surface = null;
            shadow?.Dispose();
            shadow = null;
            Projection = null;
            if (region != null)
            {
                if (!disposing) popup.Region = null;
                region.Dispose();
            }
            region = null;
            contour = null;
            optics = null;
            backdrop = null;
            rasterAt = Rectangle.Empty;
        }

        private void Refresh(ToolStripDropDown popup, bool backdropChanged = false)
        {
            var size = popup.ClientSize;
            if (size.Width < 2 || size.Height < 2) return;
            var bounds = popup.RectangleToScreen(popup.ClientRectangle);
            var current = scene?.Theme ?? AquaTheme.For(popup);
            var nextSettings = scene?.Settings ?? TestSettings ?? GlassSettings.Load(current);
            bool geometryChanged = contour == null || contour.Size != size;
            if (geometryChanged)
            {
                using (var graphics = popup.CreateGraphics()) contour = new GlassContour(size, graphics.DpiX / 96f);
                var nextRegion = contour.CreateRegion();
                popup.Region = nextRegion;
                region?.Dispose();
                region = nextRegion;
            }
            if (!backdropChanged && !geometryChanged && surface != null && rasterAt == bounds && theme == current &&
                ReferenceEquals(settings, nextSettings)) return;

            bool projectShadow = rasterAt != bounds || theme != current || !ReferenceEquals(settings, nextSettings);
            bool updateOptics = optics == null || geometryChanged || theme != current || !ReferenceEquals(settings, nextSettings);
            theme = current;
            settings = nextSettings;
            rasterAt = bounds;
            surface?.Dispose();
            if (RawDiagnostics)
                surface = MenuGlass.Render(contour, backdrop, bounds.Location, theme, settings, raw: true, window: true);
            else
            {
                if (updateOptics) optics = new MenuGlass.Optics(contour, theme, settings, window: true);
                if (!backdropChanged && !ownsScene)
                    backdrop = scene?.BackdropFor(bounds, optics.Margin) ?? backdrop;
                surface = optics.Render(backdrop, bounds.Location);
            }
            RasterCount++;
            if (!projectShadow) return;
            shadow?.Dispose();
            shadow = null;
            Projection = null;
            if (!RawDiagnostics && settings.Values[4] > 0 && popup.Visible)
            {
                Projection = MenuGlass.Project(contour, theme, settings.Values[4]);
                shadow = new GlassShadow();
                if (!shadow.Show(popup.Handle, Point.Subtract(bounds.Location, new Size(Projection.Padding, Projection.Padding)),
                    Projection.Size, Projection.Pixels))
                {
                    shadow.Dispose();
                    shadow = null;
                }
            }
        }

        internal void Paint(Graphics graphics, ToolStripDropDown popup, AquaTheme current)
        {
            // WinForms can paint a visible dropdown before raising Opened.
            if (initialized && surface == null && popup.Visible && !preparingFirstPaint)
            {
                preparingFirstPaint = true;
                try
                {
                    PlaceSubmenu(popup);
                    Refresh(popup);
                }
                finally { preparingFirstPaint = false; }
            }
            if (surface != null) graphics.DrawImageUnscaled(surface, Point.Empty);
        }

        internal void PaintItem(Graphics graphics, Rectangle itemBounds)
        {
            if (surface == null) return;
            var state = graphics.Save();
            graphics.SetClip(new Rectangle(Point.Empty, itemBounds.Size), CombineMode.Intersect);
            graphics.DrawImageUnscaled(surface, -itemBounds.X, -itemBounds.Y);
            graphics.Restore(state);
        }
    }

    internal static class MenuGlass
    {
        internal sealed class ShadowMask
        {
            internal readonly int Padding;
            internal readonly Size Size;
            internal readonly int[] Pixels;
            internal ShadowMask(int padding, Size size)
            {
                Padding = padding;
                Size = size;
                Pixels = new int[size.Width * size.Height];
            }
        }

        internal static int[] Pixels(Bitmap bitmap)
        {
            var region = new Rectangle(Point.Empty, bitmap.Size);
            var result = new int[region.Width * region.Height];
            var map = bitmap.LockBits(region, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            try
            {
                if (map.Stride == region.Width * 4) Marshal.Copy(map.Scan0, result, 0, result.Length);
                else for (int y = 0; y < region.Height; y++)
                    Marshal.Copy(IntPtr.Add(map.Scan0, y * map.Stride), result, y * region.Width, region.Width);
            }
            finally { bitmap.UnlockBits(map); }
            return result;
        }

        internal static Bitmap FromPixels(Size size, int[] pixels)
        {
            var bitmap = new Bitmap(size.Width, size.Height, PixelFormat.Format32bppArgb);
            var map = bitmap.LockBits(new Rectangle(Point.Empty, size), ImageLockMode.WriteOnly, bitmap.PixelFormat);
            try { Marshal.Copy(pixels, 0, map.Scan0, pixels.Length); }
            finally { bitmap.UnlockBits(map); }
            return bitmap;
        }

        internal sealed class Optics
        {
            private struct Ray
            {
                internal int Source, Material;
                internal float FractionX, FractionY;
                internal float RedX, RedY, FilterX, FilterY;
                internal byte Alpha, Transmission, Fringe;
            }

            private const float GlintWidth = 1.55f;
            private readonly Ray[] rays;
            private readonly Size size;
            private readonly int tint, radius, margin, stride, sampleHeight;
            internal int Margin => margin;

            internal Optics(GlassContour contour, AquaTheme theme, GlassSettings settings, bool window, bool reference = false)
            {
                size = contour.Size;
                tint = (theme.IsDark ? Color.FromArgb(45, 54, 63) : Color.FromArgb(242, 247, 251)).ToArgb();
                float scale = contour.Scale;
                radius = (int)Math.Round(settings.Values[1] * .25f * scale);
                float displacement = settings.Values[2] * scale;
                float dispersion = settings.Values[7] * scale;
                float halfSide = Math.Min(size.Width, size.Height) * .5f;
                float width = Math.Min(settings.Values[5] * scale, Math.Max(1, halfSide - 1));
                float mirror = settings.Values[6] / 100f;
                margin = (int)Math.Ceiling(radius * 2 + Math.Max(0, displacement - halfSide) +
                    dispersion + (displacement > width * .8f ? 12 * scale : 0) + 3);
                stride = size.Width + margin * 2;
                sampleHeight = size.Height + margin * 2;
                rays = new Ray[size.Width * size.Height];

                float opacity = settings.Values[0] / 100f;
                float shine = settings.Values[3] / 100f;
                int upper = (theme.IsDark ? Color.FromArgb(53, 64, 75) : Color.FromArgb(251, 253, 255)).ToArgb();
                int lower = (theme.IsDark ? Color.FromArgb(41, 50, 59) : Color.FromArgb(223, 233, 241)).ToArgb();
                for (int y = 0; y < size.Height; y++)
                {
                    float py = y + .5f;
                    int body = Blend(upper, lower, Smooth(py / size.Height));
                    for (int x = 0; x < size.Width; x++)
                    {
                        float px = x + .5f;
                        float field = contour.Distance(px, py);
                        float depth = Math.Abs(field) / scale;
                        float depthPx = Math.Abs(field);
                        float bend = LensOffset(depthPx, width, displacement, mirror, reference);
                        float chroma = dispersion * Smooth(1 - depthPx / Math.Min(12 * scale, width));
                        float nX = 0, nY = 0;
                        if (bend > 0 || chroma > 0 || (shine > 0 && depth < GlintWidth))
                        {
                            // A wider footprint makes the corner normal and its curvature
                            // continuous through the rounded-to-straight transition.
                            float step = Math.Max(3 * scale, depthPx * .35f);
                            float right = contour.Distance(px + step, py), left = contour.Distance(px - step, py);
                            float bottom = contour.Distance(px, py + step), top = contour.Distance(px, py - step);
                            nX = (right - left) / (2 * step);
                            nY = (bottom - top) / (2 * step);
                            if (bend > 0)
                            {
                                // Avoid tangential ray crowding at a convex corner. The
                                // straight-edge profile is unchanged and still folds in depth.
                                float curvature = Math.Max(0, (right + left + bottom + top - 4 * field) / (step * step));
                                bend /= 1 + bend * curvature;
                            }
                        }
                        // SDF gradient points outward. Reverse it for an inward background lookup.
                        float sx = x + margin - nX * bend;
                        float sy = y + margin - nY * bend;
                        int ix = (int)sx, iy = (int)sy;
                        float filter = 0;
                        if (bend > 0 && displacement > width * .8f)
                        {
                            float span = (1 + LensOffset(depthPx + .5f, width, displacement, mirror, reference) -
                                LensOffset(depthPx - .5f, width, displacement, mirror, reference));
                            filter = Math.Min(12 * scale, Math.Max(0, (Math.Abs(span) - 1) * .25f));
                        }
                        float glint = Smooth(1 - depth / GlintWidth) * Math.Max(0, -.42f * nX - .88f * nY) *
                            shine * (theme.IsDark ? .49f : .39f);
                        float transmission = (1 - opacity) * (1 - glint);
                        byte coverage = ByteCoverage(.5f - field);
                        rays[y * size.Width + x] = new Ray {
                            Source = iy * stride + ix, FractionX = sx - ix, FractionY = sy - iy,
                            RedX = -nX * chroma, RedY = -nY * chroma, FilterX = nX * filter, FilterY = nY * filter,
                            Material = Blend(body, Color.White.ToArgb(), glint / Math.Max(.01f, 1 - transmission)),
                            Transmission = ByteCoverage(transmission),
                            Alpha = window ? (field <= 0 ? (byte)255 : (byte)0) : coverage,
                            Fringe = window ? coverage : (byte)255
                        };
                    }
                }
            }

            // A display-space lens profile, independent of the material layers.
            // The zero-mirror model bounds the maximum slope below one without clipping individual rays.
            internal static float LensOffset(float depth, float width, float amplitude, float mirror, bool reference = false)
            {
                float remaining = Math.Max(0, 1 - Math.Max(0, depth) / width);
                float quadratic = amplitude * remaining * remaining;
                if (reference) return quadratic;
                float strong = quadratic * (.5f + .5f * remaining);
                float ordinary = strong / (1 + 2.5f * amplitude / width);
                return ordinary + (strong - ordinary) * mirror;
            }

            private static byte ByteCoverage(float value) => (byte)Math.Max(0, Math.Min(255, (int)(value * 255 + .5f)));

            internal Bitmap Render(GlassBackdrop backdrop, Point origin)
            {
                var pixels = new int[rays.Length];
                int[] background = null;
                if (backdrop != null)
                {
                    var area = new Rectangle(origin.X - margin, origin.Y - margin, stride, sampleHeight);
                    var input = backdrop.Read(area, tint);
                    background = radius == 0 ? input : Blur(input, stride, sampleHeight, radius);
                }
                for (int i = 0; i < pixels.Length; i++)
                {
                    var ray = rays[i];
                    if (ray.Alpha == 0) continue;
                    int sample = background == null || ray.Transmission == 0 ? tint :
                        Sample(background, stride, ray.Source, ray.FractionX, ray.FractionY);
                    if (background != null && ray.Transmission > 0)
                    {
                        if (ray.RedX != 0 || ray.RedY != 0)
                        {
                            int red = SampleOffset(background, ray, ray.RedX, ray.RedY);
                            int blue = SampleOffset(background, ray, -ray.RedX, -ray.RedY);
                            sample = (red & 0xff0000) | (sample & 0xff00) | (blue & 255);
                        }
                        if (ray.FilterX != 0 || ray.FilterY != 0)
                        {
                            int near = SampleOffset(background, ray, ray.FilterX, ray.FilterY);
                            int far = SampleOffset(background, ray, -ray.FilterX, -ray.FilterY);
                            sample = Blend(sample, Blend(near, far, .5f), .5f);
                        }
                    }
                    int color = Blend(ray.Material, sample, ray.Transmission / 255f);
                    if (background != null && ray.Fringe < 255)
                        color = Blend(backdrop.At(origin.X + i % size.Width, origin.Y + i / size.Width, tint),
                            color, ray.Fringe / 255f);
                    pixels[i] = (color & 0xffffff) | ray.Alpha << 24;
                }
                return FromPixels(size, pixels);
            }

            private int SampleOffset(int[] background, Ray ray, float x, float y)
            {
                x += ray.FractionX;
                y += ray.FractionY;
                int ix = (int)Math.Floor(x), iy = (int)Math.Floor(y);
                return Sample(background, stride, ray.Source + ix + iy * stride, x - ix, y - iy);
            }
        }

        internal static Bitmap Render(GlassContour contour, GlassBackdrop backdrop, Point origin,
            AquaTheme theme, GlassSettings settings, bool raw = false, bool window = false)
        {
            if (!raw) return new Optics(contour, theme, settings, window).Render(backdrop, origin);
            int tint = (theme.IsDark ? Color.FromArgb(45, 54, 63) : Color.FromArgb(242, 247, 251)).ToArgb();
            var area = new Rectangle(origin, contour.Size);
            var pixels = backdrop?.Read(area, tint) ?? Enumerable.Repeat(tint, area.Width * area.Height).ToArray();
            for (int i = 0; i < pixels.Length; i++) pixels[i] |= unchecked((int)0xff000000);
            return FromPixels(area.Size, pixels);
        }

        internal static ShadowMask Project(GlassContour contour, AquaTheme theme, int intensity)
        {
            float scale = contour.Scale;
            int padding = (int)Math.Ceiling(18f * scale);
            var mask = new ShadowMask(padding, new Size(contour.Size.Width + 2 * padding, contour.Size.Height + 2 * padding));
            for (int y = 0; y < mask.Size.Height; y++)
            for (int x = 0; x < mask.Size.Width; x++)
            {
                float distance = Math.Max(0, contour.Distance(x - padding - .6f * scale, y - padding - 2.4f * scale));
                float contact = Smooth(1f - distance / (4.6f * scale));
                float ambient = Smooth(1f - distance / (14.2f * scale));
                int alpha = (int)(intensity * (theme.IsDark ? 1.34f : 1.1f) * (.28f * contact + .72f * ambient));
                mask.Pixels[y * mask.Size.Width + x] = alpha << 24;
            }
            return mask;
        }

        private static float Smooth(float t)
        {
            t = Math.Max(0, Math.Min(1, t));
            return t * t * (3 - 2 * t);
        }

        private static int Blend(int a, int b, float amount)
        {
            return unchecked((int)0xff000000) | Channel(a >> 16, b >> 16, amount) << 16 |
                Channel(a >> 8, b >> 8, amount) << 8 | Channel(a, b, amount);
        }

        private static int Channel(int a, int b, float amount) =>
            (int)((a & 255) * (1f - amount) + (b & 255) * amount + .5f);

        private static int Sample(int[] data, int stride, int row, float x, float y)
        {
            if (x == 0 && y == 0) return data[row];
            return Blend(Blend(data[row], data[row + 1], x),
                Blend(data[row + stride], data[row + stride + 1], x), y);
        }

        private static int[] Blur(int[] input, int width, int height, int radius)
        {
            var temp = new int[input.Length];
            var output = new int[input.Length];
            BlurPass(input, temp, width, height, radius, false);
            BlurPass(temp, output, height, width, radius, true);
            BlurPass(output, temp, width, height, radius, false);
            BlurPass(temp, output, height, width, radius, true);
            return output;
        }

        private static void BlurPass(int[] input, int[] output, int length, int lines, int radius, bool vertical)
        {
            int step = vertical ? lines : 1, stride = vertical ? 1 : length, divisor = radius * 2 + 1;
            for (int line = 0; line < lines; line++)
            {
                int start = line * stride, r = 0, g = 0, b = 0;
                for (int offset = -radius; offset <= radius; offset++)
                {
                    int pixel = input[start + step * Math.Max(0, Math.Min(length - 1, offset))];
                    r += (pixel >> 16) & 255; g += (pixel >> 8) & 255; b += pixel & 255;
                }
                for (int i = 0; i < length; i++)
                {
                    output[start + i * step] = (r / divisor << 16) | (g / divisor << 8) | b / divisor;
                    int add = input[start + step * Math.Min(length - 1, i + radius + 1)];
                    int remove = input[start + step * Math.Max(0, i - radius)];
                    r += ((add >> 16) & 255) - ((remove >> 16) & 255);
                    g += ((add >> 8) & 255) - ((remove >> 8) & 255);
                    b += (add & 255) - (remove & 255);
                }
            }
        }
    }

    internal sealed partial class Editor
    {
        private sealed class GlassPreview : Control
        {
            internal GlassPreview() { DoubleBuffered = true; ResizeRedraw = true; }
        }

        private void ShowMenuMaterial()
        {
            var theme = AquaTheme.For(this);
            var settings = GlassSettings.Load(theme);
            bool touched = false;
            using (var window = new AquaDialog("菜单材质", new Size(702, 426), Font, resizable: true))
            using (var sample = new Bitmap(276, 258, PixelFormat.Format32bppArgb))
            {
                using (var graphics = Graphics.FromImage(sample))
                {
                    graphics.Clear(theme.Paper);
                    using (var line = new Pen(theme.Grid))
                    {
                        for (int y = 18; y < sample.Height; y += 20) graphics.DrawLine(line, 0, y, sample.Width, y);
                        for (int x = 20; x < sample.Width; x += 36) graphics.DrawLine(line, x, 0, x, sample.Height);
                    }
                    using (var brush = new SolidBrush(theme.Selection)) graphics.FillRectangle(brush, 70, 42, 160, 30);
                    using (var brush = new SolidBrush(Color.FromArgb(178, 125, 156))) graphics.FillRectangle(brush, 0, 103, 103, 24);
                    using (var brush = new SolidBrush(theme.Accent)) graphics.FillEllipse(brush, -11, 72, 60, 52);
                    TextRenderer.DrawText(graphics, "A   1   2   3", Font, new Point(42, 52), theme.Text);
                    using (var face = new Font(Font.FontFamily, 28, FontStyle.Bold))
                        TextRenderer.DrawText(graphics, "GLASS 123", face, new Point(26, 145), theme.Text);
                }

                var backdrop = new GlassBackdrop(sample, Point.Empty);
                var content = new TableLayoutPanel { ColumnCount = 2, RowCount = 1 };
                content.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
                content.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 292));
                var rows = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 3, RowCount = 9, Margin = Padding.Empty };
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 61));
                content.Controls.Add(rows, 0, 0);
                string[] names = { "背景不透明度", "背景模糊", "折射强度", "边缘高光", "阴影强度", "折射宽度", "镜像折射", "色散强度" };
                string[] units = { "%", "%", " px", "%", "%", " px", "%", " px" };
                int[] order = { 0, 1, 2, 5, 6, 7, 3, 4 };
                var sliders = new SheetScroll[names.Length];
                var preview = new GlassPreview { Dock = DockStyle.Fill, Margin = new Padding(16, 0, 0, 0), AccessibleName = "菜单材质预览" };
                preview.Paint += (_, args) => {
                    var area = new Rectangle(18, 20, Math.Max(1, Math.Min(sample.Width, preview.ClientSize.Width) - 42), 180);
                    var contour = new GlassContour(area.Size, args.Graphics.DpiX / 96f);
                    args.Graphics.DrawImageUnscaled(sample, 0, 0);
                    var shadow = MenuGlass.Project(contour, theme, settings.Values[4]);
                    using (var projected = MenuGlass.FromPixels(shadow.Size, shadow.Pixels))
                        args.Graphics.DrawImageUnscaled(projected, area.Left - shadow.Padding, area.Top - shadow.Padding);
                    using (var rendered = MenuGlass.Render(contour, backdrop, area.Location, theme, settings))
                        args.Graphics.DrawImageUnscaled(rendered, area.Location);
                    string[] labels = { "前往本层第一张画", "✓  秒数分隔线", "主题    ›" };
                    for (int i = 0; i < labels.Length; i++)
                        TextRenderer.DrawText(args.Graphics, labels[i], Font, new Point(area.Left + 10, area.Top + 12 + i * 30), theme.Text);
                };
                content.Controls.Add(preview, 1, 0);
                for (int row = 0; row < names.Length; row++)
                {
                    int i = order[row], index = i, start = GlassSettings.Minimum(i);
                    rows.RowStyles.Add(new RowStyle(SizeType.Absolute, 34));
                    var label = new Label { AutoSize = true, Text = names[i], Anchor = AnchorStyles.Left };
                    var value = new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleCenter,
                        Text = settings.Values[i] + units[i] };
                    var slider = new SheetScroll(slider: true) { Height = 18, Anchor = AnchorStyles.Left | AnchorStyles.Right,
                        AccessibleName = names[i] };
                    int thumb = i == 7 ? 1 : 10;
                    slider.SetRange(GlassSettings.Maximum(i) + thumb - start, thumb);
                    slider.Value = settings.Values[i] - start;
                    slider.ValueChanged += delegate {
                        touched = true;
                        settings.Values[index] = slider.Value + start;
                        value.Text = settings.Values[index] + units[index];
                        preview.Invalidate();
                    };
                    sliders[i] = slider;
                    rows.Controls.Add(label, 0, row);
                    rows.Controls.Add(slider, 1, row);
                    rows.Controls.Add(value, 2, row);
                }
                rows.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
                var actions = DialogActions();
                var done = new AquaButton("完成", 74, true);
                var reset = new AquaButton("恢复默认", 86);
                done.Click += delegate { window.Close(); };
                reset.Click += delegate {
                    touched = true;
                    var defaults = GlassSettings.Default(theme);
                    for (int i = 0; i < sliders.Length; i++) sliders[i].Value = defaults.Values[i] - GlassSettings.Minimum(i);
                };
                actions.Controls.Add(done);
                actions.Controls.Add(reset);
                MountAquaDialog(window, content, actions);
                window.AcceptButton = done;
                ShowThemed(window);
                if (touched) settings.Save(theme);
            }
        }
    }
}
