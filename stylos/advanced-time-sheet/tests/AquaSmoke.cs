using System;
using System.Drawing;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        [System.Runtime.InteropServices.DllImport("user32.dll")]
        private static extern bool IsWindowEnabled(IntPtr handle);

        private void SmokeAqua16(string imageFile)
        {
            if (!AquaControls.Available) throw new InvalidOperationException("The installed Cheetah skin could not be loaded.");
            using (var sample = new Bitmap(74, 27))
            using (var graphics = Graphics.FromImage(sample))
            {
                var bounds = new Rectangle(Point.Empty, sample.Size);
                if (!AquaControls.Choice(graphics, bounds, AquaTheme.Light, false, false, true) ||
                    !AquaControls.Choice(graphics, bounds, AquaTheme.Light, true, false, true) ||
                    !AquaControls.Choice(graphics, bounds, AquaTheme.Light, false, false, false))
                    throw new InvalidOperationException("The matching Cheetah option-menu assets could not be loaded.");
            }
            string directory = imageFile == null ? null : Path.GetDirectoryName(imageFile);
            var restore = Bounds;
            var actions = focusButton.Owner.Items.OfType<ToolStripDropDownButton>().ToArray();
            var profile = actions.Single(item => item.Text == "文件");
            foreach (bool fullCapture in new[] { true, false })
            {
                GlassPopup.TestFullOpeningCapture = fullCapture;
                if (Environment.GetEnvironmentVariable("ATS_GLASS_TIMINGS") == "1")
                    Console.WriteLine(fullCapture ? "OPEN BASELINE" : "OPEN REGIONAL");
                for (int iteration = 0; iteration < 4; iteration++)
                {
                    profile.ShowDropDown();
                    CheckGlassPopup(profile.DropDown);
                    profile.HideDropDown();
                }
            }
            GlassPopup.TestFullOpeningCapture = false;
            if (actions.Where(item => new[] { "文件", "编辑", "显示", "镜头", "STYLOS", "帮助" }.Contains(item.Text))
                .Any(item => item.AutoToolTip || !string.IsNullOrEmpty(item.ToolTipText)) || convertButton.AutoToolTip ||
                new[] { timelineTab, drawingTab, summaryToggle, notesButton }.Any(item => item.AutoToolTip ||
                    !string.IsNullOrEmpty(item.ToolTipText)) || toolTips.GetToolTip(pencil) != "批量填原画")
                throw new InvalidOperationException("Redundant or stale tooltips remained.");

            var controls = DialogControls(this).OfType<MetalCaptionButton>().Take(3).ToArray();
            var cursor = Cursor.Position;
            SetViewMode(false);
            ShowPage(false, false);
            var oldLoop = looping;
            var oldChoice = keyBeatChoice.SelectedIndex;
            var oldAnimationChoice = animationBeatChoice.SelectedIndex;
            var oldCheck = helpKeys.Checked;
            try
            {
                grid.CurrentCell = grid[0, 0];
                SetLoop(false);
                foreach (int appearance in new[] { 0, 1 })
                {
                    preferenceTheme = appearance;
                    Bounds = new Rectangle(restore.Location, MinimumSize);
                    ApplyTheme();
                    Cursor.Position = PointToScreen(new Point(180, 55));
                    Activate();
                    foreach (var button in controls) button.SetWindowVisual(true, false);
                    SetLoop(false);
                    keyBeatChoice.SelectedIndex = appearance == 0 ? 1 : 3;
                    helpKeys.Checked = true;
                    if (directory != null) CaptureEditor(Path.Combine(directory, $"controls-{appearance}-normal.png"));
                    CheckBeatChoice(keyBeatChoice, directory, $"key-beat-{appearance}");
                    SetLoop(true);
                    animationBeatChoice.SelectedIndex = appearance == 0 ? 2 : 0;
                    if (directory != null) CaptureEditor(Path.Combine(directory, $"loop-{appearance}-normal.png"));
                    CheckBeatChoice(animationBeatChoice, directory, $"loop-beat-{appearance}");
                    SetLoop(false);
                    using (var other = new Form { Text = "切换窗口测试", Size = new Size(180, 100),
                        StartPosition = FormStartPosition.Manual, Location = PointToScreen(new Point(260, 85)) })
                    {
                        other.Show();
                        other.Activate();
                        Application.DoEvents();
                        if (controls.All(button => button.VisualState == "inactive") && directory != null)
                            CaptureEditor(Path.Combine(directory, $"controls-{appearance}-inactive.png"));
                        other.Close();
                    }
                    if (PointToScreen(Point.Empty).Y - Bounds.Top > 1)
                        throw new InvalidOperationException("The activation change exposed a native frame above the title.");
                    Activate();
                    foreach (var button in controls) button.SetWindowVisual(true, true);
                    Cursor.Position = controls[0].PointToScreen(new Point(8, 8));
                    if (directory != null) CaptureEditor(Path.Combine(directory, $"controls-{appearance}-hover.png"));
                    typeof(MetalCaptionButton).GetMethod("OnMouseDown", BindingFlags.NonPublic | BindingFlags.Instance)
                        .Invoke(controls[0], new object[] { new MouseEventArgs(MouseButtons.Left, 1, 8, 8, 0) });
                    if (controls[0].VisualState != "pressed") throw new InvalidOperationException("Traffic-light press state was not applied.");
                    if (directory != null) CaptureEditor(Path.Combine(directory, $"controls-{appearance}-pressed.png"));
                    controls[0].SetWindowVisual(false, false);
                    if (controls[0].VisualState != "inactive") throw new InvalidOperationException("Press survived deactivation.");
                    foreach (var button in controls) button.SetWindowVisual(true, false);
                    Cursor.Position = PointToScreen(new Point(180, 55));
                    SetViewMode(true);
                    if (convertButton.Enabled) throw new InvalidOperationException("Convert remained enabled in read-only mode.");
                    if (directory != null) CaptureEditor(Path.Combine(directory, $"controls-{appearance}-disabled.png"));
                    SetViewMode(false);
                }

                history.Edit(next => next.People.Add(new Person { Name = "筛选测试", Color = "#387EA1" }));
                var person = Current.People.FirstOrDefault();
                if (person != null)
                {
                    SelectPersonWork(person.Id);
                    var shotMenu = actions.Single(item => item.Text == "镜头");
                    shotMenu.ShowDropDown();
                    var toggle = shotMenu.DropDownItems.OfType<ToolStripMenuItem>()
                        .Single(item => item.Text == "选择某人全部未完成画张…");
                    if (!toggle.Checked) throw new InvalidOperationException("The person's in-progress filter was not checked.");
                    toggle.PerformClick();
                    shotMenu.HideDropDown();
                    if (filteredCompletion != 0 || filteredAssignee != person.Id)
                        throw new InvalidOperationException("Clicking the checked work filter lost the selected person.");
                    SetDrawingFilter(null, 0);
                }
                history.Undo();
            }
            finally
            {
                Cursor.Position = cursor;
                Bounds = restore;
                helpKeys.Checked = oldCheck;
                keyBeatChoice.SelectedIndex = oldChoice;
                animationBeatChoice.SelectedIndex = oldAnimationChoice;
                SetLoop(oldLoop);
                SetViewMode(false);
            }
            SmokeAquaLayout(directory, profile);
            Console.WriteLine("Aqua controls, light/dark states, redundant tips and person filter passed.");
        }

        private void SmokeAquaLayout(string directory, ToolStripDropDownButton menu)
        {
            var originalSize = Size;
            var originalPath = projectPath;
            var originalError = manualSaveError;
            var footer = fileStatus.Parent;
            var save = footer.Controls["saveIndicator"];
            var command = convertButton.Owner;
            var oldTheme = preferenceTheme;
            using (var graphics = CreateGraphics())
                Console.WriteLine("Aqua window device DPI: " + graphics.DpiX);
            try
            {
                ShowPage(false, false);
                projectPath = Path.Combine(projectState,
                    "bll_" + string.Concat(Enumerable.Repeat("很长的摄影表工程文件名", 9)) + "47.ats.json");
                manualSaveError = "模拟保存错误";
                UpdateStatusText();
                grid.CurrentCell = grid[0, 0];
                SetLoop(false);
                int footerHeight = footer.Height;
                foreach (int theme in new[] { 0, 1 })
                {
                    preferenceTheme = theme;
                    ApplyTheme();
                    foreach (int offset in new[] { 0, 60, 135, 245, 135, 60, 0 })
                    {
                        Size = new Size(MinimumSize.Width + offset, Math.Max(540, MinimumSize.Height));
                        Application.DoEvents();
                        if (footer.Height != footerHeight || fileStatus.Height != footerHeight ||
                            !fileStatus.Text.EndsWith("47.ats.json", StringComparison.Ordinal) || !fileStatus.Text.Contains("…") ||
                            !save.Text.Contains("保存失败") || save.Right > footer.ClientSize.Width)
                            throw new InvalidOperationException("The single-line status bar lost its file suffix or save priority.");
                    }
                    int commandY = command.PointToScreen(new Point(0, convertButton.Bounds.Top)).Y;
                    var client = RectangleToScreen(ClientRectangle);
                    var visibleControls = new Control[] { keyBeatChoice, fillCount, modeButton,
                        durationEditing.Controls.OfType<AquaButton>().Last(), incrementChoice };
                    if (visibleControls.Any(control => !control.Visible || !client.Contains(control.RectangleToScreen(control.ClientRectangle))))
                        throw new InvalidOperationException("The compact toolbar clipped one or more controls at window width " + ClientSize.Width + ".");
                    if (
                        Math.Abs(convertButton.Height - durationSeconds.Height) > 2 ||
                        Math.Abs(modeButton.Height - durationSeconds.Height) > 2 ||
                        Math.Abs(pencil.Height - keyBeatChoice.Height) > 2 ||
                        Math.Abs(pencil.Height - fillCount.Height) > 2 ||
                        Math.Abs(commandY - durationSeconds.PointToScreen(Point.Empty).Y) > 2 ||
                        Math.Abs(commandY - modeButton.PointToScreen(Point.Empty).Y) > 2 ||
                        Math.Abs(pencil.PointToScreen(Point.Empty).Y - keyBeatChoice.PointToScreen(Point.Empty).Y) > 2 ||
                        Math.Abs(pencil.PointToScreen(Point.Empty).Y - fillCount.PointToScreen(Point.Empty).Y) > 2)
                        throw new InvalidOperationException("Toolbar row bounds diverged. Heights (commands, duration, mode, fill, beat, count): " +
                            string.Join(", ", new[] { convertButton.Height, durationSeconds.Height, modeButton.Height,
                                pencil.Height, keyBeatChoice.Height, fillCount.Height }));
                    if (directory != null)
                    {
                        CaptureEditor(Path.Combine(directory, $"layout-{theme}-compact.png"));
                        CaptureEditor(Path.Combine(directory, $"layout-{theme}-toolbar.png"),
                            new Rectangle(0, 0, ClientSize.Width, grid.PointToScreen(Point.Empty).Y - PointToScreen(Point.Empty).Y));
                        CaptureEditor(Path.Combine(directory, $"layout-{theme}-status.png"),
                            new Rectangle(0, ClientSize.Height - footer.Height, ClientSize.Width, footer.Height));
                    }
                    durationSeconds.Focus();
                    if (directory != null)
                        CaptureEditor(Path.Combine(directory, $"layout-{theme}-focus.png"),
                            new Rectangle(0, 0, ClientSize.Width, grid.PointToScreen(Point.Empty).Y - PointToScreen(Point.Empty).Y));
                    menu.ShowDropDown();
                    CheckGlassPopup(menu.DropDown);
                    CaptureGlass(directory, $"layout-{theme}-menu-title", menu.DropDown);
                    menu.HideDropDown();
                    SmokeAquaDialogs(directory, theme);
                    if (directory != null)
                    {
                        ShowRecent();
                        CaptureEditor(Path.Combine(directory, $"layout-{theme}-recent.png"));
                        DismissRecent();
                    }
                }
                if (directory != null)
                {
                    using (var sample = new Bitmap(440, 178))
                    {
                        foreach (int dpi in new[] { 96, 120, 144, 192 })
                        {
                            sample.SetResolution(dpi, dpi);
                            using (var graphics = Graphics.FromImage(sample))
                            {
                                var scale = dpi / 96f;
                                var face = new Rectangle(0, 0, (int)(84 * scale), (int)(AquaMetrics.ControlHeight * scale));
                                graphics.Clear(AquaTheme.Light.Toolbar);
                                foreach (var theme in new[] { AquaTheme.Light, AquaTheme.Dark })
                                {
                                    int x = theme.IsDark ? 220 : 10;
                                    using (var fill = new SolidBrush(theme.Toolbar))
                                        graphics.FillRectangle(fill, x - 10, 0, 220, 178);
                                    face.Location = new Point(x, 10);
                                    AquaControls.Choice(graphics, face, theme, false, false, true);
                                    face.Offset(0, face.Height);
                                    AquaControls.Entry(graphics, face, theme, true, true);
                                    face.Offset(0, face.Height);
                                    AquaControls.Button(graphics, face, theme, true, false, false, true);
                                }
                            }
                            sample.Save(Path.Combine(directory, $"layout-material-{dpi}dpi.png"));
                        }
                    }
                }
            }
            finally
            {
                projectPath = originalPath;
                manualSaveError = originalError;
                Size = originalSize;
                preferenceTheme = oldTheme;
                ApplyTheme();
                UpdateStatusText();
            }
        }

        private void SmokeAquaDialogs(string directory, int appearance)
        {
            Exception failure = null;
            bool materialShown = false, personManagerShown = false;
            BeginInvoke(new Action(() => {
                var window = Application.OpenForms.OfType<AquaDialog>().SingleOrDefault(form => form.Text == "菜单材质");
                if (window == null) return;
                try
                {
                    var all = DialogControls(window).ToArray();
                    var preview = all.OfType<GlassPreview>().Single();
                    var sliders = all.OfType<SheetScroll>().ToArray();
                    var entries = all.OfType<Label>().Where(label => label.Parent == sliders[0].Parent).ToArray();
                    var buttons = all.OfType<AquaButton>().ToArray();
                    if (sliders.Length != 8 || entries.Length != 16 || buttons.Length != 2)
                        throw new InvalidOperationException("The glass settings dialog did not expose every parameter and action.");
                    foreach (int adjustment in new[] { 0, 84, 0 })
                    {
                        window.Width = window.MinimumSize.Width + adjustment;
                        window.PerformLayout();
                        CheckDialogBounds(window, sliders.Cast<Control>().Concat(entries).Concat(buttons).Concat(new[] { preview }));
                        var previewBounds = preview.RectangleToScreen(preview.ClientRectangle);
                        if (sliders.Cast<Control>().Concat(entries).Concat(buttons).Any(control =>
                            previewBounds.IntersectsWith(control.RectangleToScreen(control.ClientRectangle))))
                            throw new InvalidOperationException("Glass settings overlap their preview.");
                    }
                    CaptureAquaDialog(window, directory, $"material-{appearance}");
                    materialShown = true;
                }
                catch (Exception error) { failure = error; }
                finally { window.Close(); }
            }));
            ShowMenuMaterial();
            if (failure != null) throw failure;
            if (!materialShown) throw new InvalidOperationException("The glass material dialog was not shown.");

            bool inserted = Current.People.Count == 0;
            if (inserted) history.Edit(sheet => sheet.People.Add(new Person { Name = "摄影表人员示例", Color = "#387EA1" }));
            try
            {
                BeginInvoke(new Action(() => {
                    var window = Application.OpenForms.OfType<AquaDialog>().SingleOrDefault(form => form.Text == "镜头人员");
                    if (window == null) return;
                    try
                    {
                        var all = DialogControls(window).ToArray();
                        var buttons = all.OfType<AquaButton>().ToArray();
                        if (buttons.Length != 4) throw new InvalidOperationException("The person manager is missing an action.");
                        CheckDialogBounds(window, buttons.Cast<Control>().Concat(all.OfType<ListBox>()));
                        CaptureAquaDialog(window, directory, $"people-{appearance}");
                        foreach (string title in new[] { "添加人员", "修改人员" })
                        {
                            bool opened = false;
                            window.BeginInvoke(new Action(() => {
                                var child = Application.OpenForms.OfType<AquaDialog>().SingleOrDefault(form => form.Text == title);
                                if (child == null) return;
                                try
                                {
                                    var fields = DialogControls(child).ToArray();
                                    var accept = (Control)child.AcceptButton;
                                    var cancel = (Control)child.CancelButton;
                                    CheckDialogBounds(child, fields.OfType<AquaEntry>().Cast<Control>().Concat(new[] { accept, cancel }));
                                    if (child.Owner != window || IsWindowEnabled(window.Handle) ||
                                        cancel.PointToScreen(Point.Empty).X >= accept.PointToScreen(Point.Empty).X)
                                        throw new InvalidOperationException("The person editor has an incorrect modal owner or action order.");
                                    CaptureAquaDialog(child, directory, $"people-{(title == "添加人员" ? "add" : "edit")}-{appearance}");
                                    opened = true;
                                }
                                catch (Exception error) { failure = error; }
                                finally { child.CancelButton.PerformClick(); }
                            }));
                            buttons.Single(button => button.Text == (title == "添加人员" ? "添加…" : "修改…")).PerformClick();
                            if (failure != null) throw failure;
                            if (!opened) throw new InvalidOperationException("The person editor did not open.");
                        }
                        personManagerShown = true;
                    }
                    catch (Exception error) { failure = error; }
                    finally { window.Close(); }
                }));
                ManagePeople();
            }
            finally { if (inserted) history.Undo(); }
            if (failure != null) throw failure;
            if (!personManagerShown) throw new InvalidOperationException("The person manager was not shown.");
        }

        private void SmokeRevision20(string directory, int appearance)
        {
            Action<string, Action> inspectModal = (title, open) => {
                bool shown = false;
                Exception error = null;
                BeginInvoke(new Action(() => {
                    var window = Application.OpenForms.OfType<AquaDialog>().FirstOrDefault(form => form.Text == title);
                    if (window == null)
                    {
                        foreach (var unexpected in Application.OpenForms.OfType<AquaDialog>().ToArray()) unexpected.Close();
                        return;
                    }
                    try
                    {
                        if (window.Owner != this || IsWindowEnabled(Handle))
                            throw new InvalidOperationException(title + " has an incorrect modal owner.");
                        var elements = DialogControls(window).Where(control =>
                            control is AquaButton || control is AquaEntry || control is ListBox || control is DataGridView);
                        CheckDialogBounds(window, elements);
                        CaptureAquaDialog(window, directory, title + "-" + appearance);
                        shown = true;
                    }
                    catch (Exception failure) { error = failure; }
                    finally { window.Close(); }
                }));
                open();
                if (error != null) throw error;
                if (!shown) throw new InvalidOperationException(title + " was not shown.");
            };
            var previous = Current;
            var fixture = Sheet.New("律表测试", 16, 24, 12);
            fixture.People.Add(new Person { Name = "样本人员", Color = "#446688" });
            history.Reset(fixture);
            try
            {
                inspectModal("选择合并内容", () => ChooseMergeScope(fixture, out _, out _, out _));
                inspectModal("合并记录", ShowMergeReceipts);
                inspectModal("转记已停止 · 原画符号未识别", () => ShowConversionIssues(
                    new List<Tuple<int, int, string>> { Tuple.Create(0, 2, "？") }));
                inspectModal("新建摄影表", () => Ask("新建摄影表",
                    new[] { "镜头名称", "秒数", "余格", "帧率", "图层数量", "制表人（可留空）" },
                    new[] { fixture.Name, "6", "0", "24", "12", "" }));
                inspectModal("插入动画并顺延本层", () => Ask("插入动画并顺延本层",
                    new[] { "插入张数", "拍数", "起始动画编号" }, new[] { "2", "3", "1" }));

                if (dark)
                {
                    BeginInvoke(new Action(() => {
                        var binding = Application.OpenForms.Cast<Form>().FirstOrDefault(window => window.Text == "关联 STYLOS 律表");
                        if (binding != null)
                        {
                            var yes = DialogControls(binding).OfType<AquaButton>().FirstOrDefault(button => button.DialogResult == DialogResult.Yes);
                            if (yes != null) yes.PerformClick(); else binding.Close();
                        }
                    }));
                    if (Prompt(this, "同目录有多个 SXF。", "关联 STYLOS 律表", MessageBoxButtons.YesNo,
                        MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) != DialogResult.Yes)
                        throw new InvalidOperationException("The dark Yes/No prompt could not select its affirmative action.");
                }
                RefreshData(true);
                Size before = Size;
                try
                {
                    ShowPage(true, true);
                    Size = MinimumSize;
                    PerformLayout();
                    Application.DoEvents();
                    if (!summaryUnassigned.Visible || summaryUnassigned.Columns[0].HeaderText != "未分配" ||
                        summaryUnassigned.PointToScreen(new Point(summaryUnassigned.Width, 0)).X !=
                            summaryPage.Parent.PointToScreen(new Point(summaryPage.Parent.Width, 0)).X ||
                        summaryUnassigned.ColumnHeadersHeight != drawingSummary.ColumnHeadersHeight)
                        throw new InvalidOperationException("The upper statistics total did not stay at the right edge.");
                    CaptureEditor(Path.Combine(directory, $"statistics-narrow-{appearance}.png"));
                }
                finally { Size = before; }
            }
            finally
            {
                summaryToggle.Checked = false;
                history.Reset(previous);
                RefreshData(true);
            }
        }

        private static void CheckDialogBounds(Form window, IEnumerable<Control> elements)
        {
            Rectangle client = window.RectangleToScreen(window.ClientRectangle);
            if (elements.Any(control => !control.Visible || control.Width < 1 || control.Height < 1 ||
                !client.Contains(control.RectangleToScreen(control.ClientRectangle))))
                throw new InvalidOperationException(window.Text + " clipped a control.");
        }

        private static void CaptureAquaDialog(Form window, string directory, string name)
        {
            if (directory == null) return;
            using (var image = new Bitmap(window.ClientSize.Width, window.ClientSize.Height))
            using (var graphics = Graphics.FromImage(image))
            {
                if (window.Region != null) graphics.SetClip(window.Region, System.Drawing.Drawing2D.CombineMode.Replace);
                using (var background = new SolidBrush(window.BackColor)) graphics.FillRectangle(background, window.ClientRectangle);
                PaintEditorChildren(window, graphics, Point.Empty);
                image.Save(Path.Combine(directory, name + ".png"));
            }
        }

        private void CheckBeatChoice(AquaChoice choice, string directory, string screenshot)
        {
            choice.PerformClick();
            try
            {
                CheckGlassPopup(choice.Popup);
                var selected = choice.Popup.Items.OfType<ToolStripMenuItem>().Single(item => item.Checked);
                if (selected.Text != choice.Text || !choice.ShowDisclosure || choice.primary)
                    throw new InvalidOperationException("The beat selector does not match its checked menu item.");
                CaptureGlass(directory, screenshot, choice.Popup);
            }
            finally { choice.Popup.Close(); }
        }
    }
}
