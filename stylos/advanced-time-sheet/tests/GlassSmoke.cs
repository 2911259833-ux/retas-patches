using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern uint PrivateExtractIcons(string file, int index, int width, int height,
            IntPtr[] icons, uint[] ids, uint count, uint flags);
        [DllImport("user32.dll")]
        private static extern bool DestroyIcon(IntPtr icon);

        private void SmokeAppIcon()
        {
            using (var png = typeof(Editor).Assembly.GetManifestResourceStream("AdvancedTimeSheet.AppIcon.png"))
            {
                if (png == null) return;
                using (var master = new Bitmap(png))
                    if (master.GetPixel(0, 0).A != 0 || master.Width != master.Height)
                        throw new InvalidOperationException("The embedded master lost its original canvas or transparency.");
            }
            using (var shown = Icon.ToBitmap())
            {
                if (shown.GetPixel(0, 0).A != 0 ||
                    !MenuGlass.Pixels(shown).Any(color => (uint)color >> 24 == 255))
                    throw new InvalidOperationException("The window icon did not preserve transparency.");
            }
            foreach (int side in new[] { 16, 20, 24, 32, 40, 48, 64, 128, 256 })
            {
                var result = new IntPtr[1];
                uint count = PrivateExtractIcons(Application.ExecutablePath, 0, side, side, result, new uint[1], 1, 0);
                if (count != 1 || result[0] == IntPtr.Zero)
                    throw new InvalidOperationException("The executable has no " + side + "px icon.");
                try
                {
                    using (var icon = System.Drawing.Icon.FromHandle(result[0]))
                    using (var rendered = icon.ToBitmap())
                        if (rendered.Width != side || rendered.Height != side)
                            throw new InvalidOperationException("Windows returned the wrong icon size.");
                }
                finally { DestroyIcon(result[0]); }
            }
            Console.WriteLine("Approved executable and window icons passed.");
        }

        private static GlassPopup CheckGlassPopup(ToolStripDropDown menu)
        {
            Application.DoEvents();
            menu.Refresh();
            var popup = GlassPopup.For(menu);
            if (!menu.Visible || popup.Surface == null || popup.RasterBounds != menu.RectangleToScreen(menu.ClientRectangle))
                throw new InvalidOperationException("Missing or misaligned glass raster for " + menu.Items[0].Text +
                    ". Visible: " + menu.Visible + "; surface: " + (popup.Surface != null) +
                    "; raster: " + popup.RasterBounds + "; actual: " + menu.RectangleToScreen(menu.ClientRectangle));
            if (menu.Region == null || menu.Region.IsVisible(0, 0) || !menu.Region.IsVisible(menu.Width / 2, menu.Height / 2))
                throw new InvalidOperationException("The menu's native hit region did not follow its contour.");
            return popup;
        }

        private void CaptureGlass(string directory, string name, params ToolStripDropDown[] menus)
        {
            if (directory == null) return;
            Rectangle bounds = menus.Select(menu => GlassPopup.For(menu).RasterBounds).Aggregate(Rectangle.Union);
            var area = Rectangle.Intersect(Rectangle.Inflate(bounds, 25, 25), SystemInformation.VirtualScreen);
            using (var photo = new Bitmap(area.Width, area.Height))
            using (var graphics = Graphics.FromImage(photo))
            {
                graphics.CopyFromScreen(area.Location, Point.Empty, area.Size);
                if (!new GlassBackdrop(photo, area.Location).HasDetail(area))
                {
                    graphics.Clear(BackColor);
                    var origin = PointToScreen(Point.Empty);
                    PaintEditorChildren(this, graphics, Point.Subtract(origin, new Size(area.Location)));
                    foreach (var menu in menus)
                    {
                        var popup = GlassPopup.For(menu);
                        Point offset = Point.Subtract(popup.RasterBounds.Location, new Size(area.Location));
                        var mask = popup.Projection;
                        if (mask != null)
                            using (var shade = MenuGlass.FromPixels(mask.Size, mask.Pixels))
                                graphics.DrawImageUnscaled(shade, offset.X - mask.Padding, offset.Y - mask.Padding);
                        using (var face = new Bitmap(menu.Width, menu.Height))
                        using (var clip = menu.Region.Clone())
                        {
                            menu.DrawToBitmap(face, new Rectangle(Point.Empty, face.Size));
                            clip.Translate(offset.X, offset.Y);
                            var state = graphics.Save();
                            graphics.SetClip(clip, System.Drawing.Drawing2D.CombineMode.Intersect);
                            graphics.DrawImageUnscaled(face, offset);
                            graphics.Restore(state);
                        }
                    }
                }
                photo.Save(Path.Combine(directory, "glass-" + name + ".png"), ImageFormat.Png);
            }
        }

        private void CheckRawGlass(ContextMenuStrip menu, Control source, Point where, string directory, string name)
        {
            Activate();
            source.Focus();
            Application.DoEvents();
            var before = GlassBackdrop.Capture(SystemInformation.VirtualScreen);
            var client = RectangleToScreen(ClientRectangle);
            bool desktop = before != null && before.HasDetail(client);
            if (!desktop) before = GlassBackdrop.CaptureWindow(this);
            if (before == null) throw new InvalidOperationException("The test could not obtain independent screen pixels.");
            GlassPopup.RawDiagnostics = true;
            try
            {
                menu.Show(source, where);
                var popup = CheckGlassPopup(menu);
                var area = popup.RasterBounds;
                if (popup.Backdrop == null)
                    throw new InvalidOperationException("The popup was outside the captured screen.");
                var rendered = MenuGlass.Pixels(popup.Surface);
                var colors = new System.Collections.Generic.HashSet<int>();
                for (int y = 0; y < area.Height; y++)
                for (int x = 0; x < area.Width; x++)
                {
                    if (!before.Bounds.Contains(area.X + x, area.Y + y)) continue;
                    int reference = before.At(area.X + x, area.Y + y, 0);
                    if (reference != rendered[y * area.Width + x])
                        throw new InvalidOperationException("Unfiltered menu sampling differs at screen pixel " + (area.X + x) + ", " + (area.Y + y));
                    colors.Add(reference);
                }
                if (colors.Count < 3) throw new InvalidOperationException("The screen capture has no meaningful background variation.");
                CaptureGlass(directory, name, menu);
                Console.WriteLine("Glass unfiltered " + name + ": " + Rectangle.Intersect(area, before.Bounds).Width * Rectangle.Intersect(area, before.Bounds).Height + " exact " + (desktop ? "screen" : "client") + " pixels.");
            }
            finally
            {
                menu.Close();
                GlassPopup.RawDiagnostics = false;
            }
        }

        private void SmokeGlassMenus(string imageFile)
        {
            string directory = string.IsNullOrEmpty(imageFile) ? null : Path.GetDirectoryName(imageFile);
            var display = focusButton.Owner.Items.OfType<ToolStripDropDownButton>().Single(item => item.Text == "显示");
            var savedBounds = Bounds;
            var clock = Stopwatch.StartNew();
            int shadowChanges = 0;
            try
            {
                for (int appearance = 0; appearance <= 1; appearance++)
                {
                    preferenceTheme = appearance;
                    ApplyTheme();
                    ShowPage(false, false);
                    Application.DoEvents();
                    string theme = appearance == 0 ? "light" : "dark";
                    display.ShowDropDown();
                    var parent = CheckGlassPopup(display.DropDown);
                    if (AquaTheme.For(display.DropDown).IsDark != (appearance == 1))
                        throw new InvalidOperationException("Menu opened with the wrong theme.");
                    CaptureGlass(directory, theme + "-menu-bar", display.DropDown);
                    var trigger = display.DropDown.Items.OfType<ToolStripMenuItem>().First(item => item.HasDropDownItems);
                    trigger.Select();
                    trigger.ShowDropDown();
                    var child = CheckGlassPopup(trigger.DropDown);
                    if (parent.Backdrop == null || child.Backdrop == null || !parent.SharesScene(child) || !parent.SharesMaterial(child))
                        throw new InvalidOperationException("A submenu did not inherit the clean backdrop. Parent visible: " +
                            display.DropDown.Visible + "; parent captured: " + (parent.Backdrop != null) +
                            "; child captured: " + (child.Backdrop != null));
                    var anchor = display.DropDown.RectangleToScreen(trigger.Bounds);
                    var placed = GlassPopup.SubmenuPosition(anchor, parent.RasterBounds, trigger.DropDown.Size,
                        Screen.FromRectangle(anchor).WorkingArea);
                    if (child.RasterBounds.Location != placed || !trigger.Enabled ||
                        !trigger.DropDownItems.Cast<ToolStripItem>().Any(item => item.Enabled))
                        throw new InvalidOperationException("The submenu did not anchor to its enabled owner item. Expected " +
                            placed + "; received " + child.RasterBounds.Location + "; enabled: " + trigger.Enabled);
                    CaptureGlass(directory, theme + "-submenu", display.DropDown, trigger.DropDown);
                    trigger.HideDropDown();
                    display.HideDropDown();

                    display.ShowDropDown();
                    var filter = display.DropDown.Items.OfType<ToolStripMenuItem>().Single(item => item.Text == "清单筛选");
                    filter.Select();
                    filter.ShowDropDown();
                    var people = filter.DropDown.Items.OfType<ToolStripMenuItem>().Single(item => item.Text == "按人员");
                    people.Select();
                    people.ShowDropDown();
                    var level1 = CheckGlassPopup(display.DropDown);
                    var level2 = CheckGlassPopup(filter.DropDown);
                    var level3 = CheckGlassPopup(people.DropDown);
                    if (!level1.SharesMaterial(level2) || !level1.SharesMaterial(level3))
                        throw new InvalidOperationException("The three menu levels did not share the current settings.");
                    CaptureGlass(directory, theme + "-three-levels", display.DropDown, filter.DropDown, people.DropDown);
                    int oldVersion = level3.RasterCount;
                    GlassPopup.TestSettings = new GlassSettings(new[] { 25, 4, 48, 61, 22, 17, 70, 3 });
                    GlassSettings.ThemeChanged(this);
                    if (!level1.SharesMaterial(level2) || !level1.SharesMaterial(level3) || oldVersion == level3.RasterCount)
                        throw new InvalidOperationException("An open nested menu failed to refresh its material.");
                    GlassPopup.TestSettings = null;
                    people.HideDropDown();
                    GlassSettings.ThemeChanged(this);
                    var status = filter.DropDown.Items.OfType<ToolStripMenuItem>().Single(item => item.Text == "按完成状态");
                    status.Select();
                    status.ShowDropDown();
                    var stateMenu = CheckGlassPopup(status.DropDown);
                    if (!level1.SharesMaterial(stateMenu) || !level1.SharesScene(stateMenu))
                        throw new InvalidOperationException("The completion state menu did not share the backdrop and material.");
                    CaptureGlass(directory, theme + "-completion-three-levels", display.DropDown, filter.DropDown, status.DropDown);
                    status.HideDropDown();
                    filter.HideDropDown();
                    display.HideDropDown();

                    var menu = grid.ContextMenuStrip;
                    var data = grid.GetCellDisplayRectangle(grid.CurrentCell.ColumnIndex, grid.CurrentCell.RowIndex, false);
                    var selected = new Point(Math.Max(10, data.Left + 4), Math.Max(grid.ColumnHeadersHeight + 2, data.Top + 4));
                    var blank = new Point(Math.Max(12, grid.Width * 2 / 3), Math.Max(42, grid.Height * 2 / 3));
                    CheckRawGlass(menu, grid, blank, directory, theme + "-raw-blank");
                    menu.Show(grid, blank);
                    var popup = CheckGlassPopup(menu);
                    CaptureGlass(directory, theme + "-blank-cell", menu);
                    menu.Close();
                    grid.Focus();
                    menu.Show(grid, selected);
                    popup = CheckGlassPopup(menu);
                    CaptureGlass(directory, theme + "-selected-cell", menu);
                    var items = menu.Items.OfType<ToolStripMenuItem>().Where(item => item.Available && item.Enabled).ToArray();
                    int revision = popup.RasterCount;
                    var first = items.First();
                    var last = items.Last();
                    for (int i = 0; i < 40; i++)
                    {
                        var item = i % 2 == 0 ? first : last;
                        item.Select();
                        menu.Update();
                    }
                    if (popup.RasterCount != revision) throw new InvalidOperationException("Hover invalidated the glass raster.");
                    CaptureGlass(directory, theme + "-hover-last", menu);
                    first.Select();
                    menu.Update();
                    CaptureGlass(directory, theme + "-hover-first", menu);
                    menu.Close();

                    // Each comparison opens the same real menu twice while holding the other settings fixed.
                    for (int parameter = 0; parameter < 8; parameter++)
                    {
                        int[] low = { 0, 0, 0, 0, 0, GlassSettings.DefaultWidth, 0, 0 };
                        if (parameter == 2) low[6] = 100;
                        if (parameter == 5 || parameter == 6)
                        {
                            low[2] = 60;
                            if (parameter == 5)
                            {
                                low[6] = 100;
                                low[5] = GlassSettings.MinWidth;
                            }
                        }
                        int[] high = (int[])low.Clone();
                        high[parameter] = GlassSettings.Maximum(parameter);
                        GlassPopup.TestSettings = new GlassSettings(low);
                        menu.Show(grid, selected);
                        var atLow = CheckGlassPopup(menu);
                        var pixels = MenuGlass.Pixels(atLow.Surface);
                        if (atLow.ShadowShown) throw new InvalidOperationException("A zero-strength shadow created a window.");
                        if (parameter == 0) CaptureGlass(directory, theme + "-opacity-min", menu);
                        menu.Close();
                        GlassPopup.TestSettings = new GlassSettings(high);
                        menu.Show(grid, selected);
                        var atHigh = CheckGlassPopup(menu);
                        if (parameter != 4 && pixels.SequenceEqual(MenuGlass.Pixels(atHigh.Surface)))
                            throw new InvalidOperationException("Glass setting " + parameter + " did not change the visible raster.");
                        if (parameter == 2)
                        {
                            int middle = atHigh.Surface.Height / 2 * atHigh.Surface.Width + atHigh.Surface.Width / 2;
                            if (pixels[middle] != MenuGlass.Pixels(atHigh.Surface)[middle])
                                throw new InvalidOperationException("Refraction moved the glass center.");
                            int[] warped = MenuGlass.Pixels(atHigh.Surface);
                            int width = atHigh.Surface.Width;
                            int displaced = Enumerable.Range(0, warped.Length).Count(i => {
                                int x = i % width, y = i / width;
                                int edge = Math.Min(Math.Min(x, width - 1 - x), Math.Min(y, atHigh.Surface.Height - 1 - y));
                                return edge >= 5 && edge <= 13 && pixels[i] != warped[i];
                            });
                            if (displaced < 90)
                                throw new InvalidOperationException("Maximum refraction was confined to the glint.");
                            Console.WriteLine(theme + ": " + displaced + " actual menu pixels changed 5–13px inside the edge.");
                        }
                        if (parameter == 4)
                        {
                            if (atHigh.Projection == null) throw new InvalidOperationException("Shadow had no projection.");
                            if (atHigh.ShadowShown) shadowChanges++;
                        }
                        CaptureGlass(directory, theme + "-max-" + parameter, menu);
                        menu.Close();
                    }
                    GlassPopup.TestSettings = null;
                    ShowPage(true, false);
                    Application.DoEvents();
                    var listMenu = drawingGrid.ContextMenuStrip;
                    listMenu.Show(drawingGrid, new Point(45, 45));
                    CheckGlassPopup(listMenu);
                    CaptureGlass(directory, theme + "-drawing-list", listMenu);
                    string[] listOrder = { "前往律表", "透光台", "|", "分配人员", "标记完成", "取消完成", "|", "前往本层第一张画" };
                    if (!listMenu.Items.Cast<ToolStripItem>().Select(item => item is ToolStripSeparator ? "|" : item.Text).SequenceEqual(listOrder))
                        throw new InvalidOperationException("The drawing-list context menu misplaced the light table.");
                    var light = (ToolStripMenuItem)listMenu.Items[1];
                    light.Select();
                    light.ShowDropDown();
                    var lightPopup = CheckGlassPopup(light.DropDown);
                    if (!GlassPopup.For(listMenu).SharesMaterial(lightPopup) ||
                        !light.DropDownItems.OfType<ToolStripMenuItem>().Select(item => item.Text)
                            .SequenceEqual(new[] { "加入当前动画张", "透原画", "跟踪原画" }))
                        throw new InvalidOperationException("Light table actions did not share the parent glass or drawing context.");
                    CaptureGlass(directory, theme + "-light-table", listMenu, light.DropDown);
                    light.HideDropDown();
                    listMenu.Close();
                }

                ShowPage(false, false);
                var workArea = Screen.FromControl(this).WorkingArea;
                Location = new Point(workArea.Left + 23, workArea.Top + 18);
                ClientSize = new Size(940, 580);
                sidebarToggle.PerformClick();
                grid.FirstDisplayedScrollingRowIndex = Math.Min(10, grid.Rows.Count - 1);
                Application.DoEvents();
                Console.WriteLine("Testing compact timeline menu after resize and scrolling.");
                CheckRawGlass(grid.ContextMenuStrip, grid, new Point(grid.Width / 3, grid.Height / 3), directory, "raw-after-layout");
                var context = grid.ContextMenuStrip;
                context.Show(grid, new Point(grid.Width / 3, grid.Height / 4));
                var live = CheckGlassPopup(context);
                string[] menuOrder = { "打开", "在清单中定位", "|", "复制", "剪切", "粘贴", "粘贴到同类列", "清除内容", "|",
                    "前往本层第一张画", "前往本层最后一张画", "|", "分配人员", "取消分配", "透光台", "|", "插入动画…",
                    "锁定动画编号…", "调整后续动画编号…", "|", "指定复用…", "将此循环区段独立 / 恢复复用", "绑定原画参考…" };
                if (!context.Items.Cast<ToolStripItem>().Select(item => item is ToolStripSeparator ? "|" : item.Text).SequenceEqual(menuOrder))
                    throw new InvalidOperationException("Timing context menu is missing the confirmed groups.");
                var assign = context.Items.OfType<ToolStripMenuItem>().Single(item => item.Text == "分配人员");
                Console.WriteLine("Testing compact timeline assignment submenu.");
                assign.Select();
                assign.ShowDropDown();
                var names = CheckGlassPopup(assign.DropDown);
                var itemBounds = context.RectangleToScreen(assign.Bounds);
                var goal = GlassPopup.SubmenuPosition(itemBounds, live.RasterBounds, assign.DropDown.Size,
                    Screen.FromRectangle(itemBounds).WorkingArea);
                if (names.RasterBounds.Location != goal || !live.SharesScene(names) || !assign.Enabled)
                    throw new InvalidOperationException("The assignments submenu was detached in the compact editor.");
                CaptureGlass(directory, "small-assignment-submenu", context, assign.DropDown);
                assign.HideDropDown();
                var before = MenuGlass.Pixels(live.Surface);
                int count = live.RasterCount;
                // Changing selection behind an already visible menu must affect its
                // image without sampling the popup or its native projection.
                var oldColor = grid.ColumnHeadersDefaultCellStyle.BackColor;
                var oldBackground = grid.BackgroundColor;
                grid.BackgroundColor = Color.FromArgb(19, 118, 126);
                grid.GridColor = Color.FromArgb(30, 127, 135);
                grid.ColumnHeadersDefaultCellStyle.BackColor = Color.FromArgb(102, 132, 152);
                grid.Invalidate();
                var wait = Stopwatch.StartNew();
                while (wait.ElapsedMilliseconds < 2000 && MenuGlass.Pixels(live.Surface).SequenceEqual(before))
                {
                    System.Threading.Thread.Sleep(15);
                    Application.DoEvents();
                }
                if (live.RasterCount <= count || MenuGlass.Pixels(live.Surface).SequenceEqual(before))
                    throw new InvalidOperationException("The visible menu did not update when the table behind it repainted.");
                Console.WriteLine("Dynamic backdrop updated after " + wait.ElapsedMilliseconds + " ms in CrossOver.");
                CaptureGlass(directory, "live-background", context);
                int startRow = grid.FirstDisplayedScrollingRowIndex;
                int beforeScroll = live.RasterCount;
                grid.FirstDisplayedScrollingRowIndex = Math.Min(startRow + 7, grid.RowCount - 1);
                wait.Restart();
                while (wait.ElapsedMilliseconds < 1800 && context.Visible && live.RasterCount == beforeScroll)
                {
                    System.Threading.Thread.Sleep(12);
                    Application.DoEvents();
                }
                if (!context.Visible || live.RasterCount <= beforeScroll)
                    throw new InvalidOperationException("The live menu did not track the scrolled timing sheet.");
                Console.WriteLine("Scroll under a visible menu updated after " + wait.ElapsedMilliseconds + " ms.");
                CaptureGlass(directory, "live-scroll", context);
                context.Close();
                grid.BackgroundColor = oldBackground;
                grid.ColumnHeadersDefaultCellStyle.BackColor = oldColor;
                ApplyTheme();
                sidebarToggle.PerformClick();
                ShowFind();
                searchTerm.Text = "1";
                searchTerm.SelectAll();
                searchTerm.ContextMenuStrip.Show(searchTerm, new Point(10, 8));
                CheckGlassPopup(searchTerm.ContextMenuStrip);
                CaptureGlass(directory, "search-text-context", searchTerm.ContextMenuStrip);
                searchTerm.ContextMenuStrip.Close();
                CloseFind();
                var noteTab = DialogControls(navigationBar).OfType<ToolStrip>().SelectMany(strip => strip.Items.Cast<ToolStripItem>())
                    .Single(item => item.AccessibleName == "镜头备注");
                if (!shotNote.Visible) noteTab.PerformClick();
                var noteEdge = new Point(shotNote.Width - 18, 14);
                CheckRawGlass(shotNote.ContextMenuStrip, shotNote, noteEdge, directory, "note-seam-raw");
                shotNote.ContextMenuStrip.Show(shotNote, noteEdge);
                CheckGlassPopup(shotNote.ContextMenuStrip);
                CaptureGlass(directory, "sidebar-note-context", shotNote.ContextMenuStrip);
                shotNote.ContextMenuStrip.Close();
                noteTab.PerformClick();

                Directory.CreateDirectory(projectState);
                string project = Path.Combine(projectState, "glass-recent.ats.json");
                Storage.Save(project, Storage.Encode(Current));
                RememberProject(project, Current);
                ShowRecent();
                Application.DoEvents();
                var card = DialogControls(recentSurface).First(control => Equals(control.Tag, "recent-card"));
                var cardMenu = card.ContextMenuStrip;
                cardMenu.Show(card, new Point(53, 78));
                CheckGlassPopup(cardMenu);
                CaptureGlass(directory, "dark-recent", cardMenu);
                cardMenu.Close();
                DismissRecent();
            }
            finally
            {
                GlassPopup.RawDiagnostics = false;
                GlassPopup.TestSettings = null;
                Bounds = savedBounds;
                preferenceTheme = 0;
                ApplyTheme();
            }

            if (directory != null) CaptureOpticsFixture(directory);
            foreach (float scale in new[] { 1f, 1.25f, 1.5f, 2f })
            {
                var contour = new GlassContour(new Size((int)(190 * scale), (int)(85 * scale)), scale);
                using (var region = contour.CreateRegion())
                    if (region.IsVisible(0, 0) || !region.IsVisible(contour.Size.Width / 2, 0))
                        throw new InvalidOperationException("The contour did not scale.");
                var mask = MenuGlass.Project(contour, AquaTheme.Light, 100);
                int bottom = mask.Padding + contour.Size.Height;
                int middle = mask.Size.Width / 2;
                if (mask.Pixels[bottom * mask.Size.Width + middle] == 0 ||
                    (uint)mask.Pixels[bottom * mask.Size.Width + middle] <= (uint)mask.Pixels[(bottom + 5) * mask.Size.Width + middle] ||
                    mask.Pixels[(mask.Size.Height - 1) * mask.Size.Width + middle] != 0)
                    throw new InvalidOperationException("The projected contour did not soften to zero inside the padding.");
            }
            var work = new Rectangle(-1600, 0, 1600, 860);
            var parentAtEdge = new Rectangle(-200, 730, 195, 116);
            var expected = GlassPopup.SubmenuPosition(new Rectangle(-199, 807, 190, 25), parentAtEdge,
                new Size(250, 142), work);
            if (expected != new Point(-446, 718))
                throw new InvalidOperationException("Left-edge submenu placement failed on a display with a negative origin.");
            Console.WriteLine("Glass menu smoke passed. Native shadow at maximum: " + shadowChanges + "/2; elapsed " + clock.ElapsedMilliseconds + " ms.");
        }

        private void CaptureOpticsFixture(string directory)
        {
            using (var ramp = new Bitmap(260, 240))
            {
                for (int y = 0; y < ramp.Height; y++)
                for (int x = 0; x < ramp.Width; x++)
                    ramp.SetPixel(x, y, Color.FromArgb(y, y, y));
                var origin = new Point(25, 28);
                var contour = new GlassContour(new Size(210, 180), 1);
                var backdrop = new GlassBackdrop(ramp, Point.Empty);
                foreach (int mode in new[] { -1, 0, 100 })
                {
                    var settings = new GlassSettings(new[] { 0, 0, 60, 0, 0, 20, Math.Max(0, mode), 0 });
                    using (var lens = new MenuGlass.Optics(contour, AquaTheme.Light, settings, false,
                        reference: mode < 0).Render(backdrop, origin))
                    {
                        var observed = Enumerable.Range(1, 23).Select(d => lens.GetPixel(105, d).R).ToArray();
                        int reversals = Enumerable.Range(1, observed.Length - 1).Count(i => observed[i] < observed[i - 1]);
                        if ((mode == 0 && reversals != 0) || (mode != 0 && (reversals < 12 || observed[22] <= observed[17])) ||
                            lens.GetPixel(105, 80).R != origin.Y + 80)
                            throw new InvalidOperationException("The rendered ray order or flat center was wrong.");
                        Console.WriteLine("Optical ramp {0}: {1} reversing steps; samples {2}.", mode, reversals,
                            string.Join(",", observed));
                        var curve = Enumerable.Range(0, 25).Select(d => d + MenuGlass.Optics.LensOffset(
                            d, 20, 60, Math.Max(0, mode) / 100f, mode < 0));
                        File.WriteAllLines(Path.Combine(directory, "optics-ray-" + mode + ".csv"),
                            new[] { "depth,sampleDepth" }.Concat(curve.Select((v, i) =>
                                i + "," + v.ToString("0.000", System.Globalization.CultureInfo.InvariantCulture))));
                    }
                }
            }
            using (var scene = new Bitmap(450, 290))
            using (var g = Graphics.FromImage(scene))
            {
                g.Clear(Color.White);
                g.FillRectangle(Brushes.LightSteelBlue, 225, 0, 225, 290);
                g.FillRectangle(Brushes.DodgerBlue, 50, 69, 290, 75);
                for (int x = 8; x < 450; x += 16) g.DrawLine(Pens.SlateGray, x, 0, x, 290);
                for (int y = 8; y < 290; y += 16) g.DrawLine(Pens.SlateGray, 0, y, 450, y);
                for (int x = 80; x < 370; x += 9) g.FillRectangle(Brushes.Black, x, 163, 3, 44);
                using (var large = new Font(Font.FontFamily, 36, FontStyle.Bold))
                    g.DrawString("GLASS 123", large, Brushes.Black, 88, 199);
                for (int i = 0; i < 6; i++)
                {
                    using (var ink = new SolidBrush(Color.FromArgb(226, 236 - i * 16, 182 + i * 11)))
                        g.FillRectangle(ink, 70 + i * 51, 94, 51, 28);
                    g.DrawString((i + 1).ToString(), Font, Brushes.Black, 80 + i * 51, 99);
                }
                var origin = new Point(63, 58);
                var contour = new GlassContour(new Size(324, 192), 1);
                var backdrop = new GlassBackdrop(scene, Point.Empty);
                foreach (int mode in new[] { -1, 0, 100, 108 })
                using (var frame = (Bitmap)scene.Clone())
                using (var target = Graphics.FromImage(frame))
                using (var lens = new MenuGlass.Optics(contour, AquaTheme.Light,
                    new GlassSettings(new[] { 12, 0, 60, 0, 0, 20, mode < 0 ? 0 : Math.Min(100, mode), mode == 108 ? 8 : 0 }),
                    false, reference: mode < 0).Render(backdrop, origin))
                {
                    target.DrawImageUnscaled(lens, origin);
                    frame.Save(Path.Combine(directory, "optics-fixture-" + mode + ".png"));
                }
            }
        }
    }
}
