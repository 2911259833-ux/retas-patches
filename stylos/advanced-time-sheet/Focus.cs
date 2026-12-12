using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using System.Runtime.InteropServices;
using Microsoft.Win32;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private ToolStripButton focusButton;
        private bool focusMode, dark, followDrawing, priorFollow;
        private int preferenceTheme;
        private string filteredAssignee;
        private int filteredCompletion, beforeFocusCompletion;
        private string beforeFocusAssignee;
        private bool[] focusFrames = Array.Empty<bool>();
        private readonly HashSet<string> focusOrder = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        private DrawingEntry[][] visibleDrawings;
        private Sheet lastCanvasSheet;
        private string lastCanvasFile;
        private string focusDrawingId;
        private bool focusViewChanged;

        private string FocusRecord(string path) => System.IO.Path.Combine(projectState, "focus",
            System.IO.Path.GetFileName(RecordPath(path)));

        [System.Runtime.Serialization.DataContract]
        private sealed class FocusPosition
        {
            [System.Runtime.Serialization.DataMember] public string Project, Drawing;
            [System.Runtime.Serialization.DataMember] public bool Enabled;
        }

        private void SaveFocusPosition()
        {
            if (!focusViewChanged || projectPath == null) return;
            try {
                WriteLocal(FocusRecord(projectPath), new FocusPosition { Project = Current.ProjectId,
                    Enabled = focusMode, Drawing = focusDrawingId });
                focusViewChanged = false;
            } catch (Exception e) when (IsLocalStateFailure(e)) { System.Diagnostics.Trace.TraceWarning(e.Message); }
        }

        private void RestoreFocusDrawing(string id)
        {
            if (string.IsNullOrEmpty(id)) return;
            int column = Current.Layers.FindIndex(layer => layer.DrawingAt.ContainsValue(id));
            if (column < 0) return;
            if (SelectListDrawing(column, id)) {
                int visible = Math.Max(1, drawingGrid.DisplayedRowCount(false));
                drawingGrid.FirstDisplayedScrollingRowIndex = Math.Max(0, drawingGrid.CurrentCell.RowIndex - visible / 2);
                focusDrawingId = id;
            }
        }
        private int lastCanvasLayer;
        private Drawing lastCanvasDrawing;
        private HashSet<string> focusWork = new HashSet<string>();

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern bool SetProp(IntPtr window, string key, IntPtr value);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr RemoveProp(IntPtr window, string key);

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            SetProp(Handle, "Retas.ATS.ProjectEditor.v1", new IntPtr(1));
            if (stylosOwner != IntPtr.Zero) SetProp(Handle, HostProperty, stylosOwner);
            ApplyWindowFrameTheme();
            // The hidden HWND may already have negotiated the default frame.
            // Recalculate it before the first visible paint without changing bounds.
            SetWindowPos(Handle, IntPtr.Zero, 0, 0, 0, 0, 0x0037);
        }

        [DllImport("user32.dll")]
        private static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);

        protected override void OnHandleDestroyed(EventArgs e)
        {
            if (IsHandleCreated) RemoveProp(Handle, "Retas.ATS.ProjectEditor.v1");
            base.OnHandleDestroyed(e);
        }

        protected override void OnShown(EventArgs e)
        {
            QueueCaptionLayout();
            base.OnShown(e);
        }

        private bool captionLayoutQueued;
        private void QueueCaptionLayout()
        {
            if (captionLayoutQueued || !IsHandleCreated || IsDisposed || Disposing) return;
            captionLayoutQueued = true;
            BeginInvoke(new Action(() => {
                captionLayoutQueued = false;
                if (!Visible || IsDisposed || WindowState == FormWindowState.Minimized) return;
                // Reconcile the visible non-client frame after the last dock/layout operation.
                if (PointToScreen(Point.Empty).Y != Math.Max(Bounds.Top,
                    WindowState == FormWindowState.Maximized ? Screen.FromHandle(Handle).WorkingArea.Top : Bounds.Top))
                    SetWindowPos(Handle, IntPtr.Zero, 0, 0, 0, 0, 0x0037);
                PerformLayout();
                var caption = Controls.Cast<Control>().FirstOrDefault(control => Equals(control.Tag, "caption"));
                caption?.Invalidate(true);
                RedrawWindow(Handle, IntPtr.Zero, IntPtr.Zero, 0x0081); // RDW_ALLCHILDREN | RDW_INVALIDATE
            }));
        }

        [DllImport("user32.dll")]
        private static extern bool RedrawWindow(IntPtr window, IntPtr update, IntPtr region, uint flags);

        protected override void WndProc(ref Message message)
        {
            if (message.Msg == 0x0086 && WindowState != FormWindowState.Minimized)
            {
                // Keep activation handling, but prevent the default non-client repaint
                // from drawing a native caption over the client-owned title.
                message.LParam = new IntPtr(-1);
                base.WndProc(ref message);
                QueueCaptionLayout();
                return;
            }
            if (message.Msg == 0x0083 && message.LParam != IntPtr.Zero)
            {
                int top = Marshal.ReadInt32(message.LParam, 4);
                base.WndProc(ref message);
                if (WindowState != FormWindowState.Minimized)
                {
                    if (WindowState == FormWindowState.Maximized)
                        top = Math.Max(top, Screen.FromHandle(message.HWnd).WorkingArea.Top);
                    Marshal.WriteInt32(message.LParam, 4, top);
                    message.Result = IntPtr.Zero;
                }
                return;
            }
            if (message.Msg == 0x0084)
            {
                base.WndProc(ref message);
                if (message.Result == new IntPtr(1) && WindowState == FormWindowState.Normal)
                {
                    long packed = message.LParam.ToInt64();
                    var point = PointToClient(new Point((short)packed, (short)(packed >> 16)));
                    if (point.Y >= 0 && point.Y < SystemInformation.FrameBorderSize.Height)
                        message.Result = new IntPtr(12); // HTTOP
                }
                return;
            }
            if (message.Msg == 0x001A && preferenceTheme == 2 && !focusMode && focusButton != null)
            {
                base.WndProc(ref message);
                if (dark != SystemPrefersDark()) ApplyTheme();
                return;
            }
            if (message.Msg == LightCanvasClosed && NativeBridge.IsStylosFrame(message.WParam))
            {
                var lightOwner = LiveStylosWindow();
                if (lightOwner == message.WParam ||
                    (lightOwner == IntPtr.Zero && lightBusy && NativeBridge.MatchesInstalledStylos(message.WParam)))
                {
                    ResetLightOriginal();
                    ClearLightSnapshot();
                }
                return;
            }
            if (message.Msg == 0x004a &&
                NativeBridge.DecodeLightSnapshot(message.WParam, message.LParam, out var snapshot))
            {
                var host = message.WParam;
                int epoch = projectEpoch;
                if (host == LiveStylosWindow() && !Disposing)
                    BeginInvoke(new Action(() => {
                        if (!IsDisposed && projectEpoch == epoch && host == LiveStylosWindow())
                            ApplyLightSnapshot(snapshot);
                    }));
                message.Result = new IntPtr(1);
                return;
            }
            uint kind;
            string score, file;
            if (message.Msg != 0x004a ||
                !NativeBridge.DecodeCanvasRequest(message.WParam, message.LParam, out kind, out score, out file))
            {
                base.WndProc(ref message);
                return;
            }
            var owner = LiveStylosWindow();
            var sender = message.WParam;
            if (Current.Native == null || recentSurface != null ||
                (owner != IntPtr.Zero && owner != sender) ||
                (owner == IntPtr.Zero && !NativeBridge.MatchesInstalledStylos(sender)) ||
                (!string.IsNullOrEmpty(score) && !string.Equals(score, Current.Native.Target, StringComparison.OrdinalIgnoreCase)) ||
                kind == NativeBridge.CanvasFollow && !followDrawing && !FollowingLightOriginal) return;
            score = Current.Native.Target;
            try
            {
                if (Current != lastCanvasSheet || file != lastCanvasFile)
                {
                    lastCanvasDrawing = NativeBridge.FindCanvasDrawing(Current, file, out lastCanvasLayer);
                    lastCanvasSheet = Current;
                    lastCanvasFile = file;
                }
                int layer = lastCanvasLayer;
                Drawing drawing = lastCanvasDrawing;
                if (drawing == null) return;
                if (kind == NativeBridge.CanvasFollow && owner == IntPtr.Zero) AttachToStylos(sender);
                int generation = stylosGeneration, epoch = projectEpoch;
                message.Result = new IntPtr((drawing.Complete ? 2 : 1) + (followDrawing ? 4 : 0) + (FollowingLightOriginal ? 8 : 0));
                string id = drawing.Id;
                if (kind == NativeBridge.CanvasToggle)
                    BeginInvoke(new Action(() => RunAction(() => {
                        if (!CanRunCanvasAction(generation, epoch, sender, score)) return;
                        Commit(next => {
                            var item = next.Layers.SelectMany(l => l.ActiveDrawings()).FirstOrDefault(d => d.Id == id);
                            if (item != null) item.Complete = !item.Complete;
                        }, "已更新作画完成状态", preserveCatalog: true, production: true);
                    })));
                if (kind == NativeBridge.CanvasFollow)
                    BeginInvoke(new Action(() => {
                        if (!CanRunCanvasAction(generation, epoch, sender, score)) return;
                        if (FollowingLightOriginal) AddOriginalReference(layer, id, false);
                        if (!followDrawing || !Visible || !Enabled) return;
                        var entry = Catalog.Layers[layer].Entries.FirstOrDefault(item => item.Id == id);
                        if (entry == null) return;
                        if (focusMode && focusDrawingId != id) { focusDrawingId = id; focusViewChanged = true; }
                        if (inDrawingView && !summaryToggle.Checked) SelectListDrawing(layer, id);
                        else if (!summaryToggle.Checked) GoToCell(layer + Current.Layers.Count, entry.Starts[0]);
                    }));
            }
            catch (Exception e) when (e is System.IO.IOException || e is System.IO.InvalidDataException ||
                e is UnauthorizedAccessException || e is ArgumentException)
            {
                message.Result = IntPtr.Zero;
            }
        }

        private bool CanRunCanvasAction(int generation, int epoch, IntPtr sender, string score)
        {
            var owner = LiveStylosWindow();
            return !IsDisposed && !Disposing && recentSurface == null && epoch == projectEpoch && generation == stylosGeneration &&
                NativeBridge.IsStylosFrame(sender) && (owner == IntPtr.Zero || owner == sender) &&
                string.Equals(Current.Native?.Target, score, StringComparison.OrdinalIgnoreCase);
        }

        private void AddFocusControl(ToolStrip menu)
        {
            preferenceTheme = Preference("Theme", 0, 2);
            followDrawing = Preference("FollowDrawing", 0, 1) != 0;
            trackOriginal = Preference("TrackLightOriginal", 0, 1) != 0;
            focusButton = new ToolStripButton("专注模式") { Name = "focusLamp",
                Alignment = ToolStripItemAlignment.Right, AccessibleRole = AccessibleRole.CheckButton };
            SetIcon(focusButton, "lamp-desk");
            focusButton.Width = 68;
            focusButton.ImageAlign = ContentAlignment.MiddleCenter;
            focusButton.Margin = new Padding(0, 0, 2, 0);
            Action sizeLamp = () => {
                float scale = menu.Height / (float)AquaMetrics.ControlHeight;
                focusButton.Size = new Size((int)Math.Round(68 * scale), Math.Max(21, menu.Height - 4));
            };
            menu.SizeChanged += (_, __) => sizeLamp();
            sizeLamp();
            focusButton.AutoToolTip = false;
            menu.ShowItemToolTips = true;
            focusButton.Click += delegate { RunAction(() => { SetFocus(!focusMode); focusViewChanged = true; SaveFocusPosition(); }); };
            menu.Items.Add(focusButton);
        }

        private void ConfigureDisplayOptions(ToolStripItemCollection items)
        {
            var themes = new ToolStripMenuItem("主题") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            foreach (string choice in new[] { "浅色", "深色", "跟随系统" })
            {
                int value = themes.DropDownItems.Count;
                Add(themes.DropDownItems, choice, () => { preferenceTheme = value; SavePreference("Theme", value); ApplyTheme(); });
            }
            themes.DropDownOpening += delegate {
                for (int index = 0; index < themes.DropDownItems.Count; index++)
                    ((ToolStripMenuItem)themes.DropDownItems[index]).Checked = index == preferenceTheme;
            };
            var follow = new ToolStripMenuItem("跟随 STYLOS 作画窗口") { CheckOnClick = true,
                Checked = Preference("FollowDrawing", 0, 1) != 0 };
            follow.CheckOnClick = false;
            follow.Click += delegate { RunAction(() => {
                if (!follow.Checked && !RequireNativeForAction()) return;
                follow.Checked = !follow.Checked;
            }); };
            follow.CheckedChanged += delegate {
                if (focusMode) { priorFollow = follow.Checked; return; }
                followDrawing = follow.Checked;
                SavePreference("FollowDrawing", followDrawing ? 1 : 0);
            };
            items.Add(follow);
            items.Add(new ToolStripSeparator());
            var filters = new ToolStripMenuItem("清单筛选") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            items.Add(filters);
            var assignmentsFilter = new ToolStripMenuItem("按人员") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            assignmentsFilter.DropDownOpening += delegate {
                assignmentsFilter.DropDownItems.Clear();
                Add(assignmentsFilter.DropDownItems, "所有人员", () => SetDrawingFilter(null, filteredCompletion));
                Add(assignmentsFilter.DropDownItems, "未分配", () => SetDrawingFilter("", filteredCompletion));
                foreach (var person in Current.People)
                    Add(assignmentsFilter.DropDownItems, person.Name, () => SetDrawingFilter(person.Id, filteredCompletion));
            };
            filters.DropDownItems.Add(assignmentsFilter);
            var status = new ToolStripMenuItem("按完成状态") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            foreach (string label in new[] { "全部状态", "已完成", "未完成" })
            {
                int value = status.DropDownItems.Count;
                Add(status.DropDownItems, label, () => SetDrawingFilter(filteredAssignee, value));
            }
            filters.DropDownItems.Add(status);
            items.Add(new ToolStripSeparator());
            items.Add(themes);
            Add(items, "菜单材质…", ShowMenuMaterial);
        }

        private void ChoosePersonWork()
        {
            if (IsPersonWorkFiltered)
            {
                SetDrawingFilter(filteredAssignee, 0);
                return;
            }
            if (Current.People.Count == 0) return;
            var selection = Ask("选择未完成画张", new[] { "人员姓名" }, new[] { Current.People[0].Name });
            if (selection == null) return;
            var matches = Current.People.Where(person => person.Name == selection[0]).ToArray();
            if (matches.Length != 1) throw new System.IO.InvalidDataException("人员姓名未找到或不唯一。");
            SelectPersonWork(matches[0].Id);
        }

        private bool IsPersonWorkFiltered => filteredCompletion == 2 && !string.IsNullOrEmpty(filteredAssignee);

        private void ChooseSelf()
        {
            var people = Current.People.ToArray();
            if (people.Length == 0) return;
            using (var window = Panel("选择本人", 340, 170))
            {
                var choices = new ComboBox { Dock = DockStyle.Top, DropDownStyle = ComboBoxStyle.DropDownList };
                choices.Items.AddRange(people.Select(person => person.Name).ToArray());
                string savedId = SelfId(Current);
                choices.SelectedIndex = Math.Max(0, Array.FindIndex(people, person => person.Id == savedId));
                var confirm = new AquaButton("确定", 90) { Dock = DockStyle.Bottom, DialogResult = DialogResult.OK };
                window.Controls.Add(confirm);
                window.Controls.Add(choices);
                window.AcceptButton = confirm;
                if (ShowThemed(window) != DialogResult.OK || choices.SelectedIndex < 0) return;
                string selectedId = people[choices.SelectedIndex].Id;
                if (testMode) smokeSelfId = selectedId;
                else Registry.SetValue(@"HKEY_CURRENT_USER\Software\RETAS\AdvancedTimeSheet", "Self-" + Current.ProjectId, selectedId);
            }
            RefreshFocusWork();
            ApplyLayerVisibility();
        }

        private string smokeSelfId;

        private string SelfId(Sheet sheet)
        {
            string id = testMode ? smokeSelfId : Registry.GetValue(@"HKEY_CURRENT_USER\Software\RETAS\AdvancedTimeSheet",
                "Self-" + sheet.ProjectId, "") as string;
            return sheet.People.Any(person => person.Id == id) ? id : null;
        }

        private void SetFocus(bool enabled)
        {
            if (enabled && Current.People.Count > 0 && string.IsNullOrEmpty(SelfId(Current)) &&
                Current.Layers.Any(layer => layer.ActiveDrawings().Any(drawing => drawing.Assignee != null)))
            {
                ChooseSelf();
                if (string.IsNullOrEmpty(SelfId(Current))) return;
            }
            UpdateFocusState(enabled);
            SavePreference("Focus", enabled ? 1 : 0);
            RefreshFocusWork();
            UpdateFocusOrder();
            ApplyTheme();
            ApplyLayerVisibility();
            if (enabled) LocateFirstFocusDrawing();
        }

        private void UpdateFocusState(bool enabled)
        {
            if (enabled)
            {
                priorFollow = followDrawing;
                followDrawing = true;
                beforeFocusAssignee = filteredAssignee;
                beforeFocusCompletion = filteredCompletion;
                filteredAssignee = null;
                filteredCompletion = 0;
            }
            else
            {
                followDrawing = priorFollow;
                filteredAssignee = beforeFocusAssignee;
                filteredCompletion = beforeFocusCompletion;
            }
            focusMode = enabled;
            focusButton.Checked = enabled;
            focusButton.ToolTipText = enabled ? "专注模式（已开启）" : "专注模式";
        }

        private void UpdateFocusOrder()
        {
            focusOrder.Clear();
            if (focusMode)
                foreach (var layer in Current.Layers.Where(layer => layer.DrawingAt.Values.Any(focusWork.Contains)))
                    focusOrder.Add(layer.Name);
        }

        private void LocateFirstFocusDrawing()
        {
            var first = Current.Layers.Select((layer, index) => new { index, cue = layer.DrawingAt
                .Where(item => focusWork.Contains(item.Value)).OrderBy(item => item.Key).FirstOrDefault() })
                .FirstOrDefault(layer => layer.cue.Value != null);
            if (first == null) return;
            if (inDrawingView && !summaryToggle.Checked)
                SelectListDrawing(first.index, first.cue.Value);
            else
            {
                if (summaryToggle.Checked) ShowPage(false, false);
                GoToCell(first.index + Current.Layers.Count, first.cue.Key);
            }
        }

        private void RefreshFocusWork()
        {
            if (!focusMode) { focusWork.Clear(); focusFrames = Array.Empty<bool>(); return; }
            var mine = MyWork(Current);
            focusWork = new HashSet<string>(Current.Layers.SelectMany(layer => layer.ActiveDrawings())
                .Where(drawing => !drawing.Complete && mine(drawing)).Select(drawing => drawing.Id));
            var changes = new int[Current.Frames + 1];
            foreach (var layer in Current.Layers)
            {
                int start = 0;
                string previous = null;
                foreach (var cue in layer.Douga)
                {
                    if (Symbols.IsHold(Symbols.Normalize(cue.Value))) continue;
                    if (previous != null && focusWork.Contains(previous)) { ++changes[start]; --changes[cue.Key]; }
                    start = cue.Key;
                    layer.DrawingAt.TryGetValue(cue.Key, out previous);
                }
                if (previous != null && focusWork.Contains(previous)) { ++changes[start]; --changes[Current.Frames]; }
            }
            focusFrames = new bool[Current.Frames];
            int active = 0;
            for (int index = 0; index < focusFrames.Length; index++)
                focusFrames[index] = (active += changes[index]) > 0;
        }

        private static bool SystemPrefersDark()
        {
            return Equals(Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize",
                "AppsUseLightTheme", 1), 0);
        }

        private bool initialAppearanceApplied;
        private bool WantsDarkTheme() => focusMode || preferenceTheme == 1 || preferenceTheme == 2 && SystemPrefersDark();

        private void ApplyTheme()
        {
            initialAppearanceApplied = true;
            dark = WantsDarkTheme();
            var theme = dark ? AquaTheme.Dark : AquaTheme.Light;
            theme.Apply(this);
            ApplyWindowFrameTheme();
            theme.StyleGrid(grid, timing: true);
            theme.StyleGrid(drawingGrid);
            theme.StyleGrid(drawingSummary, selectable: false);
            theme.StyleGrid(summaryUnassigned, selectable: false);
            theme.StyleGrid(personLayers);
            theme.StyleGrid(personTotals, selectable: false);
            if (grid.EditingControl != null)
            {
                grid.EditingControl.BackColor = theme.Input;
                grid.EditingControl.ForeColor = theme.Text;
            }
            GlassSettings.ThemeChanged(this);
        }

        private bool FocusExposure(int row, int column)
        {
            if (row >= focusFrames.Length || !focusFrames[row]) return false;
            var exposure = Current.Layers[LayerIndex(column)].ExposureAtFrame(row);
            return exposure.DrawingId != null && focusWork.Contains(exposure.DrawingId);
        }

        private void PaintFocusTiming(DataGridViewCellFormattingEventArgs e)
        {
            if (!focusMode || e.RowIndex >= focusFrames.Length) return;
            var theme = AquaTheme.Dark;
            bool douga = IsDouga(e.ColumnIndex);
            bool mine = douga && FocusExposure(e.RowIndex, e.ColumnIndex);
            e.CellStyle.BackColor = mine ? theme.Pending : focusFrames[e.RowIndex] ? theme.PendingFrame : theme.Paper;
            e.CellStyle.ForeColor = mine ? theme.PendingText : douga ? theme.Muted : theme.Text;
        }

        private void SetDrawingFilter(string person, int completion)
        {
            filteredAssignee = person;
            filteredCompletion = completion;
            ShowPage(true, false);
            RefreshDrawingGrid();
        }

        private void LocatePerson(string id)
        {
            SetDrawingFilter(id, 0);
            int count = drawingGrid.ColumnCount;
            for (int column = 0; column < count; column++)
                if (drawingGrid.Columns[column].Visible && DisplayedEntries(column).Length > 0)
                {
                    drawingGrid.CurrentCell = drawingGrid[column, 0];
                    return;
                }
        }

        private void SelectPersonWork(string id)
        {
            SetDrawingFilter(id, 2);
            drawingGrid.ClearSelection();
            for (int column = 0; column < drawingGrid.ColumnCount; column++)
                if (drawingGrid.Columns[column].Visible)
                    for (int row = 0; row < visibleDrawings[column].Length; row++)
                        drawingGrid[column, row].Selected = true;
        }

        private DrawingEntry[] DisplayedEntries(int column)
        {
            return visibleDrawings == null || column >= visibleDrawings.Length ? Catalog.Layers[column].Entries : visibleDrawings[column];
        }

        private bool SelectListDrawing(int column, string id)
        {
            hiddenLayers.Remove(Current.Layers[column].Name);
            ApplyLayerVisibility();
            int row = Array.FindIndex(DisplayedEntries(column), entry => entry.Id == id);
            if (row < 0) return false;
            drawingGrid.CurrentCell = drawingGrid[column, row];
            return true;
        }

        private void UpdateDisplayedDrawings()
        {
            visibleDrawings = Current.Layers.Select((layer, index) => Catalog.Layers[index].Entries.Where(entry => {
                var drawing = layer.Drawings[entry.Id];
                return (filteredAssignee == null || (drawing.Assignee ?? "") == filteredAssignee) &&
                    (filteredCompletion == 0 || drawing.Complete == (filteredCompletion == 1));
            }).ToArray()).ToArray();
        }
    }
}
