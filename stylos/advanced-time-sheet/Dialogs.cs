using System;
using System.Collections.Generic;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed class AquaDialog : Form
    {
        private readonly bool resizable;
        private readonly Size designSize;
        private bool prepared, nativeCorners;

        internal AquaDialog(string title, Size designSize, Font font, bool resizable = false)
        {
            this.designSize = designSize;
            this.resizable = resizable;
            Text = title;
            Font = font;
            Size = designSize;
            AutoScaleMode = AutoScaleMode.Dpi;
            FormBorderStyle = FormBorderStyle.None;
            StartPosition = FormStartPosition.CenterParent;
            ShowInTaskbar = false;
            BackColor = Color.White;
        }

        internal void PrepareLayout(Control owner)
        {
            if (prepared) return;
            prepared = true;
            var dpi = CurrentAutoScaleDimensions;
            AutoScaleDimensions = new SizeF(96, 96);
            PerformAutoScale();
            MinimumSize = new Size((int)Math.Round(designSize.Width * dpi.Width / 96f),
                (int)Math.Round(designSize.Height * dpi.Height / 96f));
            Size = MinimumSize;
            if (owner is Form parent && parent.WindowState == FormWindowState.Minimized)
                StartPosition = FormStartPosition.CenterScreen;
        }

        protected override CreateParams CreateParams
        {
            get
            {
                var parameters = base.CreateParams;
                parameters.ClassStyle |= 0x20000; // CS_DROPSHADOW
                if (resizable) parameters.Style |= 0x00040000; // WS_THICKFRAME
                return parameters;
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct FrameMargins
        {
            internal int Left, Right, Top, Bottom;
        }

        [DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr handle, int attribute, ref int value, int size);

        [DllImport("dwmapi.dll")]
        private static extern int DwmExtendFrameIntoClientArea(IntPtr handle, ref FrameMargins margin);

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            try
            {
                int corner = 3; // DWMWCP_ROUNDSMALL
                var frame = new FrameMargins { Bottom = 1 };
                DwmExtendFrameIntoClientArea(Handle, ref frame);
                nativeCorners = DwmSetWindowAttribute(Handle, 33, ref corner, sizeof(int)) == 0;
            }
            catch (DllNotFoundException) { }
            catch (EntryPointNotFoundException) { }
            UpdateCorners();
        }

        protected override void OnSizeChanged(EventArgs e)
        {
            base.OnSizeChanged(e);
            UpdateCorners();
        }

        private void UpdateCorners()
        {
            if (!IsHandleCreated || nativeCorners || ClientSize.Width < 10 || ClientSize.Height < 10) return;
            int radius = Math.Max(6, (int)Math.Round(8 * CurrentAutoScaleDimensions.Width / 96f));
            using (var path = AquaPaint.RoundedFace(ClientRectangle, radius))
            {
                var previous = Region;
                Region = new Region(path);
                previous?.Dispose();
            }
        }

        protected override void WndProc(ref Message message)
        {
            const int ncCalculate = 0x0083, ncHitTest = 0x0084, ncActivate = 0x0086;
            if (message.Msg == ncCalculate) { message.Result = IntPtr.Zero; return; }
            if (message.Msg == ncActivate) message.LParam = new IntPtr(-1);
            base.WndProc(ref message);
            if (resizable && message.Msg == ncHitTest && message.Result.ToInt32() == 1)
            {
                long position = message.LParam.ToInt64();
                var point = PointToClient(new Point(unchecked((short)position), unchecked((short)(position >> 16))));
                int grip = Math.Max(4, (int)Math.Round(6 * CurrentAutoScaleDimensions.Width / 96f));
                int horizontal = point.X < grip ? 10 : point.X >= ClientSize.Width - grip ? 11 : 0;
                if (point.Y < grip) message.Result = (IntPtr)(horizontal == 0 ? 12 : horizontal + 3);
                else if (point.Y >= ClientSize.Height - grip) message.Result = (IntPtr)(horizontal == 0 ? 15 : horizontal + 6);
                else if (horizontal != 0) message.Result = (IntPtr)horizontal;
            }
        }
    }

    internal sealed partial class Editor
    {
        private void NewProject()
        {
            var settings = Ask("新建摄影表", new[] { "镜头名称", "秒数", "余格", "帧率", "图层数量", "制表人（可留空）" },
                new[] { "未命名镜头", "6", "0", "24", "1", "" });
            if (settings == null) return;
            int seconds, remainder, fps, layers;
            if (string.IsNullOrWhiteSpace(settings[0]) || !int.TryParse(settings[1], out seconds) || !int.TryParse(settings[2], out remainder) ||
                !int.TryParse(settings[3], out fps) || !int.TryParse(settings[4], out layers) ||
                fps < 1 || fps > 120 || seconds < 0 || remainder < 0 || remainder >= fps ||
                layers < 1 || layers > Sheet.MaxLayers || (long)seconds * fps + remainder > Sheet.MaxFrames ||
                (long)seconds * fps + remainder < 1)
                throw new InvalidDataException("请输入有效的镜头名称、帧率、时长及图层数量。");
            if (!ResolveUnsaved()) return;
            LoadSheet(Sheet.New(settings[0], seconds * fps + remainder, fps, layers, settings[5]), null, "新建摄影表");
            history.MarkUnsaved();
            UpdateHeader(false);
        }

        private void BrowseProject()
        {
            if (!ResolveUnsaved()) return;
            string path = PickOpen("摄影表 (*.sxf;*.ats.json)|*.sxf;*.ats.json|STYLOS 摄影表 (*.sxf)|*.sxf|高级摄影表 (*.ats.json)|*.ats.json");
            if (path != null) OpenSheetFile(path);
        }

        private void OpenSheetFile(string path)
        {
            if (path.EndsWith(".sxf", StringComparison.OrdinalIgnoreCase)) OpenSnapshot(NativeBridge.ReadSxf(RequireProjectLocation(path)));
            else OpenProject(path);
        }

        private void RenumberRange()
        {
            grid.EndEdit();
            if (grid.CurrentCell == null || !IsDouga(grid.CurrentCell.ColumnIndex))
                throw new InvalidOperationException("请选择一格动画编号。");
            int column = grid.CurrentCell.ColumnIndex;
            int first = grid.CurrentCell.RowIndex;
            var selected = Selected().Where(c => c.Item2 == column && c.Item1 >= first).ToArray();
            int end = selected.Length > 1 ? selected.Max(c => c.Item1) + 1 : Current.Frames;
            string[] values = Ask("调整后续动画编号", new[] { "当前画张的新编号", "调整到第几帧" },
                new[] { ActiveLayer().Cell(first, true), Symbols.Number(end) });
            if (values == null) return;
            int number, last;
            if (!int.TryParse(values[0], out number) || !int.TryParse(values[1], out last) ||
                last <= first || last > Current.Frames)
                throw new InvalidOperationException("请输入有效的整数编号和结束帧。");
            Commit(next => next.Layers[LayerIndex(column)].RenumberDrawings(first, last - 1, number), "已调整动画编号");
        }

        private void OpenProject(string path)
        {
            path = RequireProjectLocation(path);
            string revision;
            var saved = Storage.LoadProject(path, out revision);
            BindProjectDirectory(saved, path);
            LoadSheet(saved, path, Path.GetFileName(path), revision);
        }

        private static string RequireProjectLocation(string path, bool newFile = false) =>
            ProjectFiles.ValidLocation(path, newFile) ??
                throw new IOException("无法确认摄影表文件的位置。请选择回收站以外、可访问的工程路径。");

        [System.Runtime.InteropServices.DllImport("user32.dll", EntryPoint = "SendMessageW")]
        private static extern IntPtr SetRedraw(IntPtr handle, int message, IntPtr enabled, IntPtr unused);

        private void LoadSheet(Sheet loaded, string path, string message, string revision = null)
        {
            if (projectPath != null && !FlushAutosave(reportFailure: false))
                throw new IOException("当前摄影表还有未能保存的修改。请先另存为，或检查原路径后再切换。");
            DrainAutosave();
            ResetAutosaveState();
            manualSaveError = null;
            ClearRecovery();
            SaveFocusPosition();
            var resume = path == null ? null : ReadLocalRecord<FocusPosition>(FocusRecord(path));
            if (resume != null && resume.Project != loaded.ProjectId) resume = null;
            bool resumeFocus = resume?.Enabled ?? (focusMode || !testMode && Preference("Focus", 0, 1) != 0);
            focusDrawingId = null;
            focusViewChanged = false;
            bool wasDark = dark;
            if (focusMode) UpdateFocusState(false);
            projectEpoch++;
            ResetLightOriginal();
            ClearLightSnapshot();
            scoreLightClicks.Clear();
            listLightClicks.Clear();
            history.Reset(loaded);
            lastNativeWrite = null;
            hiddenLayers.Clear();
            filteredAssignee = null;
            filteredCompletion = 0;
            projectPath = path;
            projectRevision = revision;
            bool restoreFocus = resumeFocus && (!string.IsNullOrEmpty(SelfId(Current)) ||
                !Current.Layers.Any(layer => layer.ActiveDrawings().Any(drawing => drawing.Assignee != null)));
            if (restoreFocus) UpdateFocusState(true);
            IntPtr visibleHandle = Visible && IsHandleCreated ? Handle : IntPtr.Zero;
            if (visibleHandle != IntPtr.Zero) SetRedraw(visibleHandle, 0x000b, IntPtr.Zero, IntPtr.Zero);
            SuspendLayout();
            mainLayout.SuspendLayout();
            try
            {
                if (!initialAppearanceApplied || wasDark != WantsDarkTheme()) ApplyTheme();
                RefreshData(true);
                InitializeNotePanel(loaded.Note);
                if (focusMode)
                {
                    if (resume?.Enabled == true) ShowPage(true, false);
                    LocateFirstFocusDrawing();
                    if (resume?.Enabled == true) RestoreFocusDrawing(resume.Drawing);
                }
                hint.Text = message;
                DismissRecent(false);
            }
            finally
            {
                mainLayout.ResumeLayout(true);
                ResumeLayout(true);
                if (visibleHandle != IntPtr.Zero)
                {
                    SetRedraw(visibleHandle, 0x000b, new IntPtr(1), IntPtr.Zero);
                    RedrawWindow(visibleHandle, IntPtr.Zero, IntPtr.Zero, 0x0185);
                }
            }
            QueueRecentProject(path, loaded);
        }

        private void BindProjectDirectory(Sheet loaded, string path)
        {
            string folder = Path.GetDirectoryName(path);
            string name = loaded.NativeRelativePath ?? Path.GetFileName(loaded.Native?.Target);
            string known = string.IsNullOrEmpty(name) ? null : ProjectFiles.ValidLocation(ProjectFiles.Within(folder, name));
            string[] candidates = Directory.EnumerateFiles(folder, "*.sxf").Select(file => ProjectFiles.ValidLocation(file))
                .Where(file => file != null).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
            string target = candidates.Length == 1 ? candidates[0] : known != null && loaded.Native != null &&
                (string.Equals(known, loaded.Native.Target, StringComparison.OrdinalIgnoreCase) ||
                 NativeBridge.IsBoundFile(loaded.Native, known)) ? known : null;
            if (target == null && candidates.Length == 0 && loaded.UseExternalNativePath && loaded.Native != null)
                target = ProjectFiles.ValidLocation(loaded.Native.Target);
            if (target == null)
            {
                loaded.DetachedNative = loaded.Native ?? loaded.DetachedNative;
                loaded.Native = null;
                return;
            }
            try { BindNativeTarget(loaded, RequireProjectLocation(target), path); }
            catch (Exception error) when (error is IOException || error is InvalidDataException || error is UnauthorizedAccessException)
            {
                System.Diagnostics.Trace.TraceWarning("Could not automatically link SXF: {0}", error.Message);
                loaded.DetachedNative = loaded.Native ?? loaded.DetachedNative;
                loaded.Native = null;
            }
        }

        private static void BindNativeTarget(Sheet loaded, string target, string atsPath)
        {
            var baseline = loaded.Native ?? loaded.DetachedNative;
            if (baseline != null && baseline.Fps > 0 && !string.Equals(baseline.Target, target, StringComparison.OrdinalIgnoreCase))
            {
                string oldRoot = Path.GetDirectoryName(baseline.Target), newRoot = Path.GetDirectoryName(target);
                Func<string, string> rebase = file => {
                    if (string.IsNullOrEmpty(file) || !Path.IsPathRooted(file)) return file;
                    var rebound = ProjectFiles.Within(newRoot, ProjectFiles.Relative(oldRoot, file));
                    return File.Exists(rebound) ? rebound : file;
                };
                foreach (var layer in loaded.Layers)
                {
                    foreach (var key in layer.References.Keys.ToArray()) layer.References[key] = rebase(layer.References[key]);
                    foreach (var drawing in layer.Drawings.Values) drawing.Reference = rebase(drawing.Reference);
                }
            }
            if (baseline == null || baseline.Fps <= 0) loaded.PendingNativeImport = true;
            loaded.Native = baseline == null || baseline.Fps <= 0 ? NativeBridge.ReadSxf(target) :
                new NativeSnapshot { Target = target, Fps = baseline.Fps, Rows = baseline.Rows,
                    Fingerprint = baseline.Fingerprint, SourceFileHash = baseline.SourceFileHash };
            loaded.DetachedNative = null;
            loaded.NativeRelativePath = atsPath == null ? null : ProjectFiles.Relative(Path.GetDirectoryName(atsPath), target);
            loaded.UseExternalNativePath = atsPath != null && loaded.NativeRelativePath == null;
        }

        private void ChooseNativeTarget()
        {
            string file = PickOpen("STYLOS 律表 (*.sxf)|*.sxf", "选择对应的原生律表");
            if (file == null) return;
            grid.EndEdit();
            var next = Current.Copy();
            BindNativeTarget(next, RequireProjectLocation(file), projectPath);
            history.Commit(next);
            RefreshData(true);
            hint.Text = "已关联 SXF · " + Path.GetFileName(file);
        }

        private bool RequireNativeForAction()
        {
            if (Current.Native != null && Current.Native.Fps > 0 &&
                ProjectFiles.ValidLocation(Current.Native.Target) != null) return true;
            if (Prompt(this, "此操作需要关联原生 SXF。现在选择对应的文件吗？", "关联 STYLOS 律表",
                MessageBoxButtons.YesNo, MessageBoxIcon.Question, MessageBoxDefaultButton.Button2) != DialogResult.Yes)
                return false;
            var before = Current;
            ChooseNativeTarget();
            return Current != before && Current.Native != null && Current.Native.Fps > 0;
        }

        private Sheet RefreshFromSnapshot(Sheet source, NativeSnapshot fresh)
        {
            var merge = new NativeRefresh(false);
            var next = merge.Apply(source, fresh);
            if (merge.Conflicts.Count > 0)
            {
                var result = Prompt(this, string.Join("\n", merge.Conflicts.Take(16)) +
                    "\n\n「是」采用冲突处的原生值。「否」保留本地值。「取消」不刷新。",
                    "检查原生律表变更", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button3);
                if (result == DialogResult.Cancel) return null;
                if (result == DialogResult.Yes) next = new NativeRefresh(true).Apply(source, fresh);
            }
            Storage.Validate(next);
            return next;
        }

        private void RefreshNative()
        {
            if (viewOnly) throw new InvalidOperationException("请先切换到编辑模式再刷新原生律表。");
            if (!RequireNativeForAction()) return;
            grid.EndEdit();
            CommitNote();
            var fresh = NativeBridge.ReadSxf(RequireProjectLocation(Current.Native.Target));
            if (!Current.PendingNativeImport && NativeBridge.MatchesSavedProject(Current.Native, fresh)) { hint.Text = "原生律表没有变更"; return; }
            var next = RefreshFromSnapshot(Current, fresh);
            if (next == null) return;
            history.Commit(next);
            RefreshData(true);
            hint.Text = "已从原生律表刷新 · 可撤销";
        }

        private bool ResolveUnsaved()
        {
            if (!FlushAutosave(reportFailure: true)) return false;
            if (!history.Dirty) return true;
            var result = Prompt(this, "保存此镜头的修改？", "高级摄影表",
                MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
            if (result == DialogResult.No) { ClearRecovery(); return true; }
            if (result != DialogResult.Yes) return false;
            bool success = false;
            RunAction(() => success = SaveProject(false));
            return success;
        }

        private bool SaveProject(bool saveAs)
        {
            autosavePaused = true;
            try
            {
                DrainAutosave();
                if (!SaveProjectCore(saveAs)) return false;
                manualSaveError = null;
                UpdateStatusText();
                return true;
            }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException)
            {
                manualSaveError = error.Message;
                UpdateStatusText();
                throw;
            }
            finally
            {
                autosavePaused = false;
                ScheduleAutosave();
            }
        }

        private bool SaveProjectCore(bool saveAs)
        {
            CommitNote();
            grid.EndEdit();
            string path = projectPath;
            string expected = projectRevision;
            if (path == null || saveAs)
            {
                path = PickSave("高级摄影表 JSON (*.ats.json)|*.ats.json",
                    Current.Native == null ? Current.Name : Path.GetFileNameWithoutExtension(Current.Native.Target), ".ats.json",
                    Current.Native == null ? null : Path.GetDirectoryName(Current.Native.Target),
                    confirmedRevision => expected = confirmedRevision);
                if (path != null && string.Equals(path, projectPath, StringComparison.OrdinalIgnoreCase))
                    expected = projectRevision;
            }
            if (path == null) return false;
            if (!path.EndsWith(".ats.json", StringComparison.OrdinalIgnoreCase))
                throw new IOException("请选择 .ats.json 文件。");
            path = RequireProjectLocation(path, true);
            var saved = Current.Copy();
            var native = saved.Native;
            saved.NativeRelativePath = ProjectFiles.Relative(Path.GetDirectoryName(Path.GetFullPath(path)), native?.Target);
            saved.UseExternalNativePath = native != null && saved.NativeRelativePath == null;
            projectRevision = Storage.SaveProject(path, saved, expected);
            projectPath = path;
            history.MarkSaved();
            ResetAutosaveState();
            ClearRecovery();
            UpdateHeader(false);
            hint.Text = "已保存 " + Path.GetFileName(path);
            QueueRecentProject(path, saved);
            return true;
        }

        private void ExportCsv(bool drawings)
        {
            grid.EndEdit();
            string path = PickSave("CSV 表格 (*.csv)|*.csv", Current.Name + (drawings ? "-画张" : "-摄影表"), ".csv");
            if (path == null) return;
            Storage.SaveText(path, drawings ? Editing.ExportDrawings(Current) : Editing.ExportFrames(Current));
            hint.Text = "已导出 " + Path.GetFileName(path);
        }

        private void ExportDrawingList()
        {
            grid.EndEdit();
            string path = PickSave("CSV 表格 (*.csv)|*.csv", Current.Name + "-画张清单", ".csv");
            if (path != null)
            {
                Storage.SaveText(path, Tabular.Write(Reports.CompactDrawings(Current, Catalog), ','));
                hint.Text = "已导出 " + Path.GetFileName(path);
            }
        }

        private void ExportWorkbook()
        {
            grid.EndEdit();
            string path = PickSave("Excel 工作簿 (*.xlsx)|*.xlsx", Current.Name, ".xlsx");
            if (path != null)
            {
                Storage.Save(path, Workbook.Create(Current, Catalog));
                hint.Text = "已导出 " + Path.GetFileName(path);
            }
        }

        private string PickOpen(string filter, string title = "")
        {
            using (var dialog = new OpenFileDialog { Filter = filter, Title = title, CheckFileExists = true })
                return dialog.ShowDialog(this) == DialogResult.OK ? dialog.FileName : null;
        }

        private string PickSave(string filter, string defaultName, string suffix, string initialDirectory = null,
            Action<string> confirmRevision = null)
        {
            foreach (char invalid in Path.GetInvalidFileNameChars()) defaultName = defaultName.Replace(invalid, '_');
            using (var dialog = new SaveFileDialog {
                Filter = filter, FileName = defaultName + suffix, AddExtension = false, OverwritePrompt = false,
                InitialDirectory = initialDirectory ?? ""
            })
            {
                if (dialog.ShowDialog(this) != DialogResult.OK) return null;
                string result = dialog.FileName;
                if (!result.EndsWith(suffix, StringComparison.OrdinalIgnoreCase)) result += suffix;
                string revision = confirmRevision == null ? null : Storage.ProjectRevision(result);
                if ((confirmRevision == null ? File.Exists(result) : revision != null) &&
                    Prompt(this, "替换 " + Path.GetFileName(result) + "？",
                    "确认覆盖", MessageBoxButtons.OKCancel, MessageBoxIcon.Warning,
                    MessageBoxDefaultButton.Button2) != DialogResult.OK) return null;
                confirmRevision?.Invoke(revision);
                return result;
            }
        }

        [System.Runtime.InteropServices.DllImport("dwmapi.dll")]
        private static extern int DwmSetWindowAttribute(IntPtr window, int attribute, ref int value, int size);

        private DialogResult ShowThemed(Form form, IWin32Window owner = null)
        {
            if (form is AquaDialog aqua)
            {
                aqua.PrepareLayout(owner as Control ?? this);
                aqua.Owner = owner as Form ?? this;
            }
            else if (form.AutoScaleMode == AutoScaleMode.Dpi && !form.IsHandleCreated)
            {
                form.AutoScaleDimensions = new SizeF(96, 96);
                form.PerformAutoScale();
            }
            var theme = AquaTheme.For(this);
            theme.Apply(form);
            foreach (var child in DialogControls(form))
            {
                if (child is DataGridView table)
                {
                    table.EnableHeadersVisualStyles = false;
                    theme.StyleGrid(table);
                }
                if (child is TabControl tabs && theme.IsDark)
                {
                    tabs.DrawMode = TabDrawMode.OwnerDrawFixed;
                    tabs.DrawItem += (_, e) => {
                        using (var fill = new SolidBrush(e.Index == tabs.SelectedIndex ? theme.Header : theme.Toolbar))
                            e.Graphics.FillRectangle(fill, e.Bounds);
                        TextRenderer.DrawText(e.Graphics, tabs.TabPages[e.Index].Text, tabs.Font, e.Bounds, theme.Text,
                            TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                    };
                }
            }
            if (theme.IsDark)
            {
                int value = 1;
                try
                {
                    if (DwmSetWindowAttribute(form.Handle, 20, ref value, sizeof(int)) != 0)
                        DwmSetWindowAttribute(form.Handle, 19, ref value, sizeof(int));
                }
                catch (System.Runtime.InteropServices.ExternalException) { }
                catch (DllNotFoundException) { }
                catch (EntryPointNotFoundException) { }
            }
            return form.ShowDialog(owner ?? this);
        }

        private void MountAquaDialog(AquaDialog window, Control content, Control actions)
        {
            var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 2,
                Padding = new Padding(20, 16, 20, 20), Margin = Padding.Empty };
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            content.Dock = DockStyle.Fill;
            content.Margin = Padding.Empty;
            actions.Dock = DockStyle.Fill;
            actions.Margin = new Padding(0, 16, 0, 0);
            layout.Controls.Add(content, 0, 0);
            layout.Controls.Add(actions, 0, 1);
            window.Controls.Add(layout);
            window.Controls.Add(CreateCaption(window));
        }

        private static FlowLayoutPanel DialogActions(FlowDirection direction = FlowDirection.RightToLeft) =>
            new FlowLayoutPanel { AutoSize = true, WrapContents = false, FlowDirection = direction, Margin = Padding.Empty };

        private static IEnumerable<Control> DialogControls(Control root)
        {
            foreach (Control child in root.Controls)
            {
                yield return child;
                foreach (var descendant in DialogControls(child)) yield return descendant;
            }
        }

        private DialogResult Prompt(IWin32Window owner, string text, string title,
            MessageBoxButtons buttons = MessageBoxButtons.OK, MessageBoxIcon icon = MessageBoxIcon.None,
            MessageBoxDefaultButton defaultButton = MessageBoxDefaultButton.Button1)
        {
            if (!dark) return MessageBox.Show(owner, text, title, buttons, icon, defaultButton);
            using (var form = new Form { Text = title, Font = Font, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
                FormBorderStyle = FormBorderStyle.FixedDialog, ShowInTaskbar = false, MinimizeBox = false,
                MaximizeBox = false, StartPosition = FormStartPosition.CenterParent })
            {
                var body = new FlowLayoutPanel { AutoSize = true, FlowDirection = FlowDirection.TopDown,
                    WrapContents = false, Padding = new Padding(16), Dock = DockStyle.Fill };
                var notice = new FlowLayoutPanel { AutoSize = true, WrapContents = false };
                if (icon == MessageBoxIcon.Warning || icon == MessageBoxIcon.Question)
                {
                    var mark = icon == MessageBoxIcon.Warning ? SystemIcons.Warning : SystemIcons.Question;
                    var badge = new PictureBox { Size = new Size(32, 32), SizeMode = PictureBoxSizeMode.CenterImage,
                        Image = mark.ToBitmap() };
                    badge.Disposed += delegate { badge.Image.Dispose(); };
                    notice.Controls.Add(badge);
                }
                notice.Controls.Add(new Label { Text = text, AutoSize = true, MaximumSize = new Size(490, 0),
                    Margin = new Padding(7, 7, 5, 12) });
                body.Controls.Add(notice);
                var actions = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Anchor = AnchorStyles.Right };
                var choices = buttons == MessageBoxButtons.YesNoCancel ?
                    new[] { DialogResult.Yes, DialogResult.No, DialogResult.Cancel } :
                    buttons == MessageBoxButtons.YesNo ? new[] { DialogResult.Yes, DialogResult.No } :
                    buttons == MessageBoxButtons.OKCancel ? new[] { DialogResult.OK, DialogResult.Cancel } :
                    new[] { DialogResult.OK };
                for (int index = 0; index < choices.Length; index++)
                {
                    var result = choices[index];
                    bool isDefault = index == ((int)defaultButton >> 8);
                    var button = new AquaButton(result == DialogResult.Yes ? "是" : result == DialogResult.No ? "否" :
                        result == DialogResult.Cancel ? "取消" : "确定", 72, isDefault) { DialogResult = result };
                    actions.Controls.Add(button);
                    if (isDefault) form.AcceptButton = button;
                    if (result == DialogResult.Cancel || choices.Length == 1 || buttons == MessageBoxButtons.YesNo && result == DialogResult.No)
                        form.CancelButton = button;
                }
                body.Controls.Add(actions);
                form.Controls.Add(body);
                form.Shown += delegate { if (form.AcceptButton is Control button && button.CanSelect) button.Select(); };
                return ShowThemed(form, owner);
            }
        }

        private Form Panel(string title, int width, int height)
        {
            return new Form {
                Text = title, Font = Font, Size = new Size(width, height), MinimumSize = new Size(width, height),
                StartPosition = FormStartPosition.CenterParent, AutoScaleMode = AutoScaleMode.Dpi,
                ShowInTaskbar = false, MinimizeBox = false, MaximizeBox = false, BackColor = Color.White
            };
        }

        private string[] Ask(string title, string[] labels, string[] values, Form owner = null)
        {
            using (var form = new AquaDialog(title, new Size(470, 124 + labels.Length * 44), Font))
            {
                var rows = new TableLayoutPanel {
                    ColumnCount = 2, RowCount = labels.Length
                };
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
                var editors = new TextBox[labels.Length];
                for (int i = 0; i < labels.Length; i++)
                {
                    rows.RowStyles.Add(new RowStyle(SizeType.Absolute, 39));
                    rows.Controls.Add(new Label { Text = labels[i], AutoSize = true, Anchor = AnchorStyles.Left }, 0, i);
                    var field = new AquaEntry { Text = values[i], Anchor = AnchorStyles.Left | AnchorStyles.Right };
                    editors[i] = field.InputControl;
                    rows.Controls.Add(field, 1, i);
                }
                var buttons = DialogActions();
                var accept = new AquaButton(title == "修改帧率" ? "应用" : "确定", 75, true) { DialogResult = DialogResult.OK, AutoSize = true };
                var cancel = new AquaButton("取消", 75) { DialogResult = DialogResult.Cancel, AutoSize = true };
                buttons.Controls.Add(accept);
                buttons.Controls.Add(cancel);
                MountAquaDialog(form, rows, buttons);
                form.AcceptButton = accept;
                form.CancelButton = cancel;
                form.ActiveControl = editors[0];
                return ShowThemed(form, owner) == DialogResult.OK ? editors.Select(t => t.Text.Trim()).ToArray() : null;
            }
        }

        private void EditShot()
        {
            grid.EndEdit();
            string[] values = Ask("镜头设置", new[] { "镜头名称", "总帧数" },
                                  new[] { Current.Name, Current.Frames.ToString() });
            if (values == null) return;
            int frames;
            if (values[0].Length == 0 || !int.TryParse(values[1], out frames) || frames < 1 || frames > Sheet.MaxFrames)
                throw new InvalidDataException("请输入有效的镜头名称、总帧数。");
            if (Editing.TrimsData(Current, frames) &&
                Prompt(this, "缩短后将移除末尾的曝光。继续吗？", "确认缩短本卡时长",
                    MessageBoxButtons.OKCancel, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.OK) return;
            Commit(next => { Editing.Resize(next, frames); next.Name = values[0]; }, "已更新镜头");
        }

        private void EditFrameRate()
        {
            var answer = Ask("修改帧率", new[] { "帧率（fps）" }, new[] { Current.Fps.ToString() });
            if (answer == null) return;
            int fps;
            if (!int.TryParse(answer[0], out fps) || fps < 1 || fps > 120)
                throw new InvalidDataException("帧率应为 1–120 的整数。");
            SetFrameRate(fps);
        }

        private void SetFrameRate(int fps)
        {
            if (fps != Current.Fps) Commit(next => next.Fps = fps, "已修改帧率", preserveCatalog: true);
        }

        private void EditDuration(int frames)
        {
            grid.EndEdit();
            if (frames == Current.Frames) return;
            if (frames < 1 || frames > Sheet.MaxFrames) throw new InvalidDataException("镜头时长超出帧数上限。");
            if (Editing.TrimsData(Current, frames) &&
                Prompt(this, "缩短后将移除末尾的曝光。画张资料会保留在项目中。继续吗？",
                    "确认缩短本卡时长", MessageBoxButtons.OKCancel, MessageBoxIcon.Warning,
                    MessageBoxDefaultButton.Button2) != DialogResult.OK) { UpdateDuration(); return; }
            Commit(next => Editing.Resize(next, frames), "已更新本卡时长");
        }

        private void AnimationNumber(bool reuse)
        {
            grid.EndEdit();
            int frame = AnimationFrame();
            int index = LayerIndex(grid.CurrentCell.ColumnIndex);
            var current = Current.Layers[index].DrawingAtFrame(frame);
            var values = Ask(reuse ? "指定复用" : "锁定动画编号",
                new[] { reuse ? "本层已有动画编号" : "新的动画编号（保留画张及制作资料）" },
                new[] { current?.Label ?? "" });
            if (values == null) return;
            int number;
            if (!int.TryParse(values[0], out number)) throw new InvalidDataException("请输入正整数动画编号。");
            Commit(next => Editing.SetAnimation(next.Layers[index], frame, number, reuse),
                reuse ? "已指定复用" : "已锁定编号");
        }

        private int AnimationFrame()
        {
            if (grid.CurrentCell == null || !IsDouga(grid.CurrentCell.ColumnIndex))
                throw new InvalidOperationException("请在动画栏选择操作的帧。");
            return grid.CurrentCell.RowIndex;
        }

        private void InsertAnimation()
        {
            grid.EndEdit();
            int frame = AnimationFrame(), index = LayerIndex(grid.CurrentCell.ColumnIndex);
            int highest = Current.Layers[index].ActiveDrawings().Select(d =>
                int.TryParse(d.Label, out int number) ? number : 0).DefaultIfEmpty().Max();
            var values = Ask("插入动画并顺延本层", new[] { "插入张数", "拍数", "起始动画编号" },
                new[] { "1", "2", Symbols.Number(Math.Min(99999999, highest + 1)) });
            if (values == null) return;
            int count, beats, first;
            if (!int.TryParse(values[0], out count) || !int.TryParse(values[1], out beats) ||
                !int.TryParse(values[2], out first)) throw new InvalidDataException("请输入有效的动画编号、张数和拍数。");
            Commit(next => Editing.InsertAnimation(next, index, frame, count, beats, first),
                "已插入动画 · 本层后续曝光已顺延");
        }

        private void AddLayer()
        {
            InsertLayer(Current.Layers.Count);
        }

        private void InsertLayer(int index)
        {
            if (Current.Layers.Count >= Sheet.MaxLayers) throw new InvalidOperationException("已达到图层上限。");
            if (index < 0 || index > Current.Layers.Count) return;
            using (var form = new Form { Text = "新建图层", Font = Font, ClientSize = new Size(300, 113),
                FormBorderStyle = FormBorderStyle.FixedDialog, StartPosition = FormStartPosition.CenterParent,
                MaximizeBox = false, MinimizeBox = false, ShowInTaskbar = false, BackColor = Pale })
            {
                var name = new TextBox { Text = "AGo", Location = new Point(95, 12), Width = 190, AccessibleName = "图层名称" };
                var folders = new AquaCheck { Text = "创建同名文件夹", Checked = true, AutoSize = true,
                    Location = new Point(15, 45), BackColor = Pale };
                var ok = new AquaButton("新建", 75, true) { DialogResult = DialogResult.OK, Location = new Point(210, 76) };
                var cancel = new AquaButton("取消", 75) { DialogResult = DialogResult.Cancel, Location = new Point(127, 76) };
                form.Controls.AddRange(new Control[] { new Label { Text = "图层名称", AutoSize = true, Location = new Point(15, 15) },
                    name, folders, cancel, ok });
                form.AcceptButton = ok;
                form.CancelButton = cancel;
                form.Shown += delegate { name.Focus(); name.SelectAll(); };
                if (ShowThemed(form) != DialogResult.OK) return;
                string value = name.Text.Trim();
                CheckLayerName(value, -1);
                NativeBridge.CheckNewLayerName(value);
                Commit(next => next.Layers.Insert(index, new Layer {
                    Name = value, PendingNativeInsert = Current.Native != null && Current.Native.Fps > 0,
                    CreateNativeFolders = folders.Checked
                }), "已新建图层 " + value, true);
                GoToCell(index, grid.CurrentCell?.RowIndex ?? 0);
            }
        }

        private void RenameLayer()
        {
            Layer layer = ActiveLayer();
            int index = LayerIndex(grid.CurrentCell.ColumnIndex);
            string[] values = Ask("重命名图层", new[] { "图层名称" }, new[] { layer.Name });
            if (values == null || values[0] == layer.Name) return;
            CheckLayerName(values[0], index);
            Commit(next => next.Layers[index].Name = values[0], "已重命名图层", true);
        }

        private void CheckLayerName(string name, int except)
        {
            if (name.Length == 0 || Current.Layers.Where((l, i) => i != except)
                .Any(l => l.Name.Equals(name, StringComparison.OrdinalIgnoreCase)))
                throw new InvalidDataException("图层名称不能为空或重名。");
        }

        private void BindReference()
        {
            grid.EndEdit();
            Layer layer = ActiveLayer();
            int index = LayerIndex(grid.CurrentCell.ColumnIndex);
            string label = Symbols.Normalize(layer.Cell(grid.CurrentCell.RowIndex, false));
            if (!Symbols.IsDrawing(label)) throw new InvalidOperationException("请选择有原画编号的帧。");
            string file = PickOpen("图片 (*.jpg;*.jpeg;*.png;*.tif;*.tga;*.bmp;*.cpg)|*.jpg;*.jpeg;*.png;*.tif;*.tga;*.bmp;*.cpg|全部文件 (*.*)|*.*",
                                   "为 " + layer.Name + "-" + label + " 选择原画参考");
            if (file == null) return;
            Commit(next => {
                var target = next.Layers[index];
                target.References[label] = file;
                foreach (var d in target.Drawings.Values.Where(d => d.Origin != null && d.Origin.StartsWith("genga:")))
                {
                    string key = d.Origin.Substring(6);
                    string path;
                    if (!target.References.TryGetValue(key, out path))
                        target.References.TryGetValue(Symbols.ReferenceSource(key), out path);
                    d.Reference = path;
                }
            }, "已记录 " + Path.GetFileName(file));
        }

        private static Button FormButton(FlowLayoutPanel bar, string text, Action action)
        {
            var button = new AquaButton(text, Math.Max(75, TextRenderer.MeasureText(text, bar.Font).Width + 16)) { AutoSize = true };
            button.Click += delegate { action(); };
            bar.Controls.Add(button);
            return button;
        }

        private void ManagePeople()
        {
            using (var window = new AquaDialog("镜头人员", new Size(486, 350), Font, resizable: true))
            {
                var list = new ListBox { Dock = DockStyle.Fill, IntegralHeight = false, DrawMode = DrawMode.OwnerDrawFixed, ItemHeight = 29 };
                list.DrawItem += (s, e) =>
                {
                    if (e.Index < 0 || e.Index >= Current.People.Count) return;
                    var person = Current.People[e.Index];
                    e.DrawBackground();
                    int swatch = Math.Max(10, list.Font.Height * 3 / 4);
                    using (var brush = new SolidBrush(ColorTranslator.FromHtml(person.Color)))
                        e.Graphics.FillRectangle(brush, e.Bounds.X + 10, e.Bounds.Y + (e.Bounds.Height - swatch) / 2, swatch, swatch);
                    TextRenderer.DrawText(e.Graphics, person.Name, list.Font,
                        new Rectangle(e.Bounds.X + swatch + 20, e.Bounds.Y, Math.Max(1, e.Bounds.Width - swatch - 20), e.Bounds.Height),
                        e.ForeColor, TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
                    e.DrawFocusRectangle();
                };
                Action refresh = () => {
                    int selection = list.SelectedIndex;
                    list.Items.Clear();
                    foreach (Person person in Current.People) list.Items.Add(person.Name);
                    if (list.Items.Count != 0) list.SelectedIndex = Math.Max(0, Math.Min(selection, list.Items.Count - 1));
                };
                var actions = new TableLayoutPanel { AutoSize = true, ColumnCount = 2, RowCount = 1 };
                actions.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
                actions.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                var commands = DialogActions(FlowDirection.LeftToRight);
                actions.Controls.Add(commands, 0, 0);
                var dismiss = DialogActions();
                actions.Controls.Add(dismiss, 1, 0);
                FormButton(commands, "添加…", () => RunAction(() => { EditPerson(null, window); refresh(); }, window));
                FormButton(commands, "修改…", () => RunAction(() => {
                    if (list.SelectedIndex >= 0) EditPerson(Current.People[list.SelectedIndex], window);
                    refresh();
                }, window));
                FormButton(commands, "移除", () => RunAction(() => {
                    if (list.SelectedIndex < 0) return;
                    Person person = Current.People[list.SelectedIndex];
                    Commit(next => next.RemovePerson(person.Id), "已移除 " + person.Name);
                    refresh();
                }, window));
                window.CancelButton = FormButton(dismiss, "关闭", window.Close);
                MountAquaDialog(window, list, actions);
                window.Shown += (_, __) => list.ItemHeight = Math.Max(list.ItemHeight, list.Font.Height + 10);
                refresh();
                ShowThemed(window);
            }
        }

        private void EditPerson(Person person, Form owner)
        {
            string name = person == null ? "" : person.Name;
            string[] values = Ask(person == null ? "添加人员" : "修改人员", new[] { "姓名" }, new[] { name }, owner);
            if (values == null) return;
            if (values[0].Length == 0) throw new InvalidDataException("人员姓名不能为空。");
            string[] palette = { "#4279B6", "#2C8468", "#B96243", "#8758AC", "#987513", "#227A91" };
            string color = person == null ? palette[Current.People.Count % palette.Length] : person.Color;
            using (var picker = new ColorDialog { Color = ColorTranslator.FromHtml(color), FullOpen = true })
            {
                if (picker.ShowDialog(owner) != DialogResult.OK) return;
                color = "#" + picker.Color.R.ToString("X2") + picker.Color.G.ToString("X2") + picker.Color.B.ToString("X2");
            }
            Commit(next => {
                Person entry = person == null ? new Person() : next.People.Single(p => p.Id == person.Id);
                entry.Name = values[0];
                entry.Color = color;
                if (person == null) next.People.Add(entry);
            }, "已更新人员");
        }

        private TimelineGrid ReadOnlyTable(params string[] columns)
        {
            var table = new TimelineGrid {
                Dock = DockStyle.Fill, ReadOnly = true, BackgroundColor = Color.White, GridColor = Border,
                AllowUserToAddRows = false, AllowUserToDeleteRows = false, RowHeadersVisible = false,
                AutoSizeColumnsMode = DataGridViewAutoSizeColumnsMode.Fill, MultiSelect = false,
                SelectionMode = DataGridViewSelectionMode.ColumnHeaderSelect
            };
            foreach (string column in columns)
                table.Columns.Add(new DataGridViewTextBoxColumn { Name = column, HeaderText = column, SortMode = DataGridViewColumnSortMode.NotSortable });
            return table;
        }

        private void ShowQuickReference()
        {
            using (var form = Panel("操作速查", 680, 460))
            using (var topics = new TabControl { Dock = DockStyle.Fill })
            {
                var pages = new[] {
                    new[] { "摄影表右键",
                        "打开｜打开当前格登记的原画或动画。\n" +
                        "右键图层表头｜在此层前或后新建图层。\n" +
                        "复制／剪切／粘贴｜从选区复制或移入表格。粘贴到同类列只写入原画组或动画组。\n" +
                        "清除内容｜清空选区，可以撤销。\n" +
                        "在画张清单中定位｜从当前帧跳到清单里的对应画张。\n" +
                        "前往本层第一张画｜定位到当前图层的首张画。\n" +
                        "锁定动画编号｜手工指定编号，保留这张画及其制作资料。\n" +
                        "指定复用｜让当前格引用本层已存在的动画编号。\n" +
                        "插入动画｜在所选帧插入画张，并顺延本层后续曝光。\n" +
                        "调整后续动画编号｜从当前帧到指定结束帧重新编号。\n" +
                        "将此循环区段独立／恢复复用｜切换当前区段是否与同类循环复用动画编号。\n" +
                        "绑定原画参考｜为当前原画指定参考文件。" },
                    new[] { "清单右键",
                        "双击画张｜打开登记的动画画张。\n" +
                        "前往律表｜跳到所选画张在摄影表中的曝光首帧。\n" +
                        "上一个／下一个曝光位置｜在同一张画的多处曝光之间切换。\n" +
                        "前往本层第一张画｜选中清单中当前层的首张画。\n" +
                        "分配人员｜给选中的画张设置负责人，也可取消分配。\n" +
                        "标记完成／取消完成｜修改所选画张的制作状态。复用位置共享同一份状态。" },
                    new[] { "保存与同步",
                        "文件 → 保存｜保存 .ats.json 项目，包含摄影表、镜头备注、人员分配和完成状态。\n" +
                        "文件 → 打开｜打开 .ats.json 项目可继续编辑已有制作记录。打开 SXF 时自动查找同目录的同名 .ats.json。基线不一致时会询问。\n" +
                        "STYLOS → 写入 STYLOS 摄影表｜写回原生支持的摄影表数据。先保存并关闭原生摄影表窗口。\n" +
                        "STYLOS → 显示原生摄影表备份｜定位最近的写回前 SXF 备份。" }
                };
                foreach (var page in pages)
                {
                    var tab = new TabPage(page[0]) { Padding = new Padding(12) };
                    tab.Controls.Add(new TextBox {
                        Dock = DockStyle.Fill, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical,
                        BackColor = Color.White, BorderStyle = BorderStyle.None, Text = page[1].Replace("\n", "\r\n\r\n")
                    });
                    topics.TabPages.Add(tab);
                }
                form.Controls.Add(topics);
                ShowThemed(form);
            }
        }

        private void ShowStatistics()
        {
            grid.EndEdit();
            using (var form = Panel("画张统计", 750, 470))
            {
                var tabs = new TabControl { Dock = DockStyle.Fill };
                var review = new TabPage("待确认身份");
                var overview = new TabPage("工作量");
                tabs.TabPages.Add(overview);
                tabs.TabPages.Add(review);
                form.Controls.Add(tabs);
                var counts = ReadOnlyTable("范围", "画张", "已完成", "未完成", "未分配", "完成比例");
                var peopleTable = ReadOnlyTable("图层 / 旧编号", "画张 ID", "人员", "完成状态");
                var commands = new FlowLayoutPanel { Dock = DockStyle.Bottom, AutoSize = true, Padding = new Padding(8) };
                overview.Controls.Add(counts);
                review.Controls.Add(peopleTable);
                review.Controls.Add(commands);
                var archived = new List<Tuple<int, Drawing>>();
                var selected = SelectedDrawings();
                Action fill = () => {
                    counts.Rows.Clear();
                    peopleTable.Rows.Clear();
                    archived.Clear();
                    Action<string, IEnumerable<Drawing>> add = (label, drawings) => {
                        var c = Statistics.Count(drawings);
                        counts.Rows.Add(label, c.Total, c.Complete, c.Pending, c.Unassigned, c.Ratio.ToString("P0"));
                    };
                    var all = Current.Layers.SelectMany(l => l.ActiveDrawings()).ToArray();
                    add("镜头 · " + Current.Name, all);
                    foreach (var layer in Current.Layers) add("图层 · " + layer.Name, layer.ActiveDrawings());
                    foreach (Person person in Current.People) add("人员 · " + person.Name, all.Where(d => d.Assignee == person.Id));
                    add("未分配", all.Where(d => d.Assignee == null));
                    for (int index = 0; index < Current.Layers.Count; index++)
                    {
                        Layer layer = Current.Layers[index];
                        var active = new HashSet<string>(layer.DrawingAt.Values);
                        foreach (var d in layer.Drawings.Values.Where(d => d.Managed && !active.Contains(d.Id)))
                        {
                            peopleTable.Rows.Add(layer.Name + " / " + d.Label, d.Id, d.Assignee == null ? "" : people[d.Assignee].Name,
                                                 d.Complete ? "已完成" : "未完成");
                            archived.Add(Tuple.Create(index, d));
                        }
                    }
                    foreach (var record in Current.RetiredDrawings)
                    {
                        var d = record.Drawing;
                        peopleTable.Rows.Add(record.Layer + " / " + d.Label, d.Id,
                            d.Assignee == null ? "" : people[d.Assignee].Name, d.Complete ? "已完成" : "未完成");
                        archived.Add(Tuple.Create(-1, d));
                    }
                };
                FormButton(commands, "转移到当前所选画张", () => RunAction(() => {
                    if (peopleTable.CurrentCell == null || selected.Count != 1)
                        throw new InvalidOperationException("请在表格中只选择一张目标动画画张，再打开统计。");
                    string sourceId = (string)peopleTable.Rows[peopleTable.CurrentCell.RowIndex].Cells[1].Value;
                    var entry = archived.Single(item => item.Item2.Id == sourceId);
                    int index = entry.Item1 >= 0 ? entry.Item1 :
                        Current.Layers.FindIndex(item => item.DrawingAt.ContainsValue(selected.Single()));
                    if (index < 0) throw new InvalidOperationException("请选择当前律表中的目标动画张。");
                    Layer originalLayer = Current.Layers[index];
                    Drawing target;
                    if (!originalLayer.Drawings.TryGetValue(selected.Single(), out target))
                        throw new InvalidOperationException("请选择原图层内的目标画张。");
                    if (target.Managed || Prompt(form, "将记录转移到 " + originalLayer.Name + "-" + target.Label + "？",
                        "确认画张身份", MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK)
                    {
                        if (target.Managed) throw new InvalidOperationException("目标已有制作记录。请先核对现有归属和状态。");
                        return;
                    }
                    Commit(next => {
                        var layer = next.Layers[index];
                        layer.Drawings[target.Id].Assignee = entry.Item2.Assignee;
                        layer.Drawings[target.Id].Complete = entry.Item2.Complete;
                        if (entry.Item1 >= 0) layer.Drawings.Remove(entry.Item2.Id);
                        else next.RetiredDrawings.RemoveAll(item => item.Drawing.Id == entry.Item2.Id);
                    }, "已转移制作记录");
                    fill();
                }));
                fill();
                ShowThemed(form);
            }
        }

        private NativeSnapshot ReadNative(string target, string title)
        {
            string csv = PickOpen("STYLOS CSV (*.csv)|*.csv", title);
            if (csv == null) return null;
            try { return NativeBridge.Read(csv, target, 0); }
            catch (System.Text.DecoderFallbackException)
            {
                string[] value = Ask("STYLOS CSV 编码", new[] { "代码页（简中 936 / 日文 932 / 繁中 950）" }, new[] { "936" });
                if (value == null) return null;
                int codePage;
                if (!int.TryParse(value[0], out codePage) || !new[] { 936, 932, 950 }.Contains(codePage))
                    throw new InvalidDataException("请输入 936、932 或 950。");
                return NativeBridge.Read(csv, target, codePage);
            }
        }

        private void ImportNative()
        {
            if (!ResolveUnsaved()) return;
            string target = PickOpen("STYLOS 作画摄影表 (*.sxf)|*.sxf", "选择导出 CSV 所用的 SXF");
            if (target == null) return;
            NativeSnapshot snapshot = ReadNative(target, "选择 STYLOS 导出的 CSV");
            if (snapshot == null) return;
            OpenSnapshot(snapshot);
        }

        private void ImportSxf() { ImportSxf(""); }

        private void ImportSxf(string caption)
        {
            if (!ResolveUnsaved()) return;
            string target = null;
            if (Path.IsPathRooted(caption) && caption.EndsWith(".sxf", StringComparison.OrdinalIgnoreCase) && File.Exists(caption))
                target = caption;
            else using (var dialog = new OpenFileDialog {
                Filter = "STYLOS 作画摄影表 (*.sxf)|*.sxf", Title = "选择当前镜头的 SXF",
                CheckFileExists = true, FileName = caption.Trim().TrimEnd(new[] { '*' }).Trim()
            })
            {
                if (dialog.ShowDialog(this) == DialogResult.OK) target = dialog.FileName;
            }
            if (target == null) return;
            OpenSnapshot(NativeBridge.ReadSxf(RequireProjectLocation(target)));
        }

        private void WriteNative()
        {
            if (viewOnly || !RequireNativeForAction()) return;
            if (Current.PendingNativeImport) throw new InvalidOperationException("请先从关联的原生律表刷新，核对后再写入。");
            grid.EndEdit();
            string target = RequireProjectLocation(Current.Native.Target);
            int insertions = NativeBridge.CountLayerInsertions(Current);
            var plan = insertions == 0 ? NativeBridge.Plan(Current, NativeBridge.ReadSxf(target), null) : null;
            if (plan != null && plan.Edits.Count == 0 && plan.Fps == 0 && plan.Frames == 0)
            { hint.Text = "没有需要写入的改动"; return; }
            string changes = insertions > 0 ? "插入 " + insertions + " 个图层并同步摄影表" : "写入 " + plan.Edits.Count + " 格";
            if (plan != null && plan.Fps != 0) changes += "，帧率改为 " + plan.Fps + " fps";
            if (plan != null && plan.Frames != 0) changes += "，本卡时长改为 " + plan.Frames + " 帧";
            if (Preference("SkipWritePrompt", 0, 1) == 0 &&
                !ConfirmNativeWrite(changes, target)) return;
            RequireProjectLocation(Current.Native.Target);
            string backup;
            var observed = NativeBridge.Write(Current, out backup);
            Commit(next => {
                next.Native = observed;
                foreach (var layer in next.Layers) layer.PendingNativeInsert = false;
                foreach (var drawing in next.Layers.SelectMany(layer => layer.ActiveDrawings()))
                    if (drawing.NativeLabel == null) drawing.NativeLabel = drawing.Label;
            }, backup == null ? "没有需要写入的改动" :
                "已写入并回读 · 备份 " + Path.GetFileName(backup));
            lastNativeWrite = Current;
            UpdateHeader(false);
        }

        private bool ConfirmNativeWrite(string changes, string target)
        {
            using (var form = new Form { Text = "写入 STYLOS 摄影表", Font = Font, AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink, StartPosition = FormStartPosition.CenterParent,
                FormBorderStyle = FormBorderStyle.FixedDialog, ShowInTaskbar = false, MaximizeBox = false, MinimizeBox = false,
                BackColor = Pale, ForeColor = Ink })
            {
                var panel = new FlowLayoutPanel { AutoSize = true, FlowDirection = FlowDirection.TopDown,
                    WrapContents = false, Padding = new Padding(18), Dock = DockStyle.Fill };
                panel.Controls.Add(new Label { Text = "将在原文件" + changes + "。写入前保留完整 SXF 备份。\n请先在 STYLOS 保存并关闭这张原生摄影表。\n\n" + target,
                    AutoSize = true, MaximumSize = new Size(490, 0), ForeColor = Ink });
                var skip = new AquaCheck { BackColor = Pale, Text = "不再提示", AutoSize = true, Margin = new Padding(0, 10, 0, 8) };
                panel.Controls.Add(skip);
                var buttons = new FlowLayoutPanel { AutoSize = true };
                var cancel = new AquaButton("取消", 76) { DialogResult = DialogResult.Cancel };
                var write = new AquaButton("写入", 76, true) { DialogResult = DialogResult.OK };
                buttons.Controls.Add(cancel);
                buttons.Controls.Add(write);
                panel.Controls.Add(buttons);
                form.Controls.Add(panel);
                form.CancelButton = cancel;
                form.AcceptButton = cancel;
                if (ShowThemed(form) != DialogResult.OK) return false;
                if (skip.Checked) SavePreference("SkipWritePrompt", 1);
                return true;
            }
        }

        private void ShowNativeBackups()
        {
            if (!RequireNativeForAction()) return;
            string target = Path.GetFullPath(Current.Native.Target);
            string folder = Path.GetDirectoryName(target);
            string prefix = Path.GetFileName(target) + ".";
            string latest = Directory.EnumerateFiles(folder, "*.ats-backup")
                .Where(path => Path.GetFileName(path).StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
                .OrderByDescending(File.GetCreationTimeUtc).FirstOrDefault();
            if (latest == null) { hint.Text = "同目录暂无此摄影表的备份"; return; }
            System.Diagnostics.Process.Start("explorer.exe", "/select,\"" + latest + "\"");
        }

        private void OpenSnapshot(NativeSnapshot snapshot)
        {
            bool createSidecar = false;
            if (snapshot.Fps > 0)
            {
                string sidecar = Path.ChangeExtension(snapshot.Target, ".ats.json");
                if (File.Exists(sidecar))
                {
                    Sheet saved = null;
                    string conflict = null;
                    string revision = null;
                    try { saved = Storage.LoadProject(sidecar, out revision); }
                    catch (Exception e) when (e is IOException || e is InvalidDataException ||
                        e is UnauthorizedAccessException || e is System.Runtime.Serialization.SerializationException ||
                        e is System.Xml.XmlException)
                    {
                        conflict = "同名项目无法读取。将保留此文件。\n" + e.Message;
                    }
                    if (saved != null)
                    {
                        if (!saved.PendingNativeImport && NativeBridge.MatchesSavedProject(saved.Native, snapshot))
                        {
                            saved.Native = snapshot;
                            saved.NativeRelativePath = Path.GetFileName(snapshot.Target);
                            LoadSheet(saved, sidecar, "已恢复同名高级摄影表", revision);
                            return;
                        }
                        var previous = saved.Native ?? saved.DetachedNative;
                        if (previous != null && previous.Fps > 0)
                        {
                            var answer = Prompt(this, "原生 SXF 已变更。选「是」刷新并保留制作记录。\n" +
                                "选「否」打开高级律表独立副本。选「取消」返回。",
                                "原生律表变更", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Warning,
                                MessageBoxDefaultButton.Button3);
                            if (answer == DialogResult.Cancel) return;
                            if (answer == DialogResult.Yes)
                            {
                                BindNativeTarget(saved, snapshot.Target, sidecar);
                                var refreshed = RefreshFromSnapshot(saved, snapshot);
                                if (refreshed == null) return;
                                LoadSheet(saved, sidecar, "正在恢复制作记录", revision);
                                history.Commit(refreshed);
                                RefreshData(true);
                                hint.Text = "已从原生律表刷新 · 可撤销";
                                return;
                            }
                            saved.DetachedNative = previous;
                            saved.Native = null;
                            saved.ProjectId = Guid.NewGuid().ToString("N");
                            LoadSheet(saved, null, "已打开独立副本 · 原项目保留");
                            return;
                        }
                        conflict = "同名高级律表尚未关联原生 SXF。\n\n" +
                            "选「是」关联并保留其内容。选「否」读取当前 SXF。选「取消」返回。";
                        var choice = Prompt(this, conflict, "摄影表版本不同",
                            MessageBoxButtons.YesNoCancel, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button3);
                        if (choice == DialogResult.Cancel) return;
                        if (choice == DialogResult.Yes)
                        {
                            BindNativeTarget(saved, snapshot.Target, sidecar);
                            LoadSheet(saved, sidecar, "已关联原生律表 · 制作记录保留", revision);
                            return;
                        }
                    }
                    else if (Prompt(this, conflict + "\n\n继续打开原生摄影表？", "高级摄影表",
                        MessageBoxButtons.OKCancel, MessageBoxIcon.Warning) != DialogResult.OK) return;
                }
                else createSidecar = true;
            }
            Sheet imported = NativeBridge.Import(snapshot);
            Storage.Validate(imported);
            if (createSidecar)
            {
                string path = RequireProjectLocation(Path.ChangeExtension(snapshot.Target, ".ats.json"), true);
                imported.NativeRelativePath = Path.GetFileName(snapshot.Target);
                string revision;
                try { revision = Storage.SaveProject(path, imported, null); }
                catch (Exception error) when (error is IOException || error is UnauthorizedAccessException)
                {
                    LoadSheet(imported, null, "正在独立查看 · 尚未保存 JSON");
                    if (Prompt(this, "无法创建同目录高级律表。是否另存到其他位置？\n" + error.Message,
                        "保存高级律表", MessageBoxButtons.YesNo, MessageBoxIcon.Information) == DialogResult.Yes)
                        SaveProject(true);
                    return;
                }
                LoadSheet(imported, path, "已建立高级律表", revision);
                return;
            }
            LoadSheet(imported, null, "已导入 STYLOS 摄影表 · " + Path.GetFileName(snapshot.Target));
        }

        private void PrepareNative()
        {
            grid.EndEdit();
            if (Current.Native == null) throw new InvalidOperationException("请先导入目标工程副本的 STYLOS CSV。");
            string target = PickOpen("STYLOS 作画摄影表 (*.sxf)|*.sxf", "核对目标 SXF 工程副本");
            if (target == null) return;
            var fresh = Current.Native.Fps > 0 ? NativeBridge.ReadSxf(target) :
                ReadNative(target, "选择目标工程副本刚导出的 STYLOS CSV");
            if (fresh == null) return;
            var plan = NativeBridge.Plan(Current, fresh, ActiveLayer().Name);
            if (plan.Edits.Count == 0) { hint.Text = "当前图层与 STYLOS 基线一致"; return; }
            using (var form = Panel("核对 STYLOS 交接", 710, 490))
            {
                var table = ReadOnlyTable("图层", "帧", "当前编号", "交接编号");
                foreach (var entry in plan.Edits) table.Rows.Add(entry.Layer, entry.Frame, entry.Before, entry.After);
                var notes = new Label { Dock = DockStyle.Top, Height = 58, Padding = new Padding(10, 5, 10, 0),
                    Text = target + "\n请备份整个镜头副本，在原生文件浏览器确认目标画张后逐格录入并保存。" };
                var commands = new FlowLayoutPanel { Dock = DockStyle.Bottom, AutoSize = true, Padding = new Padding(8) };
                form.Controls.Add(table);
                form.Controls.Add(notes);
                form.Controls.Add(commands);
                FormButton(commands, "保存交接单…", () => RunAction(() => {
                    string path = PickSave("交接单 (*.sync.json)|*.sync.json", Current.Name, ".sync.json");
                    if (path == null) return;
                    Storage.Save(path, Storage.Encode(plan));
                    hint.Text = "已保存交接单";
                }));
                FormButton(commands, "复制改动列表", () => RunAction(() =>
                    Clipboard.SetText(Tabular.Write(plan.Edits.Select(e =>
                        new[] { e.Layer, Symbols.Number(e.Frame), e.Before, e.After }), '\t'))));
                FormButton(commands, "关闭", form.Close);
                ShowThemed(form);
            }
        }

        private void VerifyNative()
        {
            string path = PickOpen("交接单 (*.sync.json)|*.sync.json");
            if (path == null) return;
            NativePlan plan = Storage.Decode<NativePlan>(File.ReadAllBytes(path));
            if (plan == null) throw new InvalidDataException("交接单为空。");
            NativeBridge.ValidateSnapshot(plan.Baseline);
            string target = PickOpen("STYLOS 作画摄影表 (*.sxf)|*.sxf", "选择核对用 SXF 工程副本");
            if (target == null) return;
            NativeSnapshot observed = plan.Baseline.Fps > 0 ? NativeBridge.ReadSxf(target) :
                ReadNative(target, "选择录入或恢复后重新导出的 STYLOS CSV");
            if (observed == null) return;
            var choice = Prompt(this, "核对交接完成后的数据请选择「是」。核对恢复后的原始数据请选择「否」。",
                "STYLOS 回读", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
            if (choice == DialogResult.Cancel) return;
            var differences = NativeBridge.Verify(plan, observed, choice == DialogResult.No);
            if (differences.Count == 0)
            {
                hint.Text = "摄影表回读一致";
                Prompt(this, "摄影表回读全部一致。请继续检查原生画张、动检和视频结果。", "STYLOS 回读");
                return;
            }
            string example = string.Join("、", differences.Take(20).Select(f => f <= 0 ? "表头" : "第 " + f + " 帧"));
            throw new InvalidDataException("回读内容有差异，共 " + differences.Count + " 行。\n" + example +
                "\n请检查目标工程，必要时恢复整个镜头副本后重新核对。");
        }

        private void SmokeFirstProject()
        {
            foreach (bool focus in new[] { false, true })
            using (var window = new Editor(startupFile: true))
            {
                try
                {
                    Directory.CreateDirectory(window.projectState);
                    string path = Path.Combine(window.projectState, "startup.ats.json");
                    var sheet = Sheet.New("启动主题检查");
                    Storage.SaveProject(path, sheet, null);
                    window.preferenceTheme = 0;
                    WriteLocal(window.FocusRecord(path), new FocusPosition { Project = sheet.ProjectId, Enabled = focus });
                    window.PrepareFirstProject(() => window.OpenProject(path));
                    if (window.Visible || window.projectPath != path || window.dark != focus ||
                        AquaTheme.For(window).IsDark != focus || window.focusMode != focus)
                        throw new InvalidOperationException("The first visible project frame was not prepared with its restored theme.");
                }
                finally
                {
                    if (Directory.Exists(window.projectState)) Directory.Delete(window.projectState, true);
                }
            }
            Console.WriteLine("Cold project startup prepared light and restored Focus Dark before first visibility.");
        }

        private void SmokeFocusResume()
        {
            string folder = Path.Combine(projectState, "focus-qa");
            Directory.CreateDirectory(folder);
            string path = Path.Combine(folder, "B221.ats.json");
            var prior = Current;
            var priorPath = projectPath;
            var priorRevision = projectRevision;
            bool priorList = inDrawingView, priorSummary = summaryToggle.Checked;
            var priorCell = grid.CurrentCellAddress;
            var saved = Sheet.New("专注恢复测试", 144, 24, 2);
            for (int i = 0; i < 70; i++) saved.Layers[1].Set(i, true, Symbols.Number(200 + i));
            string id = saved.Layers[1].DrawingAtFrame(21).Id;
            var revision = Storage.SaveProject(path, saved, null);
            try
            {
                LoadSheet(saved, path, "", revision);
                SetFocus(true);
                focusDrawingId = id;
                focusViewChanged = true;
                ShowRecent();
                OpenProject(path);
                if (!focusMode || !inDrawingView || CurrentEntry()?.Id != id || Current.Native != null ||
                    !completeSaveState.Contains("SXF 未关联"))
                    throw new InvalidOperationException("Unlinked project did not reopen as a focused B221 drawing list.");
                focusButton.PerformClick();
                OpenProject(path);
                if (focusMode) throw new InvalidOperationException("Explicitly exiting Focus was not remembered.");
                Console.WriteLine("Unlinked JSON and B221 focus resume passed.");
            }
            finally
            {
                LoadSheet(prior, priorPath, "", priorRevision);
                ShowPage(priorList, priorSummary);
                if (priorCell.X >= 0 && priorCell.Y >= 0)
                    GoToCell(priorCell.X, priorCell.Y);
                var recent = RecentRecords().FirstOrDefault(item => item.Path == path);
                if (recent != null) DeleteRecent(recent);
            }
        }

        private void SmokeRecentMotion(RecentViewport viewport)
        {
            var shell = recentSearch.Shell;
            int right = shell.Face.Right, collapsed = shell.Face.Width, layoutCount = 0;
            LayoutEventHandler layout = (_, __) => layoutCount++;
            Action<int> next = milliseconds => {
                var timer = System.Diagnostics.Stopwatch.StartNew();
                while (timer.ElapsedMilliseconds < milliseconds)
                {
                    Application.DoEvents();
                    System.Threading.Thread.Sleep(2);
                }
            };
            viewport.Layout += layout;
            exerciseRecentMotion = true;
            try
            {
                openRecentSearch();
                next(70);
                int partial = shell.Face.Width;
                if (partial <= collapsed || shell.Face.Right != right || !recentSearch.Focused)
                    throw new InvalidOperationException("The shell did not grow from the anchored end with input available.");
                closeRecentSearch();
                if (shell.Face.Width != partial)
                    throw new InvalidOperationException("Reversing search caused a width jump.");
                next(30);
                int shrinking = shell.Face.Width;
                openRecentSearch();
                if (shell.Face.Width != shrinking || shell.Face.Right != right)
                    throw new InvalidOperationException("Reopening search caused a jump.");
                next(240);
                if (shell.Face.Width <= partial || !recentSearch.Focused || layoutCount != 0)
                    throw new InvalidOperationException("Completing the morph relaid out the Recent page or lost input.");
                closeRecentSearch();
                next(240);
                if (shell.Face.Width != collapsed || recentSearch.Visible)
                    throw new InvalidOperationException("The search shell failed to return to its original circle.");
            }
            finally
            {
                exerciseRecentMotion = false;
                viewport.Layout -= layout;
            }
        }

        private static void CheckSearchWhileScrolling(RecentViewport browse, SearchCapsule shell)
        {
            var bounds = shell.Bounds;
            var face = shell.Face;
            int frames = shell.AlphaFrames, start = browse.Offset;
            foreach (int offset in new[] { 12, 180, 390, 600, 580, 510, start })
            {
                browse.ScrollTo(offset);
                Application.DoEvents();
                if (shell.Bounds != bounds || shell.Face != face || shell.AlphaFrames != frames)
                    throw new InvalidOperationException("Scrolling moved or regenerated the search layer.");
            }
        }

        private void SmokeRecentSearch(string imageFile)
        {
            string folder = Path.Combine(projectState, "search-qa");
            Directory.CreateDirectory(folder);
            string thumbnails = Path.Combine(projectState, "thumbs");
            Directory.CreateDirectory(thumbnails);
            using (var thumbnail = BuildThumbnail(Current))
                thumbnail.Save(Path.Combine(thumbnails, "search-qa.png"), System.Drawing.Imaging.ImageFormat.Png);
            for (int i = 0; i < 36; i++)
            {
                string directory = Path.Combine(folder, "第05集", "回传", "陈_C047");
                var file = Path.Combine(directory, i == 0 ? "陈回传.ats.json" : i + ".ats.json");
                WriteLocal(RecordPath(file), new RecentProject {
                    Path = file, LastKnownPath = file, Name = "C047", Work = "42 张待完成 · B", ImageKey = "search-qa",
                    Visited = new DateTime(2026, 12, 8).AddMinutes(i), Modified = new DateTime(2026, 12, 8),
                    Created = new DateTime(2026, 12, 7), Pinned = i == 35
                });
            }
            ShowRecent();
            try
            {
                Application.DoEvents();
                Func<int> cards = () => DialogControls(recentSurface).Count(control => Equals(control.Tag, "recent-card"));
                var actionBar = DialogControls(recentSurface).OfType<RecentActionBar>().Single();
                if (actionBar.Buttons.Controls.Count < 2 || actionBar.Width <= 0 || actionBar.Height <= 0)
                    throw new InvalidOperationException("Recent action buttons did not lay out.");
                Console.WriteLine("Recent action row D3D11 frame submitted: " + actionBar.UsedDirectX);
                Console.WriteLine("Recent search has a prepared Alpha frame: " + (recentSearch.Shell.AlphaFrames > 0));
                var browse = DialogControls(recentSurface).OfType<RecentViewport>().Single();
                var scroll = DialogControls(recentSurface).OfType<SheetScroll>().Single();
                if (cards() != 30 || !scroll.Visible || scroll.Last <= 0)
                    throw new InvalidOperationException("Recent should show 30 cards with Aqua overflow.");
                var oldSize = ClientSize;
                var first = browse.Controls.Cast<Control>().First(control => Equals(control.Tag, "recent-card"));
                int gap = browse.Px(10), margin = browse.Px(18) * 2 + browse.Rail;
                int narrowDpiWorkArea = Screen.FromControl(this).WorkingArea.Width;
                int targetColumns = Math.Min(5,Math.Max(3,(narrowDpiWorkArea - margin + gap - browse.Px(12)) / (first.Width + gap)));
                int breakpoint = first.Width * targetColumns + gap * (targetColumns - 1) + margin;
                int slop = browse.Px(6);
                var widths = new[] { breakpoint - 1, breakpoint, breakpoint + slop - 1, breakpoint + slop,
                    breakpoint + 1, breakpoint, breakpoint - 1, breakpoint + slop };
                var columns = new[] { -1, -1, -1, 0, 0, 0, -1, 0 };
                for (int i = 0; i < widths.Length; i++)
                {
                    ClientSize = new Size(widths[i], oldSize.Height);
                    int count = browse.Controls.Cast<Control>().Count(control => Equals(control.Tag, "recent-card") && control.Top == first.Top);
                    if (browse.AutoScroll || browse.HorizontalScroll.Visible || count != targetColumns + columns[i])
                        throw new InvalidOperationException("Recent hysteresis: requested width " + widths[i] +
                            ", actual width " + browse.Width + ", got " + count + " columns, expected " +
                            (targetColumns + columns[i]) + ".");
                }
                ClientSize = oldSize;
                scroll.Value = Math.Min(40, scroll.Last);
                int oldY = browse.Offset;
                if (oldY <= 0) throw new InvalidOperationException("Aqua scrollbar did not move the list.");
                if (!string.IsNullOrEmpty(imageFile))
                    CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "recents-search-closed.png"));
                var key = new Message();
                CheckSearchWhileScrolling(browse, recentSearch.Shell);
                SmokeRecentMotion(browse);
                ProcessCmdKey(ref key, Keys.Control | Keys.F);
                if (!recentSearch.Visible || !recentSearch.Focused)
                    throw new InvalidOperationException("Ctrl+F did not focus Recent search.");
                if (!string.IsNullOrEmpty(imageFile))
                    CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "recents-search-open.png"));
                recentSearch.Text = "不匹配测试";
                if (!DialogControls(recentSurface).OfType<Label>().Any(label => label.Visible && label.Text == "未找到匹配的项目"))
                    throw new InvalidOperationException("Recent search did not present its empty state.");
                recentSearch.Text = "陈回传";
                int reservedRail = browse.Rail;
                if (cards() != 1 || scroll.Visible || reservedRail != SystemInformation.VerticalScrollBarWidth)
                    throw new InvalidOperationException("Recent search did not find a file older than the 30 displayed cards.");
                ProcessCmdKey(ref key, Keys.Escape);
                if (recentSearch.Visible || cards() != 30 || browse.Offset != oldY)
                    throw new InvalidOperationException("Esc did not restore Recent list and scroll position.");
                int appearance = preferenceTheme;
                try
                {
                    preferenceTheme = 1;
                    ApplyTheme();
                    ProcessCmdKey(ref key, Keys.Control | Keys.F);
                    recentSearch.Text = "C047";
                    if (!string.IsNullOrEmpty(imageFile))
                        CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "recents-search-dark.png"));
                    var shell = recentSearch.Shell;
                    CheckSearchWhileScrolling(browse, shell);
                    if (shell.ClearArea.IsEmpty)
                        throw new InvalidOperationException("The typed search should expose a clear target.");
                    shell.ActivateAt(shell.ClearArea.Location);
                    if (!recentSearch.Focused || recentSearch.TextLength != 0 || cards() != 30)
                        throw new InvalidOperationException("Clearing Recent search did not retain focus or restore the full list.");
                    var blank = Message.Create(browse.Handle, 0x0201, new IntPtr(1), IntPtr.Zero);
                    Application.FilterMessage(ref blank);
                    if (recentSearch.Visible || browse.Offset != oldY)
                        throw new InvalidOperationException("Clicking empty space did not close Recent search.");
                }
                finally
                {
                    preferenceTheme = appearance;
                    ApplyTheme();
                }
                Console.WriteLine("Recent card width, Aqua search, empty state, clear and scroll restore passed.");
            }
            finally
            {
                DismissRecent();
                foreach (var entry in RecentRecords().Where(e => e.Path.StartsWith(folder + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))) DeleteRecent(entry);
            }
        }

        private void SmokeWindowAndRecent(string imageFile)
        {
            var restore = ClientSize;
            var menu = focusButton.Owner;
            foreach (var size in new[] { new Size(880, 470), new Size(940, 620), new Size(1310, 540), new Size(1050, 800) })
            {
                ClientSize = size;
                ShowPage(false, false);
                PerformLayout();
                Application.DoEvents();
                var visible = RectangleToScreen(ClientRectangle);
                if (!visible.Contains(menu.RectangleToScreen(focusButton.Bounds)) ||
                    !visible.Contains(modeButton.RectangleToScreen(modeButton.ClientRectangle)) ||
                    !visible.Contains(frameScroll.RectangleToScreen(frameScroll.ClientRectangle)) ||
                    !visible.Contains(keysScroll.RectangleToScreen(keysScroll.ClientRectangle)) ||
                    !visible.Contains(animationScroll.RectangleToScreen(animationScroll.ClientRectangle)))
                    throw new InvalidOperationException("Window bounds clipped an essential control at " + size +
                        ": " + visible + " vs " + menu.RectangleToScreen(focusButton.Bounds) + ", " +
                        modeButton.RectangleToScreen(modeButton.ClientRectangle) + ", " +
                        frameScroll.RectangleToScreen(frameScroll.ClientRectangle) + ", " +
                        keysScroll.RectangleToScreen(keysScroll.ClientRectangle) + ", " +
                        animationScroll.RectangleToScreen(animationScroll.ClientRectangle));
            }
            ClientSize = restore;
            WindowState = FormWindowState.Maximized;
            Application.DoEvents();
            if (!RectangleToScreen(ClientRectangle).Contains(menu.RectangleToScreen(focusButton.Bounds)))
                throw new InvalidOperationException("Maximizing clipped the focus control.");
            WindowState = FormWindowState.Normal;
            ClientSize = restore;
            Application.DoEvents();
            if (PointToScreen(Point.Empty).Y - Bounds.Top > 1)
                throw new InvalidOperationException("Native non-client height remained above the custom caption.");
            SmokeFocusResume();
            SmokeRecentSearch(imageFile);
            ShowRecent();
            PerformLayout();
            var memo = DialogControls(recentSurface).OfType<TextBox>().Single(text => Equals(text.Tag, "recent-memo-text"));
            var bounds = memo.Bounds;
            memo.Focus();
            memo.Text = "今天检查第 14 镜头。\r\n复核曝光。";
            memo.ContextMenuStrip.Show(memo, new Point(10, 10));
            Application.DoEvents();
            if (!memo.ContextMenuStrip.Visible || memo.ContextMenuStrip.Items.Count != 8 || memo.Bounds != bounds)
                throw new InvalidOperationException("The new inline memo changed size or did not use the standard editing menu.");
            CheckGlassPopup(memo.ContextMenuStrip);
            CaptureGlass(string.IsNullOrEmpty(imageFile) ? null : Path.GetDirectoryName(imageFile),
                "recent-memo-context", memo.ContextMenuStrip);
            memo.ContextMenuStrip.Close();
            memo.Focus();
            var blankClick = Message.Create(recentSurface.Handle, 0x0201, new IntPtr(1), new IntPtr((2 << 16) | 2));
            Application.FilterMessage(ref blankClick);
            Application.DoEvents();
            if (memo.Focused || smokeMemo != memo.Text)
                throw new InvalidOperationException("A blank Recent click did not end and save memo editing.");
            if (!memo.Focus()) throw new InvalidOperationException("The inline memo did not reopen editing.");
            ShowRecent();
            var rebuiltMemo = DialogControls(recentSurface).OfType<TextBox>().Single(text => Equals(text.Tag, "recent-memo-text"));
            if (!rebuiltMemo.Lines.SequenceEqual(new[] { "今天检查第 14 镜头。", "复核曝光。" }))
                throw new InvalidOperationException("Recent lost the saved multiline memo.");
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "recent-memo.png"));
            DismissRecent();
            if (!string.IsNullOrEmpty(imageFile))
            {
                BeginInvoke(new Action(() => {
                    var glass = Application.OpenForms.Cast<Form>().FirstOrDefault(window => window.Text == "菜单材质");
                    if (glass == null) return;
                    try
                    {
                        using (var frame = new Bitmap(glass.ClientSize.Width, glass.ClientSize.Height))
                        using (var graphics = Graphics.FromImage(frame))
                        {
                            graphics.Clear(glass.BackColor);
                            PaintEditorChildren(glass, graphics, Point.Empty);
                            frame.Save(Path.Combine(Path.GetDirectoryName(imageFile), "menu-material.png"));
                        }
                    }
                    finally { glass.Close(); }
                }));
                ShowMenuMaterial();
            }
            Console.WriteLine("Window bounds and Recent memo passed.");
        }

        private void SmokeFocusIdentity(string imageFile)
        {
            var sheet = Sheet.New("有分工的摄影表");
            var first = new Person { Id = "first", Name = "第一人", Color = "#315A81" };
            var second = new Person { Id = "second", Name = "第二人", Color = "#517738" };
            sheet.People.AddRange(new[] { first, second });
            sheet.Layers[0].Set(0, true, "1");
            var drawing = sheet.Layers[0].DrawingAtFrame(0);
            drawing.Assignee = second.Id;
            LoadSheet(sheet, null, "");
            ShowPage(true, false);
            SetViewMode(true);
            bool ready = false;
            BeginInvoke(new Action(() =>
            {
                var dialog = Application.OpenForms.Cast<Form>().Single(window => window.Text == "选择本人");
                var choices = dialog.Controls.OfType<ComboBox>().Single();
                ready = choices.DataSource == null && choices.Items.Count == 2 &&
                    choices.SelectedIndex == 0 && (string)choices.SelectedItem == first.Name;
                choices.SelectedIndex = 1;
                dialog.DialogResult = ready ? DialogResult.OK : DialogResult.Cancel;
                dialog.Close();
            }));
            focusButton.PerformClick();
            if (!ready || !focusMode || !focusButton.Checked || !viewOnly || modeButton.primary || SelfId(sheet) != second.Id ||
                !focusWork.Contains(drawing.Id) || CurrentEntry()?.Id != drawing.Id)
                throw new InvalidOperationException("Focus did not select the local identity and locate the assigned drawing in View mode.");
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "focus-assigned.png"));
            focusButton.PerformClick();
            smokeSelfId = null;
            SetViewMode(false);
            Console.WriteLine("Focus identity chooser passed in Drawing List and View mode.");
        }

        private void SmokeRecentEyes(string imageFile)
        {
            ShowRecent();
            try
            {
                var eyes = DialogControls(recentSurface).OfType<RecentEyes>().Single();
                var center = new Point(eyes.Width / 2, eyes.Height / 2);
                var paths = new[] {
                    new[] { new Point(-160,0), new Point(160,0), new Point(-160,0) },
                    new[] { new Point(-23,0), Point.Empty, new Point(23,0) },
                    new[] { new Point(0,-130), Point.Empty, new Point(0,130) },
                    new[] { new Point(-23,-120), new Point(-23,120) },
                    new[] { new Point(23,-120), new Point(23,120) },
                    new[] { new Point(-100,-100), new Point(100,100) },
                    new[] { new Point(100,-100), new Point(-100,100) },
                    Enumerable.Range(0, 13).Select(i => new Point(
                        (int)(20 * Math.Cos(i * Math.PI / 6)), (int)(20 * Math.Sin(i * Math.PI / 6)))).ToArray(),
                    new[] { new Point(-28,0), new Point(-16,3), new Point(-28,0) },
                    new[] { Point.Empty, new Point(45,10), new Point(180,70), new Point(550,160) },
                    new[] { new Point(-170,-15), new Point(175,15) },
                    new[] { new Point(-45,45), new Point(25,-10), Point.Empty, Point.Empty },
                    new[] { Point.Empty, Point.Empty, Point.Empty }
                };
                var photoDir = string.IsNullOrEmpty(imageFile) ? null : Path.Combine(Path.GetDirectoryName(imageFile), "eyes-frames");
                if (photoDir != null) Directory.CreateDirectory(photoDir);
                int frame = 0, pathIndex = 0;
                foreach (var route in paths)
                {
                    long now = pathIndex == 11 ? 280 : 650;
                    for (int part = 1; part < route.Length; part++)
                    for (int step = 0; step <= 10; step++)
                    {
                        var a = route[part - 1]; var b = route[part];
                        Point cursor = new Point(center.X + a.X + (b.X - a.X) * step / 10,
                            center.Y + a.Y + (b.Y - a.Y) * step / 10);
                        now += 25;
                        eyes.UpdateTracking(cursor, now);
                        if (Math.Abs(eyes.LeftPupil.Y - eyes.RightPupil.Y) > .001f)
                            throw new InvalidOperationException("The pupils separated vertically.");
                        if (photoDir == null || pathIndex == 7 && step % 3 != 0) continue;
                        using (var full = new Bitmap(eyes.Width, eyes.Height))
                        using (var shot = new Bitmap(222, 126))
                        using (var view = Graphics.FromImage(shot))
                        {
                            eyes.DrawToBitmap(full, new Rectangle(Point.Empty, full.Size));
                            view.Clear(recentSurface.BackColor);
                            view.DrawImageUnscaled(full, 111 - center.X, 63 - center.Y);
                            int sx = 111 + cursor.X - center.X, sy = 63 + cursor.Y - center.Y;
                            using (var pen = new Pen(Color.FromArgb(55, 119, 164), 2f))
                            {
                                view.DrawLine(pen, sx - 4, sy, sx + 4, sy);
                                view.DrawLine(pen, sx, sy - 4, sx, sy + 4);
                            }
                            shot.Save(Path.Combine(photoDir, (frame++).ToString("D4") + ".png"));
                        }
                    }
                    pathIndex++;
                }
                float beforeLeft = float.NegativeInfinity, beforeRight = float.NegativeInfinity;
                for (int x = -200; x <= 200; x++)
                {
                    RecentEyes.PupilOffsets(new PointF(x, 0), 1, out PointF left, out PointF right);
                    if (left.X < beforeLeft || right.X < beforeRight)
                        throw new InvalidOperationException("A pupil reversed during horizontal tracking.");
                    beforeLeft = left.X;
                    beforeRight = right.X;
                }
                RecentEyes.PupilOffsets(PointF.Empty, 1, out PointF centerLeft, out PointF centerRight);
                RecentEyes.PupilOffsets(new PointF(0, -60), 1, out PointF raised, out PointF otherRaised);
                if (centerLeft.X < 7 || centerRight.X != -centerLeft.X || raised.X >= centerLeft.X ||
                    otherRaised.Y != raised.Y || RecentEyes.BlinkHeight(350) > 12)
                    throw new InvalidOperationException("The S=55 curvature or blink was lost.");
                Console.WriteLine("Recent linked pupil trajectories passed, including shared vertical motion and blink.");
            }
            finally { DismissRecent(); }
        }

        private void SmokeLegacyOpen(string folder)
        {
            const string id = "旧工程测试人员";
            var legacy = Sheet.New("旧摄影表");
            legacy.Note = "测试备注";
            legacy.People.Add(new Person { Id = id, Name = "张三", Color = "#123456" });
            legacy.Layers[0].Set(0, false, "1.5");
            legacy.Layers[0].Set(0, true, "1");
            var drawing = legacy.Layers[0].DrawingAtFrame(0);
            drawing.Assignee = id;
            drawing.Complete = true;
            string payload = System.Text.Encoding.UTF8.GetString(Storage.Encode(legacy))
                .Replace("\"Author\":null,", "").Replace("\"NativeRelativePath\":null,", "")
                .Replace("\"ProjectId\":\"" + legacy.ProjectId + "\",", "");
            string path = Path.Combine(folder, "旧工程.ats.json");
            byte[] input = System.Text.Encoding.UTF8.GetBytes(payload);
            Storage.Save(path, input);

            // Exercise the real Recent writer even in smoke mode, with a private profile.
            string record = RecordPath(path);
            Directory.CreateDirectory(Path.GetDirectoryName(record));
            File.WriteAllText(record, "{");
            ShowRecent();
            OpenSheetFile(path);
            var reopened = Current.Layers[0].DrawingAtFrame(0);
            var cached = RecentRecords().Single(item => item.Path == path);
            string subfolder = Path.Combine(folder, "移动后");
            Directory.CreateDirectory(subfolder);
            string relocated = Path.Combine(subfolder, Path.GetFileName(path));
            File.Move(path, relocated);
            try
            {
                if (ResolveRecentPath(cached) != relocated)
                    throw new InvalidOperationException("Recent did not resolve a moved project to its current directory.");
            }
            finally { File.Move(relocated, path); }

            if (recentSurface != null || projectPath != path || Current.ProjectId == legacy.ProjectId ||
                Current.Layers[0].Cell(0, false) != "1.5" || reopened.Assignee != id || !reopened.Complete ||
                Current.Note != legacy.Note || cached.ProjectId != Current.ProjectId ||
                !File.ReadAllBytes(path).SequenceEqual(input))
                throw new InvalidOperationException("Opening legacy JSON did not retain data or save the Recent record.");

            var recovery = new RecoveryProject { Sheet = Current, Path = path, Revision = projectRevision, ProcessId = 1 };
            WriteLocal(RecoveryPath, recovery);
            var recovered = ReadRecords<RecoveryProject>("recovery").Single();
            if (recovered.Path != path || recovered.Sheet.Layers[0].DrawingAtFrame(0).Assignee != id)
                throw new InvalidOperationException("The local recovery contract lost project data.");
        }

        private void SmokeStandaloneSxf(string source, string imageFile)
        {
            string folder = Path.Combine(Path.GetTempPath(), "ATS smoke " + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(folder);
            try
            {
                string copy = Path.Combine(folder, "摄影表副本.sxf");
                File.Copy(source, copy);
                var before = NativeBridge.ReadSxf(copy);
                SmokeLegacyOpen(folder);
                ShowRecent();
                OpenSheetFile(copy);
                if (recentSurface != null || projectPath != Path.ChangeExtension(copy, ".ats.json") || Current.Native?.Target != copy ||
                    !File.ReadAllBytes(copy).SequenceEqual(File.ReadAllBytes(source)))
                    throw new InvalidOperationException("Directly opening SXF without a sidecar changed the source file or did not show the sheet.");

                var sheet = NativeBridge.Import(before);
                Storage.Validate(sheet);
                sheet.Fps = before.Fps == 25 ? 24 : 25;
                string backup;
                var after = NativeBridge.Write(sheet, out backup);
                if (after.Fps != sheet.Fps || !File.ReadAllBytes(backup).SequenceEqual(File.ReadAllBytes(source)))
                    throw new InvalidOperationException("Standalone SXF write or backup differs from the fixture.");
                File.Copy(backup, copy, true);
                if (NativeBridge.ReadSxf(copy).SourceFileHash != before.SourceFileHash)
                    throw new InvalidOperationException("Standalone SXF restore differs from the fixture.");
                Directory.CreateDirectory(Path.Combine(folder, "Key Animation"));
                Directory.CreateDirectory(Path.Combine(folder, "Inbetween"));
                var added = new Layer { Name = "AGo", PendingNativeInsert = true, CreateNativeFolders = true };
                added.Set(0, false, "2.5");
                added.Set(0, true, "1");
                sheet.Native = before;
                sheet.Fps = before.Fps;
                sheet.Layers.Insert(1, added);
                var inserted = NativeBridge.Import(NativeBridge.Write(sheet, out backup));
                if (!inserted.Layers.Select(layer => layer.Name).SequenceEqual(sheet.Layers.Select(layer => layer.Name)) ||
                    inserted.Layers[1].Cell(0, false) != "2.5" || inserted.Layers[1].Cell(0, true) != "1" ||
                    !Directory.Exists(Path.Combine(folder, "Key Animation", "AGo")) ||
                    !Directory.Exists(Path.Combine(folder, "Inbetween", "AGo")) ||
                    !File.ReadAllBytes(backup).SequenceEqual(File.ReadAllBytes(source)))
                    throw new InvalidOperationException("Native insertion, folder binding or backup differs from the fixture.");
                File.Copy(backup, copy, true);
                if (NativeBridge.ReadSxf(copy).SourceFileHash != before.SourceFileHash)
                    throw new InvalidOperationException("Insertion backup restore failed.");
                var saved = NativeBridge.Import(before);
                saved.Note = "测试备注";
                string sidecar = Path.ChangeExtension(copy, ".ats.json");
                byte[] sidecarBytes = Storage.Encode(saved);
                Storage.Save(sidecar, sidecarBytes);
                ShowRecent();
                OpenSheetFile(copy);
                if (recentSurface != null || Current.Note != saved.Note || projectPath != sidecar ||
                    !RecentRecords().Any(item => item.Path == sidecar) || NativeBridge.MatchesSavedProject(before, after))
                    throw new InvalidOperationException("Matching sidecar failed to load or accepted a changed SXF.");

                string recent = Path.Combine(projectState, "recent");
                string savedRecent = recent + "-saved";
                Directory.Move(recent, savedRecent);
                File.WriteAllText(recent, "A file prevents creating the Recent directory.");
                try
                {
                    ShowRecent();
                    OpenSheetFile(Path.Combine(folder, "旧工程.ats.json"));
                    if (recentSurface != null || Current.Name != "旧摄影表")
                        throw new InvalidOperationException("Unavailable Recent storage interrupted legacy opening.");
                    ShowRecent();
                    OpenSheetFile(copy);
                    if (recentSurface != null || Current.Note != saved.Note || projectPath != sidecar ||
                        !File.ReadAllBytes(sidecar).SequenceEqual(sidecarBytes) ||
                        !File.ReadAllBytes(copy).SequenceEqual(File.ReadAllBytes(source)))
                        throw new InvalidOperationException("Unavailable Recent storage interrupted SXF opening or modified a source file.");
                }
                finally
                {
                    File.Delete(recent);
                    Directory.Move(savedRecent, recent);
                }
                Console.WriteLine("Legacy JSON, SXF with and without sidecar, Recent failure isolation, and recovery contracts passed.");
                if (Path.GetFileName(source).Equals("bll_c016.sxf", StringComparison.OrdinalIgnoreCase))
                {
                    var production = NativeBridge.Import(NativeBridge.ReadSxf(source));
                    string a = NativeBridge.ResolveDrawingFile(production, production.Layers[0], true, "1");
                    string b = NativeBridge.ResolveDrawingFile(production, production.Layers[1], true, "1");
                    string key = NativeBridge.ResolveDrawingFile(production, production.Layers[0], false, "1");
                    if (Path.GetFileName(a) != "A0001.dga" || Path.GetFileName(b) != "B0001.dga" ||
                        Path.GetFileName(key) != "A1.jpg")
                        throw new InvalidOperationException("Drawing lookup did not use the layer registration.");
                    Console.WriteLine("Drawing lookup smoke passed: A/B animation and the registered key image.");
                    SmokeRecentMoves(source, folder);
                    string secondKey = NativeBridge.ResolveDrawingFile(production, production.Layers[0], false, "2");
                    SmokeLightReferences(production, key, secondKey, a, imageFile);
                }
                Console.WriteLine("Standalone SXF smoke passed: read, write and restore with the embedded helper.");
                Console.WriteLine("Native layer insertion smoke passed: order, exposures, folders and backup.");
                Console.WriteLine("Matching sidecar smoke passed: note restored, changed SXF rejected.");
            }
            finally { Directory.Delete(folder, true); }
        }

        private void CaptureEditor(string filename, Rectangle? crop = null)
        {
            PerformLayout();
            Application.DoEvents();
            using (var image = new Bitmap(ClientSize.Width, ClientSize.Height))
            using (var graphics = Graphics.FromImage(image))
            {
                graphics.Clear(Color.Black);
                PaintEditorChildren(this, graphics, Point.Empty);
                if (crop.HasValue)
                    using (var detail = image.Clone(Rectangle.Intersect(ClientRectangle, crop.Value), image.PixelFormat))
                        detail.Save(filename, System.Drawing.Imaging.ImageFormat.Png);
                else image.Save(filename, System.Drawing.Imaging.ImageFormat.Png);
            }
        }

        internal static void PaintEditorChildren(Control container, Graphics target, Point position, bool clipped = false)
        {
            foreach (Control control in container.Controls.Cast<Control>().Reverse())
            {
                if (!control.Visible || control.Width <= 0 || control.Height <= 0) continue;
                var point = Point.Add(position, new Size(control.Location));
                if (!target.VisibleClipBounds.IntersectsWith(new Rectangle(point, control.Size))) continue;
                if (control is Panel && !Equals(control.Tag, "recent-search-field"))
                {
                    if (Equals(control.Tag,"metal") || Equals(control.Tag,"metal-part") || Equals(control.Tag,"caption"))
                    {
                        var state = target.Save();
                        target.TranslateTransform(point.X,point.Y);
                        PaintMetal(control,new PaintEventArgs(target,control.ClientRectangle));
                        target.Restore(state);
                    }
                    else using (var fill = new SolidBrush(control.BackColor))
                        target.FillRectangle(fill, new Rectangle(point, control.Size));
                    PaintEditorChildren(control, target, point, clipped);
                }
                else if (clipped && control is TimelineGrid timeline)
                    timeline.PaintBackdrop(target, point);
                else if (control is SearchCapsule searchCapsule)
                    searchCapsule.PaintSnapshot(target, point);
                else if (control is MetalLabel label)
                {
                    label.PaintText(target, new Rectangle(point, label.Size));
                }
                else
                {
                    using (var bitmap = new Bitmap(control.Width, control.Height))
                    {
                        control.DrawToBitmap(bitmap, new Rectangle(Point.Empty, control.Size));
                        target.DrawImageUnscaled(bitmap, point);
                    }
                }
            }
        }

        private void CheckSidebarAlignment()
        {
            int toggleTop = sidebarToggle.Owner.PointToScreen(sidebarToggle.Bounds.Location).Y;
            int pencilTop = pencil.PointToScreen(Point.Empty).Y;
            if (sidebarToggle.Height != pencil.Height || Math.Abs(toggleTop - pencilTop) > 1)
                throw new InvalidOperationException("Sidebar toggle and pencil differ: " +
                    toggleTop + "/" + sidebarToggle.Height + " vs " + pencilTop + "/" + pencil.Height);
        }

        private void SmokeTest(string imageFile)
        {
            SmokeAppIcon();
            SmokeRecentEyes(imageFile);
            grid.CurrentCell = grid[0, 0];
            grid.ClearSelection();
            grid[0, 0].Selected = true;
            PasteText("1\r\n○\r\n2\r\n○\r\n1\r\n○\r\n2\r\n○\r\n1");
            ConvertAll();
            if (Current.Layers[0].Cell(5, true) != "2" || Current.Layers[0].ActiveDrawings().Count() != 4)
                throw new InvalidOperationException("转记与虚拟表格未连接。");
            grid.CurrentCell = grid[1, 1];
            grid.ClearSelection();
            grid[1, 1].Selected = true;
            MarkComplete(true);
            if (!Current.Layers[0].DrawingAtFrame(5).Complete)
                throw new InvalidOperationException("画张完成状态未传播。");
            ChangeHistory(false);
            if (Current.Layers[0].DrawingAtFrame(5).Complete)
                throw new InvalidOperationException("完成状态撤销失败。");
            ChangeHistory(true);
            if (!Current.Layers[0].DrawingAtFrame(5).Complete)
                throw new InvalidOperationException("完成状态重做失败。");
            grid.ClearSelection();
            grid.Columns[1].Selected = true;
            if (Selected().Count() != Current.Frames)
                throw new InvalidOperationException("整列选择失败。");
            SelectRectangle(new Point(1, 5), new Point(0, 3));
            if (Selected().Count() != 6)
                throw new InvalidOperationException("矩形选择失败。");
            string temp = Path.Combine(Path.GetTempPath(), Guid.NewGuid() + ".ats.json");
            try
            {
                Storage.Save(temp, Storage.Encode(Current));
                Storage.Save(temp, Storage.Encode(Current));
                if (!Storage.Load(temp).Layers[0].DrawingAtFrame(5).Complete)
                    throw new InvalidOperationException("保存或覆盖后的回读失败。");
            }
            finally { if (File.Exists(temp)) File.Delete(temp); }
            Commit(next => {
                next.Layers.Add(new Layer { Name = "B" });
                next.Layers.Add(new Layer { Name = "C" });
            }, "", true);
            string[] headings = { "原画\nA", "原画\nB", "原画\nC", "动画\nA", "动画\nB", "动画\nC" };
            if (!grid.Columns.Cast<DataGridViewColumn>().Select(c => c.HeaderText).SequenceEqual(headings))
                throw new InvalidOperationException("原画和动画栏顺序错误。");
            grid.CurrentCell = grid[0, 10];
            grid.ClearSelection();
            grid[0, 10].Selected = true;
            PasteText("3\t7\t9", true);
            if (grid[1, 10].Value as string != "7" || grid[2, 10].Value as string != "9" ||
                Current.Layers[0].Cell(10, true) != "")
                throw new InvalidOperationException("多层粘贴串到了动画栏。");
            Commit(next => {
                next.Layers[1].Set(30, false, "1");
                next.Layers[2].Set(16, false, "2.5");
                next.Layers[2].Set(16, true, "5");
                next.Layers[2].Set(20, true, "×");
                next.Layers[2].Set(40, true, "5");
                next.Layers[2].Set(44, true, "×");
                next.People.Add(new Person { Name = "陈", Color = "#4080A0" });
            }, "");
            keyBeatChoice.SelectedIndex = 2;
            grid.CurrentCell = grid[1, 30];
            if (keyStart.Value != 33 || !ApplyQuickFill((plan, conflicts) => false) ||
                grid.CurrentCell.RowIndex != 38 || Current.Layers[1].Cell(36, false) != "○")
                throw new InvalidOperationException("快捷中割起点、拍数或焦点错误。");
            ChangeHistory(false);
            if (Current.Layers[1].Cell(36, false) != "") throw new InvalidOperationException("快捷填充无法撤销。");
            helpKeys.Checked = true;
            incrementChoice.SelectedIndex = 1;
            fillCount.Value = 3;
            grid.CurrentCell = grid[1, 30];
            fillCount.Focus();
            var keyMessage = new Message();
            ProcessCmdKey(ref keyMessage, Keys.Enter);
            if (grid.CurrentCell.RowIndex != 38 || Current.Layers[1].Cell(38, false) != "3" ||
                !fillCount.ContainsFocus)
                throw new InvalidOperationException("连续续填未保存原画、锚点或键盘焦点。");
            fillCount.Value = 0;
            ProcessCmdKey(ref keyMessage, Keys.Enter);
            if (grid.CurrentCell.RowIndex != 40 || Current.Layers[1].Cell(40, false) != "5")
                throw new InvalidOperationException("连续续填无法使用零张中割及自定义增量。");
            ChangeHistory(false);
            ChangeHistory(false);
            helpKeys.Checked = false;
            fillCount.Value = 3;
            grid.CurrentCell = grid[4, 62];
            fillFirst.Value = 1;
            fillLast.Value = 6;
            fillLoops.Value = 3;
            if (!ApplyQuickFill((plan, conflicts) => false) || fillStart.Value != 99)
                throw new InvalidOperationException("动画循环填充未延续起始帧。");
            ChangeHistory(false);
            grid.CurrentCell = grid[5, 41];
            LocateDrawing(true);
            if (!inDrawingView || drawingGrid.CurrentCell.ColumnIndex != 2 ||
                drawingGrid.CurrentCell.RowIndex != 0 || locationIndex != 1)
                throw new InvalidOperationException("摄影表到画张清单定位错误。");
            if (CurrentEntry().Role != DrawingRole.Key || !CurrentEntry().Starts.SequenceEqual(new[] { 16, 40 }))
                throw new InvalidOperationException("画张来源或曝光区段错误。");
            SelectRectangle(drawingGrid, new Point(0, 0), new Point(2, 0));
            if (SelectedDrawings().Count != 2) throw new InvalidOperationException("画张清单框选错误。");
            string assignee = Current.People[0].Id;
            UpdateDrawings(d => d.Assignee = assignee, "已分配");
            MarkComplete(true);
            if (!Current.Layers[2].DrawingAtFrame(16).Complete ||
                Current.Layers[2].DrawingAtFrame(40).Assignee != assignee)
                throw new InvalidOperationException("制作状态没有在两个视图中共享。");
            drawingGrid.ContextMenuStrip.Items[0].PerformClick();
            if (inDrawingView || grid.CurrentCell.RowIndex != 40 || grid.CurrentCell.ColumnIndex != 5)
                throw new InvalidOperationException("画张清单到摄影表定位错误。");

            ChangeUse(-1);
            if (grid.CurrentCell.RowIndex != 16 || grid.CurrentCell.ColumnIndex != 5)
                throw new InvalidOperationException("律表中的浮动导航未定位曝光首帧。");
            ChangeUse(1);
            if (grid.CurrentCell.RowIndex != 40)
                throw new InvalidOperationException("律表中的浮动导航无法切换下一段。");

            var beforeRate = Storage.Encode(Current);
            SetFrameRate(25);
            if (Current.Fps != 25 || durationFrames.Value != Current.Frames % 25 ||
                !totals.Text.Contains("25 fps")) throw new InvalidOperationException("帧率显示未更新。");
            var restoredRate = Current.Copy();
            restoredRate.Fps = 24;
            if (!Storage.Encode(restoredRate).SequenceEqual(beforeRate)) throw new InvalidOperationException("修改帧率改变了摄影表数据。");
            ChangeHistory(false);
            if (!Storage.Encode(Current).SequenceEqual(beforeRate)) throw new InvalidOperationException("帧率撤销错误。");

            Commit(next => {
                for(int i = 3; i < 27; i++) next.Layers.Add(new Layer { Name = i < 26 ? ((char)('A'+i)).ToString() : "AA" });
                Editing.Resize(next, 360);
                for (int row = 0; row < 45; row++)
                    next.Layers[10].Set(row, true, Symbols.Number(row + 1));
            }, "", true);
            keysScroll.Value = 7;
            if (animationScroll.Value != 0 || grid.Columns[0].Visible || !grid.Columns[7].Visible)
                throw new InvalidOperationException("原画独立横向滚动失败。");
            GoToCell(Current.Layers.Count, 299);
            grid.FirstDisplayedScrollingRowIndex = 299;
            if (keysScroll.Value != 7 || grid.GetCellDisplayRectangle(7,299,false).Top !=
                grid.GetCellDisplayRectangle(Current.Layers.Count,299,false).Top)
                throw new InvalidOperationException("跨栏帧位未对齐。");
            animationScroll.ExerciseDrag();
            if (keysScroll.Value != 7) throw new InvalidOperationException("拖动动画横条改变了原画视口。");
            frameScroll.ExerciseDrag();
            if (grid.FirstDisplayedScrollingRowIndex != frameScroll.Last)
                throw new InvalidOperationException("拖动纵条未同步帧号。");
            grid.FirstDisplayedScrollingRowIndex = 299;
            animationScroll.Value = 3;
            if(keysScroll.Value != 7) throw new InvalidOperationException("动画横向滚动干扰原画。");
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile),"independent-layers.png"));
            var beforeScrollSize = Size;
            Height = MinimumSize.Height;
            Width = MinimumSize.Width;
            PerformLayout();
            ShowPage(true,false);
            drawingPage.ExerciseScroll(true,true);
            drawingGrid.CurrentCell = drawingGrid[18, 6];
            drawingGrid.CurrentCell.Selected = true;
            var scrollButton = navigationBar.Controls.OfType<ToolStrip>().Single().Items[0];
            int listOffset = drawingGrid.HorizontalScrollingOffset;
            Point listCell = drawingGrid.CurrentCellAddress;
            scrollButton.PerformClick();
            Application.DoEvents();
            if (drawingGrid.CurrentCellAddress != listCell || drawingGrid.HorizontalScrollingOffset != listOffset)
                throw new InvalidOperationException("Closing the sidebar changed the drawing-list position.");
            scrollButton.PerformClick();
            Application.DoEvents();
            if (drawingGrid.CurrentCellAddress != listCell)
                throw new InvalidOperationException("Reopening the sidebar lost the drawing-list selection.");
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile),"drawing-scrollbars.png"));
            ShowPage(true,true);
            summaryPage.ExerciseScroll(true,true);
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile),"statistics-scrollbars.png"));
            ShowPage(false,false);
            Size = beforeScrollSize;
            ChangeHistory(false);
            ShowPage(true,true);
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile),"statistics.png"));
            if(!drawingSummary.Visible || drawingGrid.Visible) throw new InvalidOperationException("统计页面错误。");
            var layerBeforeResize = drawingSummary.GetCellDisplayRectangle(0, 0, true);
            Width = MinimumSize.Width;
            PerformLayout();
            int rightmost = drawingSummary.Columns.Cast<DataGridViewColumn>().Sum(column => column.MinimumWidth)
                - drawingSummary.ClientSize.Width;
            if (rightmost <= 0 || EmptyRowsBounds(drawingSummary).IsEmpty)
                throw new InvalidOperationException("统计回归测试缺少横向滚动或空白网格。");
            drawingSummary.HorizontalScrollingOffset = rightmost;
            Application.DoEvents();
            var pinnedLayer = drawingSummary.GetCellDisplayRectangle(0, 0, true);
            var lastColumn = drawingSummary.Columns[drawingSummary.ColumnCount - 1];
            var lastCell = drawingSummary.GetCellDisplayRectangle(lastColumn.Index, 0, true);
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "statistics-pinned-layer.png"));
            // WinForms implementations can clip the last pixel at the viewport border.
            if (pinnedLayer.IsEmpty || pinnedLayer.Left != layerBeforeResize.Left ||
                pinnedLayer.Width != layerBeforeResize.Width || lastCell.Width < lastColumn.Width - 1)
                throw new InvalidOperationException("Statistics edge: before=" + layerBeforeResize +
                    ", layer=" + pinnedLayer + ", last=" + lastCell + ", last width=" + lastColumn.Width +
                    ", offset=" + drawingSummary.HorizontalScrollingOffset + "/" + rightmost);
            Size = beforeScrollSize;
            var noteButton = navigationBar.Controls.OfType<ToolStrip>().Single().Items.OfType<ToolStripButton>()
                .Single(button => button.Text == "备注");
            PerformLayout();
            Point summaryOrigin = drawingSummary.PointToScreen(Point.Empty);
            noteButton.PerformClick();
            PerformLayout();
            if (summaryOrigin != drawingSummary.PointToScreen(Point.Empty))
                throw new InvalidOperationException("Expanding notes moved the statistics table.");
            shotNote.Text = string.Join("\r\n", Enumerable.Range(1, 80).Select(index => "镜头备注第 " + index + " 行"));
            shotNote.ExerciseScrollbar();
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "note-aqua-scroll.png"));
            shotNote.Text = "烟雾从第 48 帧开始。\r\n高光保留两版。";
            CommitNote();
            ShowPage(true, false);
            ShowPage(true, true);
            if (!shotNote.Visible || shotNote.Text != Current.Note || personLayers.Rows.Count != Current.People.Count + 1 ||
                FormatAssignmentRanges(new[] { "1", "2", "4", "4.5", "7" }) != "1–2、4、4.5、7")
                throw new InvalidOperationException("Shared notes or assignment ranges are incorrect.");
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "statistics-and-note.png"));
            noteButton.PerformClick();
            ShowPage(false,false);
            grid.CurrentCell = grid[0,0];
            SetLoop(true);
            SelectRectangle(new Point(0,0), new Point(0,3));
            fillLoops.Value = 2;
            var repeated = GetFill();
            if(repeated.Animation || repeated.Start != 4 || repeated.Length != 8)
                throw new InvalidOperationException("原画循环选区或重复次数错误。");
            grid.ClearSelection(); grid[0,0].Selected = true;
            SetLoop(false);
            if (!string.IsNullOrEmpty(imageFile))
            {
                grid.CurrentCell = grid[0, 0];
                grid.FirstDisplayedScrollingRowIndex = 0;
                navigation = null; locationDismissed = true; UpdateLocation();
                helpKeys.Checked = true; incrementChoice.SelectedIndex = 0;
                PerformLayout();
                string timelineFile = Path.Combine(Path.GetDirectoryName(imageFile),
                    Path.GetFileNameWithoutExtension(imageFile) + "-timing.png");
                var originalSize = Size;
                foreach (int width in new[] {MinimumSize.Width, originalSize.Width, originalSize.Width + 140})
                {
                    Width = width;
                    PerformLayout();
                    Application.DoEvents();
                    if (helpKeys.Width < helpKeys.GetPreferredSize(Size.Empty).Width ||
                        helpKeys.Right > incrementChoice.Left || keyBeatChoice.Right > helpKeys.Left)
                        throw new InvalidOperationException("快捷栏复选框与相邻控件重叠。");
                    var beforeHover = helpKeys.Bounds;
                    for (int i=0; i<4; i++)
                    {
                        helpKeys.ExerciseHover(true);
                        helpKeys.ExerciseHover(false);
                    }
                    if (beforeHover != helpKeys.Bounds)
                        throw new InvalidOperationException("悬停改变了复选框布局。");
                }
                Size = originalSize;
                helpKeys.ExerciseHover(true);
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile),"fill-hover.png"));
                helpKeys.ExerciseHover(false);
                CaptureEditor(timelineFile);
                var drop = keyBeatChoice;
                drop.Focus();
                drop.PerformClick();
                Application.DoEvents();
                drop.Popup.Items[3].Select();
                using (var bmp = new Bitmap(drop.Popup.Width, drop.Popup.Height)) {
                    drop.Popup.DrawToBitmap(bmp,new Rectangle(Point.Empty,bmp.Size));
                    bmp.Save(Path.Combine(Path.GetDirectoryName(imageFile),"beat-menu.png"));
                }
                using(var img = new Bitmap(timelineFile))
                using(var popupImage = new Bitmap(drop.Popup.Width,drop.Popup.Height))
                using(var page = Graphics.FromImage(img)) {
                    drop.Popup.DrawToBitmap(popupImage,new Rectangle(Point.Empty,popupImage.Size));
                    page.DrawImageUnscaled(popupImage,PointToClient(drop.Popup.Location));
                    img.Save(Path.Combine(Path.GetDirectoryName(imageFile),"timing-menu.png"));
                }
                drop.PerformClick();
                if (drop.Popup.Visible) throw new InvalidOperationException("第二次点击应关闭拍数菜单。");
                grid.CurrentCell = grid[5, 41];
                LocateDrawing(true);
                ShowPage(true,false);
                PerformLayout();
                var popup = drawingGrid.ContextMenuStrip;
                popup.Show(drawingGrid, new Point(140, 56));
                popup.Update();
                using (var menuImage = new Bitmap(popup.Width, popup.Height))
                {
                    popup.DrawToBitmap(menuImage, new Rectangle(Point.Empty, menuImage.Size));
                    menuImage.Save(Path.Combine(Path.GetDirectoryName(imageFile), "ats-1.6.4-menu.png"),
                        System.Drawing.Imaging.ImageFormat.Png);
                }
                popup.Close();
                CaptureEditor(imageFile);
                SwitchDrawingView(false);
                CheckSidebarAlignment();
                Scale(new SizeF(1.25f, 1.25f));
                PerformLayout();
                if (keyFillStrip.Visible == animationFillStrip.Visible)
                    throw new InvalidOperationException("125% 缩放后应仅显示当前模式。");
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "ats-1.6.4-layout-125.png"));
            }
            bool referenceOpened = false;
            BeginInvoke(new Action(() => {
                var reference = Application.OpenForms.Cast<Form>().FirstOrDefault(f => f.Text == "操作速查");
                referenceOpened = reference != null && reference.Controls.OfType<TabControl>().Single().TabPages.Count == 3;
                if (reference != null)
                {
                    if (!string.IsNullOrEmpty(imageFile))
                        using (var picture = new Bitmap(reference.Width,reference.Height))
                        {
                            reference.DrawToBitmap(picture,new Rectangle(Point.Empty,picture.Size));
                            picture.Save(Path.Combine(Path.GetDirectoryName(imageFile),"quick-reference.png"));
                        }
                    reference.Close();
                }
            }));
            ShowQuickReference();
            if (!referenceOpened) throw new InvalidOperationException("操作速查未显示三个主题。");
            ShowPage(false, false);
            frameSearchScope = true;
            ShowFind();
            searchTerm.Text = "24";
            if (grid.CurrentCellAddress.Y != 23 || searchPosition.Text != "1/1")
                throw new InvalidOperationException("Frame lookup did not locate frame 24.");
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "next-find.png"));
            CloseFind();
            SetViewMode(true);
            var beforeView = Storage.Encode(Current);
            DeleteSelection();
            PasteText("766");
            if (!grid.ReadOnly || !beforeView.SequenceEqual(Storage.Encode(Current)))
                throw new InvalidOperationException("View mode allowed a timing edit.");
            SetViewMode(false);
            SetZoom(110);
            SetZoom(100);
            history.Edit(next => {
                foreach (var drawing in next.Layers.SelectMany(layer => layer.ActiveDrawings())) drawing.Assignee = null;
            });
            RefreshData();
            if (focusButton.DisplayStyle != ToolStripItemDisplayStyle.Image || focusButton.Image == null ||
                focusButton.ToolTipText != "专注模式" || focusButton.Width <= modeButton.Width ||
                focusButton.ImageAlign != ContentAlignment.MiddleCenter || modeButton.Text != "编辑" || !modeButton.primary)
                throw new InvalidOperationException("The focus lamp or editing control has the wrong resting state: " +
                    focusButton.Width + "/" + modeButton.Width + ", " + focusButton.ToolTipText + ", " + modeButton.Text);
            Application.DoEvents();
            CheckSidebarAlignment();
            sidebarToggle.PerformClick();
            Application.DoEvents();
            CheckSidebarAlignment();
            sidebarToggle.PerformClick();
            Application.DoEvents();
            focusButton.PerformClick();
            if (!focusMode || !dark || !followDrawing || focusWork.Count == 0 || !focusButton.Checked ||
                focusButton.ToolTipText != "专注模式（已开启）")
                throw new InvalidOperationException("Focus did not enable pending-work highlighting.");
            var focusCell = grid.CurrentCellAddress;
            var focusRow = grid.FirstDisplayedScrollingRowIndex;
            var focusSelection = grid.SelectedCells.Cast<DataGridViewCell>().Select(cell => new Point(cell.ColumnIndex, cell.RowIndex)).ToArray();
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "aqua-focus.png"));
            focusButton.PerformClick();
            if (focusMode || focusButton.Checked || focusButton.ToolTipText != "专注模式")
                throw new InvalidOperationException("The focus lamp did not switch off.");
            byte[] beforeTheme = Storage.Encode(Current);
            preferenceTheme = 0;
            ApplyTheme();
            if (dark || grid.BackgroundColor != AquaTheme.Light.Paper)
                throw new InvalidOperationException("The light theme was not applied.");
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "aqua-light.png"));
            preferenceTheme = 1;
            ApplyTheme();
            if (!dark || grid.BackgroundColor != AquaTheme.Dark.Paper || navigationBar.BackColor != AquaTheme.Dark.Sidebar ||
                focusButton.Owner.BackColor != AquaTheme.Dark.Caption || grid.CurrentCellAddress != focusCell ||
                grid.FirstDisplayedScrollingRowIndex != focusRow ||
                !focusSelection.SequenceEqual(grid.SelectedCells.Cast<DataGridViewCell>().Select(cell => new Point(cell.ColumnIndex, cell.RowIndex))) ||
                !beforeTheme.SequenceEqual(Storage.Encode(Current)))
                throw new InvalidOperationException("Changing theme did not preserve the same editor view and document.");
            if (!string.IsNullOrEmpty(imageFile))
            {
                string path = Path.Combine(Path.GetDirectoryName(imageFile), "aqua-dark.png");
                CaptureEditor(path);
                int column = grid.Columns.GetFirstColumn(DataGridViewElementStates.Visible).Index;
                var bounds = grid.GetCellDisplayRectangle(column, focusRow, false);
                var origin = PointToClient(grid.PointToScreen(bounds.Location));
                using (var picture = new Bitmap(path))
                    if (picture.GetPixel(origin.X + 7, origin.Y + 5).GetBrightness() > .35f)
                        throw new InvalidOperationException("The ordinary dark timing grid rendered a light background.");
            }
            SetZoom(125);
            CheckSidebarAlignment();
            SetZoom(100);
            if (!string.IsNullOrEmpty(imageFile))
            {
                var beatChoice = looping ? animationBeatChoice : keyBeatChoice;
                ContextMenuStrip popup = beatChoice.Popup;
                popup.Show(beatChoice, new Point(0, beatChoice.Height));
                Application.DoEvents();
                if (!AquaTheme.For(popup).IsDark) throw new InvalidOperationException("The drop-down overlooked the current theme.");
                using (var picture = new Bitmap(popup.Width, popup.Height))
                {
                    popup.DrawToBitmap(picture, new Rectangle(Point.Empty, picture.Size));
                    picture.Save(Path.Combine(Path.GetDirectoryName(imageFile), "aqua-dark-menu.png"));
                }
                popup.Close();
                BeginInvoke(new Action(() =>
                {
                    var dialog = Application.OpenForms.Cast<Form>().First(form => form.Text == "新建摄影表");
                    try
                    {
                        dialog.PerformLayout();
                        using (var picture = new Bitmap(dialog.ClientSize.Width, dialog.ClientSize.Height))
                        using (var canvas = Graphics.FromImage(picture))
                        {
                            canvas.Clear(dialog.BackColor);
                            PaintEditorChildren(dialog, canvas, Point.Empty);
                            picture.Save(Path.Combine(Path.GetDirectoryName(imageFile), "aqua-dark-dialog.png"));
                        }
                    }
                    finally { dialog.Close(); }
                }));
                NewProject();
                ShowRecent();
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "aqua-dark-recent.png"));
                DismissRecent();
            }
            preferenceTheme = 0;
            ApplyTheme();
            ChangeHistory(false);
            if (!string.IsNullOrEmpty(imageFile))
            {
                ShowRecent();
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "next-recent.png"));
                DismissRecent();
            }
            SmokeFocusIdentity(imageFile);
            SmokeWindowAndRecent(imageFile);
            SmokeGlassMenus(imageFile);
            SmokeNoteSurfaces(imageFile);
            history.MarkSaved();
            Console.WriteLine("WinForms smoke passed.");
        }
    }
}
