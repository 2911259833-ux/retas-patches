using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor : Form
    {
        private static readonly Color Ink = Color.FromArgb(34, 44, 53);
        private static readonly Color Muted = Color.FromArgb(81, 95, 108);
        private static readonly Color Border = Color.FromArgb(204, 212, 219);
        private static readonly Color Pale = Color.FromArgb(227, 233, 239);
        private static readonly Color Accent = AquaPaint.Ice;
        private readonly AquaNumber durationSeconds = Number(0, Sheet.MaxFrames, 6, 62);
        private readonly AquaNumber durationFrames = Number(0, 119, 0, 44);
        private readonly TimelineGrid grid = new TimelineGrid();
        private readonly Label shot = new MetalLabel(), totals = new Label(), hint = new Label(), saveState = new Label();
        private readonly Label fileStatus = new MetalLabel { TextAlign = ContentAlignment.MiddleLeft };
        private string compactSaveState = "", completeSaveState = "", compactTotals = "";
        private string manualSaveError;
        private Sheet lastNativeWrite;
        private readonly ToolStripDropDownButton assignments = new ToolStripDropDownButton("分配");
        private readonly ToolStripButton undo = new ToolStripButton("撤销"), redo = new ToolStripButton("重做");
        private readonly History history = new History(Sheet.New());
        private Dictionary<string, Person> people = new Dictionary<string, Person>();
        private Sheet Current { get { return history.Current; } }
        private string projectPath;
        private IntPtr stylosOwner;
        private Point? dragOrigin;
        private Point dragEnd;

        [DllImport("user32.dll")]
        private static extern bool SetProcessDPIAware();


        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr handle, System.Text.StringBuilder name, int length);



        protected override CreateParams CreateParams
        {
            get
            {
                CreateParams result = base.CreateParams;
                result.Style &= ~0x00C00000; // Custom caption, retain the native resize frame.
                return result;
            }
        }

        [STAThread]
        private static void Main(string[] args)
        {
            bool recentTest = args.Length == 2 && args[0] == "--recent-smoke-test";
            bool dialogTest = args.Length == 2 && args[0] == "--dialog-smoke-test";
            bool layoutTest = recentTest || dialogTest || args.Length == 2 && args[0] == "--layout-smoke-test";
            testMode = layoutTest || args.Length > 0 && args[0] == "--smoke-test";
            SetProcessDPIAware();
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            bool startupFile = !testMode && (args.Length == 1 ||
                args.Length == 2 && args[0] == "--stylos-score" ||
                args.Length == 3 && args[0] == "--host-score" && args[2].Length != 0);
            using (var app = new Editor(startupFile))
            {
                if (layoutTest)
                {
                    int result = 1;
                    if (recentTest) app.OpenRecentOnLoad();
                    app.Shown += delegate {
                        try
                        {
                            if (recentTest)
                            {
                                if (app.recentSurface?.Visible != true || app.mainLayout.Visible)
                                    throw new InvalidOperationException("Standalone startup did not open Recent.");
                                Console.WriteLine("Standalone startup opened Recent.");
                                using (var graphics = app.CreateGraphics())
                                    Console.WriteLine("Recent device DPI: " + graphics.DpiX);
                                app.SmokeRecentSearch(Path.Combine(args[1], "recent.png"));
                            }
                            else if (dialogTest)
                            {
                                using (var graphics = app.CreateGraphics())
                                    Console.WriteLine("Aqua dialog device DPI: " + graphics.DpiX);
                                foreach (int appearance in new[] { 0, 1 })
                                {
                                    app.preferenceTheme = appearance;
                                    app.ApplyTheme();
                                    app.SmokeAquaDialogs(args[1], appearance);
                                    app.SmokeRevision20(args[1], appearance);
                                }
                                Console.WriteLine("Aqua dialogs and modal ownership passed.");
                            }
                            else
                            {
                                var file = app.focusButton.Owner.Items.OfType<ToolStripDropDownButton>().Single(item => item.Text == "文件");
                                app.SmokeAquaLayout(args[1], file);
                            }
                            result = 0;
                        }
                        catch (Exception error) { Console.Error.WriteLine(error); }
                        finally { app.Close(); }
                    };
                    Application.Run(app);
                    if (recentTest && Directory.Exists(app.projectState)) Directory.Delete(app.projectState, true);
                    Environment.ExitCode = result;
                    return;
                }
                if (args.Length >= 1 && args[0] == "--smoke-test")
                {
                    int result = 1;
                    var regularSize = app.Size;
                    app.Size = app.MinimumSize;
                    app.preferenceTheme = 1;
                    app.ApplyTheme();
                    app.Shown += delegate {
                        try
                        {
                            var caption = app.Controls.Cast<Control>().Single(control => Equals(control.Tag, "caption"));
                            if (app.PointToScreen(Point.Empty).Y - app.Bounds.Top > 1 || caption.Top != 0 ||
                                caption.Width != app.ClientSize.Width)
                                throw new InvalidOperationException("The compact first frame did not start with a full-width caption.");
                            if (args.Length == 3)
                                app.CaptureEditor(Path.Combine(Path.GetDirectoryName(args[2]), "compact-first-frame.png"));
                            app.preferenceTheme = 0;
                            app.ApplyTheme();
                            app.Size = regularSize;
                            app.CenterToScreen();
                            Application.DoEvents();
                            app.SmokeTest(args.Length == 3 ? args[2] : null);
                            if (args.Length >= 2) app.SmokeStandaloneSxf(args[1], args.Length == 3 ? args[2] : null);
                            app.SmokeRevision15(args.Length == 3 ? args[2] : null);
                            app.SmokeAqua16(args.Length == 3 ? args[2] : null);
                            app.SmokeFirstProject();
                            result = 0;
                        }
                        catch (Exception e) { Console.Error.WriteLine(e); }
                        finally { app.history.MarkSaved(); app.Close(); }
                    };
                    Application.Run(app);
                    if (Directory.Exists(app.projectState)) Directory.Delete(app.projectState, true);
                    Environment.ExitCode = result;
                    return;
                }
                if (args.Length == 3 && args[0] == "--host-score")
                {
                    uint owner;
                    if (uint.TryParse(args[1], out owner)) app.AttachToStylos(new IntPtr((long)owner));
                    string path = args[2];
                    if (path.Length == 0)
                        app.hint.Text = "无法识别当前摄影表。可从「文件 → 打开」手动选择 SXF。";
                    else app.PrepareFirstProject(() => app.OpenSheetFile(path));
                }
                else if (args.Length == 2 && args[0] == "--stylos-score")
                    app.PrepareFirstProject(() => app.ImportSxf(args[1]));
                else if (args.Length == 1)
                    app.PrepareFirstProject(() => app.OpenSheetFile(args[0]));
                else if (args.Length == 0) app.OpenRecentOnLoad();
                Application.Run(app);
            }
        }

        private const string HostProperty = "Retas.ATS.Host.v1";
        private System.Diagnostics.Process stylosProcess;
        private EventHandler stylosExited;
        private uint stylosPid;
        private int stylosGeneration, projectEpoch;

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);

        private void AttachToStylos(IntPtr owner)
        {
            var name = new System.Text.StringBuilder(40);
            uint pid;
            if (GetClassName(owner, name, name.Capacity) == 0 || name.ToString() != "DrawFrameWnd" ||
                GetWindowThreadProcessId(owner, out pid) == 0 || pid == 0) return;
            if (stylosOwner == owner && stylosPid == pid) return;
            DetachFromStylos();
            System.Diagnostics.Process process;
            try { process = System.Diagnostics.Process.GetProcessById((int)pid); }
            catch (ArgumentException) { return; }
            stylosOwner = owner;
            stylosPid = pid;
            stylosProcess = process;
            int generation = stylosGeneration;
            stylosExited = (_, __) => {
                if (!IsHandleCreated || IsDisposed || Disposing) return;
                try { BeginInvoke(new Action(() => {
                    if (stylosGeneration != generation) return;
                    DetachFromStylos();
                    RunAction(() => {
                        grid.EndEdit();
                        if (autosaveTask == null) StartAutosave();
                    });
                })); }
                catch (InvalidOperationException) { /* The editor itself was disposed between the two checks. */ }
            };
            process.Exited += stylosExited;
            try { process.EnableRaisingEvents = true; }
            catch (Exception failure) when (failure is InvalidOperationException || failure is System.ComponentModel.Win32Exception)
            { DetachFromStylos(); return; }
            if (IsHandleCreated) SetProp(Handle, HostProperty, owner);
        }

        private void DetachFromStylos()
        {
            ResetLightOriginal();
            ClearLightSnapshot();
            stylosGeneration++;
            stylosOwner = IntPtr.Zero;
            stylosPid = 0;
            if (IsHandleCreated) RemoveProp(Handle, HostProperty);
            if (stylosProcess != null)
            {
                stylosProcess.Exited -= stylosExited;
                stylosProcess.Dispose();
                stylosProcess = null;
            }
            lastCanvasSheet = null;
            lastCanvasDrawing = null;
            lastCanvasFile = null;
        }

        private IntPtr LiveStylosWindow()
        {
            uint pid;
            if (stylosOwner != IntPtr.Zero && (GetWindowThreadProcessId(stylosOwner, out pid) == 0 || pid != stylosPid))
                DetachFromStylos();
            return stylosOwner;
        }

        private void PrepareFirstProject(Action open)
        {
            try { open(); }
            catch (Exception error) { Shown += (_, __) => RunAction(() => { throw error; }); }
            if (!initialAppearanceApplied)
            {
                ApplyTheme();
                RefreshData(true);
            }
        }

        public Editor(bool startupFile = false)
        {
            var designSize = new Size(1120, 760);
            var designMinimum = new Size(870, 480);
            Text = "Advanced Time Sheet";
            Font = new Font("Microsoft YaHei UI", 10, FontStyle.Regular, GraphicsUnit.Point);
            Size = designSize;
            MinimumSize = designMinimum;
            StartPosition = FormStartPosition.CenterScreen;
            AutoScaleMode = AutoScaleMode.Dpi;
            BackColor = Color.White;
            using (var icon = typeof(Editor).Assembly.GetManifestResourceStream("AdvancedTimeSheet.AppIcon.ico"))
            {
                if (icon != null)
                {
                    using (var source = new Icon(icon)) Icon = (Icon)source.Clone();
                    var installed = Icon;
                    Disposed += delegate { installed.Dispose(); };
                }
            }

            var layout = mainLayout = new Panel { Dock = DockStyle.Fill, Margin = Padding.Empty };
            Controls.Add(layout);
            var caption = CreateCaption();
            Controls.Add(caption);

            var bar = new ToolStrip {
                GripStyle = ToolStripGripStyle.Hidden, Dock = DockStyle.Top, Renderer = new AquaMenu(),
                BackColor = Pale, Tag = "menu", Margin = Padding.Empty, ForeColor = Ink, Font = Font,
                Padding = new Padding(8, 0, 8, 0), AutoSize = false, Height = AquaMetrics.ControlHeight
            };
            var file = new ToolStripDropDownButton("文件");
            Add(file.DropDownItems, "新建", NewProject, Keys.Control | Keys.N);
            Add(file.DropDownItems, "打开…", BrowseProject, Keys.Control | Keys.O);
            Add(file.DropDownItems, "最近文件…", () => { if (FlushAutosave(reportFailure: true)) ShowRecent(); });
            Add(file.DropDownItems, "注册 JSON 打开方式", RegisterProjectOpenWith);
            Add(file.DropDownItems, "合并摄影表…", MergeProject);
            Add(file.DropDownItems, "合并记录…", ShowMergeReceipts);
            Add(file.DropDownItems, "保存", () => SaveProject(false), Keys.Control | Keys.S);
            Add(file.DropDownItems, "另存为…", () => SaveProject(true));
            file.DropDownItems.Add(new ToolStripSeparator());
            Add(file.DropDownItems, "导出摄影表 CSV…", () => ExportCsv(false));
            Add(file.DropDownItems, "导出画张与制作状态 CSV…", () => ExportCsv(true));
            Add(file.DropDownItems, "导出画张清单 CSV…", ExportDrawingList);
            Add(file.DropDownItems, "导出 Excel 工作簿…", ExportWorkbook);
            var edit = CreateEditMenu();
            var display = CreateDisplayMenu();
            var stylos = new ToolStripDropDownButton("STYLOS");
            Add(stylos.DropDownItems, "从 SXF 读取已保存摄影表…", ImportSxf);
            Add(stylos.DropDownItems, "从原生律表刷新", RefreshNative);
            Add(stylos.DropDownItems, "关联原生 SXF…", ChooseNativeTarget);
            Add(stylos.DropDownItems, "从 STYLOS CSV 导入…", ImportNative);
            Add(stylos.DropDownItems, "写入 STYLOS 摄影表…", WriteNative);
            Add(stylos.DropDownItems, "显示原生摄影表备份…", ShowNativeBackups);
            var confirmWrite = new ToolStripMenuItem("写入前确认") {
                CheckOnClick = true, Checked = Preference("SkipWritePrompt", 0, 1) == 0
            };
            confirmWrite.CheckedChanged += delegate { SavePreference("SkipWritePrompt", confirmWrite.Checked ? 0 : 1); };
            stylos.DropDownOpening += delegate { confirmWrite.Checked = Preference("SkipWritePrompt", 0, 1) == 0; };
            stylos.DropDownItems.Add(confirmWrite);
            Add(stylos.DropDownItems, "生成当前图层交接单…", PrepareNative);
            Add(stylos.DropDownItems, "核对 STYLOS 回读…", VerifyNative);
            var sheet = new ToolStripDropDownButton("镜头");
            Add(sheet.DropDownItems, "镜头与帧数…", EditShot);
            Add(sheet.DropDownItems, "修改帧率…", EditFrameRate);
            sheet.DropDownItems.Add(new ToolStripSeparator());
            Add(sheet.DropDownItems, "添加图层…", AddLayer);
            Add(sheet.DropDownItems, "重命名当前图层…", RenameLayer);
            Add(sheet.DropDownItems, "绑定当前原画参考…", BindReference);
            sheet.DropDownItems.Add(new ToolStripSeparator());
            Add(sheet.DropDownItems, "管理人员…", ManagePeople);
            Add(sheet.DropDownItems, "选择本人…", ChooseSelf);
            var personWork = AddItem("选择某人全部未完成画张…", ChoosePersonWork);
            sheet.DropDownItems.Add(personWork);
            sheet.DropDownOpening += delegate { personWork.Checked = IsPersonWorkFiltered; };
            Add(sheet.DropDownItems, "制作统计与待确认身份…", ShowStatistics);
            convertButton = new ToolStripButton("自动转记") { ForeColor = Ink, Font = new Font(Font, FontStyle.Bold) };
            convertButton.AutoToolTip = false;
            convertButton.Click += delegate { RunAction(ConvertAll); };
            assignments.DropDownOpening += delegate { PopulateAssignments(assignments.DropDownItems, personShortcut: true); };
            undo.Click += delegate { RunAction(() => ChangeHistory(false)); };
            redo.Click += delegate { RunAction(() => ChangeHistory(true)); };
            var help = new ToolStripDropDownButton("帮助");
            Add(help.DropDownItems, "操作速查", ShowQuickReference);
            foreach (var item in new[] { file, sheet, stylos, help, assignments }) item.ShowDropDownArrow = false;
            bar.Items.AddRange(new ToolStripItem[] { file, edit, display, sheet, stylos, help });
            AddFocusControl(bar);
            foreach (var menu in new[] {file,edit,display,sheet,stylos,help,assignments}) { menu.DropDown.Renderer = new AquaMenu(); }
            foreach (var menu in new[] { file, edit, display, sheet, stylos, help }) menu.AutoToolTip = false;
            foreach (var menu in new[] { file, edit, display, sheet, stylos, help })
                menu.Margin = Padding.Empty;
            var commands = new ToolStrip { AutoSize = true, Padding = Padding.Empty, GripStyle = ToolStripGripStyle.Hidden,
                Renderer = new AquaMenu(), BackColor = Pale, Tag = "commands", Font = Font,
                ImageScalingSize = new Size(16,16), Margin = new Padding(8, 0, AquaMetrics.Space, 0) };
            SetIcon(undo, "undo-2"); SetIcon(redo, "redo-2"); SetIcon(assignments, "user-round");
            undo.Name = "undo"; redo.Name = "redo";
            undo.Width = redo.Width = 42;
            undo.Margin = redo.Margin = Padding.Empty;
            SetIcon(completion, "check");
            completion.Click += delegate { RunAction(() => MarkComplete(completion.CheckState != CheckState.Checked)); };
            commands.Items.AddRange(new ToolStripItem[] { undo, redo, new ToolStripSeparator(), assignments, completion, new ToolStripSeparator(), convertButton });
            Action sizeCommands = () => {
                commands.SuspendLayout();
                try
                {
                    float scale = durationSeconds.Height / (float)AquaMetrics.ControlHeight;
                    foreach (ToolStripItem item in commands.Items)
                    {
                        item.AutoSize = false;
                        item.Margin = Padding.Empty;
                        int width = item == convertButton
                            ? AquaMetrics.TextWidth(item.Text, item.Font) + (int)Math.Round(20 * scale)
                            : (int)Math.Round((item is ToolStripSeparator ? AquaMetrics.GroupSpace :
                                item == undo || item == redo ? 42 : 34) * scale);
                        item.Size = new Size(width, durationSeconds.Height);
                    }
                }
                finally { commands.ResumeLayout(true); }
            };
            sizeCommands();
            durationSeconds.SizeChanged += (_, __) => sizeCommands();
            shot.TextAlign = ContentAlignment.MiddleLeft;
            shot.Margin = Padding.Empty;
            shot.Padding = new Padding(7, 0, 2, 0);
            shot.Height = AquaMetrics.ControlHeight;
            shot.BackColor = Pale;
            shot.ForeColor = Ink;
            shot.Font = new Font(Font.FontFamily, 12, FontStyle.Regular);
            shot.AutoEllipsis = true;
            var header = new MetalPanel(false) { Dock = DockStyle.Fill, AutoSize = true, WrapContents = false,
                Margin = Padding.Empty, BackColor = Color.White };
            header.BackColor = Pale;
            header.Controls.Add(commands);
            header.Controls.Add(shot);
            var duration = new MetalPanel(false) { AutoSize = true, WrapContents = false, Margin = new Padding(AquaMetrics.Space, 0, 0, 0) };
            duration.Controls.Add(Field("本卡时长", durationSeconds));
            duration.Controls.Add(Field("秒", durationFrames));
            duration.Controls.Add(Caption("格"));
            durationFrames.AccessibleName = "本卡时长余格";
            durationSeconds.AccessibleName = "本卡时长秒数";
            var applyDuration = new AquaButton("应用", 53);
            Action setDuration = () => RunAction(() => EditDuration(checked(Input(durationSeconds) * Current.Fps + Input(durationFrames))));
            applyDuration.Click += delegate { setDuration(); };
            foreach (var input in new[] { durationSeconds, durationFrames })
                input.KeyDown += (_, e) => {
                    if (e.KeyCode != Keys.Enter) return;
                    e.Handled = e.SuppressKeyPress = true;
                    setDuration();
                };
            duration.Controls.Add(applyDuration);
            header.Controls.Add(duration);
            durationEditing = duration;
            var headerRail = new MetalRail { Dock = DockStyle.Top, Height = AquaMetrics.ControlHeight + 6, Margin = Padding.Empty, BackColor = Pale };
            header.Dock = DockStyle.Fill;
            header.AutoSize = false;
            header.Padding = new Padding(0, 3, 0, 3);
            int titleWidth = 0;
            Action fitTitle = () => {
                if (titleWidth == 0) titleWidth = TextRenderer.MeasureText(shot.Text, shot.Font).Width + shot.Padding.Horizontal;
                int available = header.ClientSize.Width - commands.Width - commands.Margin.Horizontal -
                    duration.Width - duration.Margin.Horizontal;
                int width = Math.Max(24, Math.Min(titleWidth, available));
                if (shot.Width != width) shot.Width = width;
            };
            header.SizeChanged += delegate { fitTitle(); };
            shot.TextChanged += delegate { titleWidth = 0; fitTitle(); };
            shot.FontChanged += delegate { titleWidth = 0; fitTitle(); };
            duration.SizeChanged += delegate { fitTitle(); };
            var mode = CreateModeButton();
            mode.Anchor = AnchorStyles.Right;
            var modeCell = new TableLayoutPanel { Dock = DockStyle.Right, Width = mode.Width + mode.Margin.Horizontal,
                ColumnCount = 1, RowCount = 1, Tag = "metal-part", BackColor = Color.Transparent };
            modeCell.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            modeCell.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            modeCell.Controls.Add(mode, 0, 0);
            mode.SizeChanged += delegate {
                int required = mode.Width + mode.Margin.Horizontal;
                if (modeCell.Width != required) modeCell.Width = required;
            };
            headerRail.Controls.Add(header);
            headerRail.Controls.Add(modeCell);
            editingCommands.Add(convertButton);

            ConfigureGrid();
            var body = new Panel { Dock = DockStyle.Fill, Margin = Padding.Empty };
            var sidebar = CreateSidebar();
            sidebar.Dock = DockStyle.Left;
            sidebar.Width = 168;
            var sheetPane = new Panel { Dock = DockStyle.Fill, Margin = Padding.Empty };
            var workspace = CreateWorkspace();
            workspace.Dock = DockStyle.Fill;
            var tools = CreateWorkspaceTools();
            tools.Dock = DockStyle.Top;
            sheetPane.Controls.Add(workspace);
            sheetPane.Controls.Add(tools);
            body.Controls.Add(sheetPane);
            body.Controls.Add(sidebar);
            var footer = CreateStatusBar();
            var search = CreateSearchBar();
            search.Dock = DockStyle.Bottom;
            layout.Controls.Add(body);
            layout.Controls.Add(search);
            layout.Controls.Add(footer);
            layout.Controls.Add(headerRail);
            layout.Controls.Add(bar);
            foreach (var table in new[] { grid, drawingGrid, drawingSummary, summaryUnassigned, personLayers, personTotals }) AddZoomWheel(table);
            SetZoom(100);
            if (!startupFile) ApplyTheme();
            FormClosing += (s, e) => {
                if (!ResolveUnsaved()) e.Cancel = true;
                if (!e.Cancel) flushRecentMemo?.Invoke();
            };
            if (!testMode) ConfigureAutosave();
            InitializeLightTable();
            FormClosed += delegate { SaveFocusPosition(); };
            FormClosed += FlushRecentProjects;
            FormClosed += delegate { DetachFromStylos(); };
            SizeF windowDpi = CurrentAutoScaleDimensions;
            var windowScale = new SizeF(windowDpi.Width / 96f, windowDpi.Height / 96f);
            AutoScaleDimensions = new SizeF(96, 96);
            PerformAutoScale();
            MinimumSize = new Size((int)Math.Round(designMinimum.Width * windowScale.Width),
                (int)Math.Round(designMinimum.Height * windowScale.Height));
            var work = Screen.FromControl(this).WorkingArea;
            Size = new Size(Math.Max(MinimumSize.Width, Math.Min(work.Width, (int)Math.Round(designSize.Width * windowScale.Width))),
                Math.Max(MinimumSize.Height, Math.Min(work.Height, (int)Math.Round(designSize.Height * windowScale.Height))));
            if (!startupFile) RefreshData(true);
        }

        private void ConfigureGrid()
        {
            grid.Dock = DockStyle.Fill;
            grid.Margin = Padding.Empty;
            grid.BackgroundColor = Color.White;
            grid.BorderStyle = BorderStyle.None;
            grid.GridColor = Border;
            grid.RowHeadersWidth = 62;
            grid.RowHeadersWidthSizeMode = DataGridViewRowHeadersWidthSizeMode.DisableResizing;
            grid.EnableHeadersVisualStyles = false;
            grid.ColumnHeadersHeight = 42;
            grid.ScrollBars = ScrollBars.None;
            grid.SizeChanged += delegate { LayoutBanks(); };
            grid.SelectionChanged += delegate { UpdateCompletion(); };
            grid.ColumnHeadersHeightSizeMode = DataGridViewColumnHeadersHeightSizeMode.DisableResizing;
            grid.RowTemplate.Height = 26;
            grid.AllowUserToAddRows = grid.AllowUserToDeleteRows = grid.AllowUserToOrderColumns = false;
            grid.AllowUserToResizeRows = grid.AllowUserToResizeColumns = false;
            grid.AutoSizeColumnsMode = DataGridViewAutoSizeColumnsMode.None;
            grid.SelectionMode = DataGridViewSelectionMode.ColumnHeaderSelect;
            grid.MultiSelect = true;
            grid.ClipboardCopyMode = DataGridViewClipboardCopyMode.Disable;
            grid.VirtualMode = true;
            grid.EditMode = DataGridViewEditMode.EditOnKeystrokeOrF2;
            grid.DefaultCellStyle = new DataGridViewCellStyle {
                Alignment = DataGridViewContentAlignment.MiddleCenter, ForeColor = Ink,
                BackColor = Color.White, SelectionBackColor = AquaPaint.Selection, SelectionForeColor = Ink
            };
            grid.RowHeadersDefaultCellStyle = new DataGridViewCellStyle {
                BackColor = Pale, ForeColor = Muted, SelectionBackColor = Pale, SelectionForeColor = Accent,
                Alignment = DataGridViewContentAlignment.MiddleRight
            };
            grid.ColumnHeadersDefaultCellStyle = new DataGridViewCellStyle {
                BackColor = Pale, ForeColor = Ink, SelectionBackColor = Pale,
                Alignment = DataGridViewContentAlignment.MiddleCenter
            };
            grid.CellValueNeeded += (s, e) =>
            {
                if (e.ColumnIndex >= 0 && e.ColumnIndex < Current.Layers.Count * 2)
                    e.Value = Current.Layers[LayerIndex(e.ColumnIndex)].Cell(e.RowIndex, IsDouga(e.ColumnIndex));
            };
            grid.CellValuePushed += (s, e) =>
            {
                if (viewOnly) return;
                var text = e.Value as string ?? "";
                bool douga = IsDouga(e.ColumnIndex);
                int layer = LayerIndex(e.ColumnIndex);
                if (Current.Layers[layer].Cell(e.RowIndex, douga) == text) return;
                var next = Current.CopyLayer(layer);
                int number;
                if (douga && int.TryParse(text, System.Globalization.NumberStyles.None,
                    System.Globalization.CultureInfo.InvariantCulture, out number))
                {
                    try { Editing.SetAnimation(next.Layers[layer], e.RowIndex, number, false); }
                    catch (InvalidDataException ex)
                    {
                        BeginInvoke(new Action(() => RunAction(() => { throw ex; })));
                        return;
                    }
                }
                else next.Layers[layer].Set(e.RowIndex, douga, text);
                history.Commit(next);
                navigation = null;
                if (douga) grid.Invalidate();
                else UpdateFillAnchor();
                UpdateHeader(douga);
            };
            grid.CellFormatting += FormatCell;
            grid.CellPainting += PaintCellMarker;
            grid.CellToolTipTextNeeded += (s, e) =>
            {
                if (e.ColumnIndex < 0 || e.RowIndex < 0) return;
                bool onLightTable = HasScoreLightReference(e.RowIndex, e.ColumnIndex);
                if (onLightTable) e.ToolTipText = "已加入透光台";
                if (!IsDouga(e.ColumnIndex)) return;
                var layer = Current.Layers[LayerIndex(e.ColumnIndex)];
                var exposure = layer.ExposureAtFrame(e.RowIndex);
                Drawing d = exposure.DrawingId == null ? null : layer.Drawings[exposure.DrawingId];
                if (d == null) return;
                e.ToolTipText = (d.Assignee == null ? "未分配" : people[d.Assignee].Name) +
                    (d.Complete ? " · 已完成" : " · 未完成") +
                    (d.Reference == null ? "" : "\n" + d.Reference) + (onLightTable ? "\n已加入透光台" : "");
            };
            grid.RowHeaderMouseClick += (s, e) => frameSearchScope = true;
            grid.RowPostPaint += (s, e) =>
            {
                var theme = AquaTheme.For(this);
                if (focusMode && e.RowIndex < focusFrames.Length && focusFrames[e.RowIndex])
                    using (var pen = new Pen(theme.Accent, 3))
                        e.Graphics.DrawLine(pen, e.RowBounds.Left + 2, e.RowBounds.Top, e.RowBounds.Left + 2, e.RowBounds.Bottom);
                if (secondLines && (e.RowIndex + 1) % Current.Fps == 0)
                {
                    TextRenderer.DrawText(e.Graphics, Symbols.Number((e.RowIndex + 1) / Current.Fps) + "s",
                        timingFont ?? Font, new Rectangle(e.RowBounds.Left + 2, e.RowBounds.Top, 25, e.RowBounds.Height),
                        theme.Accent, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding);
                    using (var edge = new Pen(theme.Grid))
                        e.Graphics.DrawLine(edge, e.RowBounds.Left, e.RowBounds.Bottom - 1,
                            e.RowBounds.Left + grid.RowHeadersWidth, e.RowBounds.Bottom - 1);
                }
                TextRenderer.DrawText(e.Graphics, Symbols.Number(e.RowIndex + 1), timingFont ?? Font,
                    new Rectangle(e.RowBounds.Left, e.RowBounds.Top, grid.RowHeadersWidth - 10, e.RowBounds.Height),
                    theme.Muted,
                    TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding);
            };
            var layerMenu = new ContextMenuStrip { Renderer = new AquaMenu() };
            int insertAt = -1;
            Add(layerMenu.Items, "在此层前新建…", () => InsertLayer(insertAt));
            Add(layerMenu.Items, "在此层后新建…", () => InsertLayer(insertAt + 1));
            grid.ColumnAdded += (s, e) => e.Column.HeaderCell.ContextMenuStrip = layerMenu;
            grid.EditingControlShowing += (_, args) => {
                if (args.Control is TextBoxBase text) AquaTextMenu.Install(text);
            };
            layerMenu.Opening += delegate { foreach (ToolStripItem item in layerMenu.Items) item.Enabled = !viewOnly; };
            grid.ColumnHeaderMouseClick += (s, e) =>
            {
                if (e.Button != MouseButtons.Left) return;
                frameSearchScope = false;
                grid.CurrentCell = grid[e.ColumnIndex, Math.Max(0, grid.FirstDisplayedScrollingRowIndex)];
                grid.ClearSelection();
                grid.Columns[e.ColumnIndex].Selected = true;
            };
            grid.CellMouseDown += (s, e) =>
            {
                RememberLightClick(scoreLightClicks, e);
                if (e.RowIndex >= 0 && e.ColumnIndex >= 0) frameSearchScope = false;
                if (e.Button == MouseButtons.Right && e.RowIndex == -1 && e.ColumnIndex >= 0)
                    insertAt = LayerIndex(e.ColumnIndex);
                if (e.Button == MouseButtons.Left && e.RowIndex >= 0 && e.ColumnIndex >= 0 &&
                    (ModifierKeys & (Keys.Control | Keys.Shift)) == Keys.None)
                {
                    dragOrigin = new Point(e.ColumnIndex, e.RowIndex);
                    dragEnd = dragOrigin.Value;
                }
                if (e.Button != MouseButtons.Right || e.RowIndex < 0 || e.ColumnIndex < 0 ||
                    grid[e.ColumnIndex, e.RowIndex].Selected) return;
                grid.CurrentCell = grid[e.ColumnIndex, e.RowIndex];
            };
            grid.MouseMove += (s, e) =>
            {
                if (!dragOrigin.HasValue || e.Button != MouseButtons.Left || grid.IsCurrentCellInEditMode) return;
                var target = grid.HitTest(e.X, e.Y);
                if (target.Type != DataGridViewHitTestType.Cell) return;
                var end = new Point(target.ColumnIndex, target.RowIndex);
                if (end == dragEnd) return;
                dragEnd = end;
                SelectRectangle(dragOrigin.Value, end);
            };
            grid.MouseUp += (s, e) => dragOrigin = null;
            grid.CellMouseDoubleClick += (_, e) => {
                if (e.Button == MouseButtons.Left && e.RowIndex >= 0 && e.ColumnIndex >= 0 && !IsDouga(e.ColumnIndex))
                    RunAction(() => OpenFrameDrawing(new Point(e.ColumnIndex, e.RowIndex)));
            };
            var context = new ContextMenuStrip { Renderer = new AquaMenu() };
            Point? openCell = null;
            Add(context.Items, "打开", () => OpenFrameDrawing(openCell));
            Add(context.Items, "在清单中定位", () => LocateDrawing(true));
            context.Items.Add(new ToolStripSeparator());
            Add(context.Items, "复制", () => CopySelection(false));
            Add(context.Items, "剪切", () => CopySelection(true));
            Add(context.Items, "粘贴", Paste);
            Add(context.Items, "粘贴到同类列", PasteAcrossLayers);
            Add(context.Items, "清除内容", DeleteSelection);
            context.Items.Add(new ToolStripSeparator());
            Add(context.Items, "前往本层第一张画", () => LocateLayerFirst(false));
            Add(context.Items, "前往本层最后一张画", LocateLayerLast);
            context.Items.Add(new ToolStripSeparator());
            var assignFromGrid = new ToolStripMenuItem("分配人员") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            assignFromGrid.DropDownOpening += delegate { PopulateAssignments(assignFromGrid.DropDownItems); };
            context.Items.Add(assignFromGrid);
            Add(context.Items, "取消分配", () => UpdateDrawings(d => d.Assignee = null, "已取消分配"));
            context.Items.Add(CreateLightTableMenu(() => LightSelection(openCell),
                () => LightBatch(grid, scoreLightClicks, point => LightSelection(point), LightSelection(openCell))));
            var animationSeparator = new ToolStripSeparator();
            context.Items.Add(animationSeparator);
            var animationActions = new ToolStripItem[] {
                AddItem("插入动画…", InsertAnimation),
                AddItem("锁定动画编号…", () => AnimationNumber(false)),
                AddItem("调整后续动画编号…", RenumberRange),
                AddItem("指定复用…", () => AnimationNumber(true))
            };
            context.Items.AddRange(animationActions.Take(3).ToArray());
            context.Items.Add(new ToolStripSeparator());
            context.Items.Add(animationActions[3]);
            context.Opening += delegate {
                Point point = grid.PointToClient(Cursor.Position);
                var hit = grid.HitTest(point.X, point.Y);
                openCell = hit.Type == DataGridViewHitTestType.Cell ? new Point(hit.ColumnIndex, hit.RowIndex) : (Point?)null;
                bool animation = grid.CurrentCell != null && IsDouga(grid.CurrentCell.ColumnIndex);
                animationSeparator.Visible = animation;
                foreach (var item in animationActions) item.Visible = animation;
                foreach (ToolStripItem item in context.Items)
                    if (new[] { "剪切", "粘贴", "粘贴到同类列", "清除内容", "绑定原画参考…",
                        "将此循环区段独立 / 恢复复用" }.Contains(item.Text) || animationActions.Contains(item))
                        item.Enabled = !viewOnly;
            };
            Add(context.Items, "将此循环区段独立 / 恢复复用", ToggleSegment);
            Add(context.Items, "绑定原画参考…", BindReference);
            grid.ContextMenuStrip = context;
            ConfigureFrameScroll();
        }

        private void OpenFrameDrawing(Point? location)
        {
            grid.EndEdit();
            var cell = location.HasValue ? grid[location.Value.X, location.Value.Y] : grid.CurrentCell;
            if (cell == null) return;
            var layer = Current.Layers[LayerIndex(cell.ColumnIndex)];
            bool animation = IsDouga(cell.ColumnIndex);
            string label = layer.Cell(cell.RowIndex, animation);
            if (animation)
            {
                string id = layer.ExposureAtFrame(cell.RowIndex).DrawingId;
                if (id != null)
                {
                    var drawing = layer.Drawings[id];
                    label = drawing.NativeLabel ?? drawing.Label;
                }
            }
            OpenDrawing(layer, animation, label);
        }

        private bool openingDrawing;

        private async void OpenDrawing(Layer layer, bool animation, string label)
        {
            if (openingDrawing || !RequireNativeForAction()) return;
            openingDrawing = true;
            int epoch = projectEpoch;
            try
            {
                string file = NativeBridge.ResolveDrawingFile(Current, layer, animation, label, projectPath);
                string score = Current.Native?.Target;
                var owner = LiveStylosWindow();
                var sender = Handle;
                var target = await System.Threading.Tasks.Task.Run(() =>
                    NativeBridge.OpenDrawingFile(file, score, owner, sender, () => IsDisposed || epoch != projectEpoch, original: !animation));
                if (target != IntPtr.Zero && !IsDisposed && epoch == projectEpoch) AttachToStylos(target);
            }
            catch (Exception error)
            {
                if (!IsDisposed && epoch == projectEpoch) RunAction(() => { throw error; });
            }
            finally { openingDrawing = false; }
        }

        private int LayerIndex(int column) { return column % Current.Layers.Count; }

        private bool IsDouga(int column) { return column >= Current.Layers.Count; }

        private void FormatCell(object sender, DataGridViewCellFormattingEventArgs e)
        {
            if (e.ColumnIndex < 0 || e.RowIndex < 0) return;
            bool douga = IsDouga(e.ColumnIndex);
            var theme = dark ? AquaTheme.Dark : AquaTheme.Light;
            e.CellStyle.BackColor = theme.Paper;
            e.CellStyle.ForeColor = (e.RowIndex + 1) % Current.Fps == 0 ? theme.Accent : theme.Text;
            if (!douga)
            {
                PaintFocusTiming(e);
                return;
            }
            Drawing drawing = DisplayDrawing(e.RowIndex, e.ColumnIndex);
            Color? color = DrawingColor(drawing);
            if (color.HasValue && !focusMode) e.CellStyle.BackColor = Tint(color.Value);
            int entryRow;
            DrawingRole role = drawing != null && Catalog.Layers[LayerIndex(e.ColumnIndex)].RowById.TryGetValue(drawing.Id, out entryRow)
                ? Catalog.Layers[LayerIndex(e.ColumnIndex)].Entries[entryRow].Role : DrawingRole.Unclassified;
            if (role == DrawingRole.Key && keyFont != null) e.CellStyle.Font = keyFont;
            PaintFocusTiming(e);
            if (role == DrawingRole.Inbetween && (!focusMode || FocusExposure(e.RowIndex, e.ColumnIndex)))
                e.CellStyle.ForeColor = theme.InbetweenText;
        }

        private void PaintCellMarker(object sender, DataGridViewCellPaintingEventArgs e)
        {
            if (e.ColumnIndex < 0)
            {
                var theme = AquaTheme.For(this);
                var bounds = e.CellBounds;
                bool current = e.RowIndex >= 0 && e.RowIndex == grid.CurrentCellAddress.Y;
                using (var fill = new SolidBrush(current ? ControlPaint.Light(theme.Header, .08f) : theme.Header))
                    e.Graphics.FillRectangle(fill, bounds);
                using (var edge = new Pen(theme.Grid))
                {
                    e.Graphics.DrawLine(edge, bounds.Left, bounds.Bottom - 1, bounds.Right - 1, bounds.Bottom - 1);
                    e.Graphics.DrawLine(edge, bounds.Right - 1, bounds.Top, bounds.Right - 1, bounds.Bottom - 1);
                }
                if (current)
                {
                    int center = bounds.Top + bounds.Height / 2;
                    using (var ink = new SolidBrush(theme.Accent))
                        e.Graphics.FillPolygon(ink, new[] { new Point(bounds.Left + 5, center - 4),
                            new Point(bounds.Left + 10, center), new Point(bounds.Left + 5, center + 4) });
                }
                e.Handled = true;
                return;
            }
            if (e.RowIndex == -1 && e.ColumnIndex >= 0 && grid.ColumnCount == Current.Layers.Count * 2)
            {
                PaintGroupHeader(e);
                return;
            }
            if (e.ColumnIndex < 0 || e.RowIndex < 0) return;
            bool douga = IsDouga(e.ColumnIndex);
            Drawing drawing = douga ? DisplayDrawing(e.RowIndex, e.ColumnIndex) : null;
            bool period = secondLines && (e.RowIndex + 1) % Current.Fps == 0;
            var visibleKeys = VisibleLayers();
            int lastKey = keysScroll.Value + keysScroll.LargeChange - 1;
            bool boundary = lastKey >= 0 && lastKey < visibleKeys.Length && e.ColumnIndex == visibleKeys[lastKey];
            bool focus = grid.CurrentCellAddress == new Point(e.ColumnIndex, e.RowIndex);
            bool pending = focusMode && douga && FocusExposure(e.RowIndex, e.ColumnIndex);
            bool onLightTable = HasScoreLightReference(e.RowIndex, e.ColumnIndex);
            if (drawing == null && !boundary && !period && !focus && !pending && !onLightTable) return;
            e.Paint(e.ClipBounds, e.PaintParts);
            int right = e.CellBounds.Right - 1;
            int bottom = e.CellBounds.Bottom - 1;
            if (boundary || period)
                using (var line = new Pen(AquaTheme.For(this).Edge))
                {
                    if (boundary) e.Graphics.DrawLine(line, right, e.CellBounds.Top, right, bottom);
                    if (period) e.Graphics.DrawLine(line, e.CellBounds.Left, bottom, right, bottom);
                }
            PaintDrawingState(e, drawing);
            if (onLightTable) PaintLightMarker(e);
            if (pending)
                using (var pen = new Pen(AquaTheme.Dark.Accent))
                    e.Graphics.DrawLine(pen, e.CellBounds.Left + 1, e.CellBounds.Top,
                        e.CellBounds.Left + 1, e.CellBounds.Bottom - 1);
            if (focus) PaintGridFocus(e.Graphics, e.CellBounds);
            e.Handled = true;
        }

        private void PaintGridFocus(Graphics graphics, Rectangle bounds)
        {
            bounds.Inflate(-1, -1);
            using (var pen = new Pen(AquaTheme.For(this).Accent))
                graphics.DrawRectangle(pen, bounds);
        }

        private Color? DrawingColor(Drawing drawing)
        {
            Person person;
            return drawing != null && drawing.Assignee != null && people.TryGetValue(drawing.Assignee, out person)
                ? (Color?)ColorTranslator.FromHtml(person.Color) : null;
        }

        private Color Tint(Color color)
        {
            if (!dark) return Color.FromArgb(210 + color.R / 6, 210 + color.G / 6, 210 + color.B / 6);
            var paper = AquaTheme.Dark.Paper;
            return Color.FromArgb((paper.R * 5 + color.R) / 6, (paper.G * 5 + color.G) / 6,
                (paper.B * 5 + color.B) / 6);
        }

        private void PaintDrawingState(DataGridViewCellPaintingEventArgs e, Drawing drawing)
        {
            var graphics = e.Graphics;
            var bounds = e.CellBounds;
            Color? color = DrawingColor(drawing);
            if (color.HasValue)
                using (var brush = new SolidBrush(color.Value))
                    graphics.FillRectangle(brush, bounds.Left + 2, bounds.Top + 4, 3, bounds.Height - 8);
            if (drawing != null && drawing.Complete)
            {
                bool selected = (e.State & DataGridViewElementStates.Selected) != 0 &&
                    (e.PaintParts & DataGridViewPaintParts.SelectionBackground) != 0;
                var background = selected ? e.CellStyle.SelectionBackColor : e.CellStyle.BackColor;
                TextRenderer.DrawText(graphics, "✓", Font, new Rectangle(bounds.Right - 22, bounds.Top, 20, bounds.Height),
                    CompletionInk(background, selected), TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
            }
        }

        internal static Color CompletionInk(Color background, bool selected)
        {
            double luminance = .2126 * background.R + .7152 * background.G + .0722 * background.B;
            return luminance < 138 ? Color.MediumAquamarine :
                selected || luminance < 213 ? Color.FromArgb(8, 81, 51) : Color.SeaGreen;
        }

        private Drawing DisplayDrawing(int row, int column)
        {
            var layer = Current.Layers[LayerIndex(column)];
            if (!Symbols.IsHold(Symbols.Normalize(layer.Cell(row, true)))) return layer.DrawingAtFrame(row);
            string id = layer.ExposureAtFrame(row).DrawingId;
            return id == null ? null : layer.Drawings[id];
        }

        private ToolStripButton Button(string label, Action action)
        {
            var button = new ToolStripButton(label);
            button.Click += delegate { RunAction(action); };
            return button;
        }

        private ToolStripMenuItem AddItem(string label, Action action)
        {
            var item = new ToolStripMenuItem(label);
            item.Click += delegate { RunAction(action); };
            return item;
        }

        private ToolStripMenuItem Add(ToolStripItemCollection menu, string label, Action action, Keys shortcut = Keys.None)
        {
            var item = new ToolStripMenuItem(label);
            if (shortcut != Keys.None) item.ShortcutKeys = shortcut;
            item.Click += delegate { RunAction(action); };
            menu.Add(item);
            return item;
        }

        private void OpenRecentOnLoad()
        {
            Load += (_, __) => RunAction(ShowRecent);
        }

        private void RunAction(Action action, IWin32Window owner = null)
        {
            try { action(); }
            catch (Exception e)
            {
                Prompt(owner ?? this, e.Message, "无法完成操作", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }

        private void RefreshData(bool rebuild = false)
        {
            RefreshNote();
            RefreshFocusWork();
            if (rebuild) UpdateFocusOrder();
            int previousRow = grid.CurrentCell == null ? 0 : grid.CurrentCell.RowIndex;
            int previousColumn = grid.CurrentCell == null ? 0 : grid.CurrentCell.ColumnIndex;
            people = Current.People.ToDictionary(p => p.Id);
            if (rebuild || grid.ColumnCount != Current.Layers.Count * 2)
            {
                grid.Columns.Clear();
                foreach (string role in new[] { "原画", "动画" })
                    foreach (Layer layer in Current.Layers)
                        grid.Columns.Add(new DataGridViewTextBoxColumn {
                            HeaderText = role + "\n" + layer.Name, Width = 73,
                            SortMode = DataGridViewColumnSortMode.NotSortable
                        });
                grid.RowCount = Current.Frames;
                grid.CurrentCell = grid[Math.Min(previousColumn, grid.ColumnCount - 1),
                                        Math.Min(previousRow, grid.RowCount - 1)];
            }
            else if (grid.RowCount != Current.Frames) grid.RowCount = Current.Frames;
            if (navigation != null && catalogSheet != Current)
            {
                navigation = null;
                UpdateLocation();
            }
            LayoutBanks();
            UpdateFrameScroll();
            UpdateCompletion();
            grid.Invalidate();
            UpdateHeader(true);
            RefreshDrawingGrid();
            UpdateFillAnchor();
        }

        private void UpdateDuration()
        {
            durationSeconds.Value = Current.Frames / Current.Fps;
            durationFrames.Maximum = Current.Fps - 1;
            durationFrames.Value = Current.Frames % Current.Fps;
        }

        private Control CreateStatusBar()
        {
            var footer = new Panel { Dock = DockStyle.Bottom, Height = AquaMetrics.ControlHeight,
                BackColor = Pale, Padding = new Padding(AquaMetrics.GroupSpace, 0, AquaMetrics.GroupSpace, 0) };
            var detail = new MetalLabel { TextAlign = ContentAlignment.MiddleCenter };
            var save = new MetalLabel { Name = "saveIndicator", TextAlign = ContentAlignment.MiddleCenter };
            foreach (var label in new[] { fileStatus, save, detail })
            {
                label.ForeColor = Muted;
                footer.Controls.Add(label);
            }
            bool arranging = false;
            Action arrange = () => {
                if (arranging || Disposing || IsDisposed || footer.IsDisposed) return;
                arranging = true;
                try
                {
                    int available = Math.Max(0, footer.ClientSize.Width - footer.Padding.Horizontal);
                    int gap = Math.Max(AquaMetrics.Space, footer.Font.Height / 2);
                    string name = projectPath == null ? Current.Name : Path.GetFileName(projectPath);
                    int filenameSpace = Math.Min(AquaMetrics.TextWidth(name, footer.Font), available / 3);
                    string status = completeSaveState;
                    if (AquaMetrics.TextWidth(status, footer.Font) + gap + filenameSpace > available)
                        status = compactSaveState;
                    int statusWidth = Math.Min(available, AquaMetrics.TextWidth(status, footer.Font) + gap);
                    int detailSpace = Math.Max(0, available - statusWidth - filenameSpace - gap);
                    string summary = totals.Text;
                    if (AquaMetrics.TextWidth(summary, footer.Font) + gap > detailSpace) summary = compactTotals;
                    if (AquaMetrics.TextWidth(summary, footer.Font) + gap > detailSpace) summary = "";
                    int detailWidth = summary.Length == 0 ? 0 : AquaMetrics.TextWidth(summary, footer.Font) + gap;
                    int leftWidth = Math.Max(0, available - statusWidth - detailWidth);
                    string left = name;
                    if (hint.Text.Length > 0)
                    {
                        string withHint = name + "  ·  " + hint.Text;
                        if (AquaMetrics.TextWidth(withHint, footer.Font) <= leftWidth) left = withHint;
                    }
                    fileStatus.Text = AbbreviateStatusName(left, footer.Font, leftWidth);
                    fileStatus.SetBounds(footer.Padding.Left, 0, leftWidth, footer.Height);
                    save.Text = status;
                    save.SetBounds(fileStatus.Right, 0, statusWidth, footer.Height);
                    detail.Text = summary;
                    detail.SetBounds(save.Right, 0, detailWidth, footer.Height);
                    toolTips.SetToolTip(fileStatus, string.Join("\n", new[] { name, hint.Text }.Where(text => text.Length > 0)));
                    toolTips.SetToolTip(save, string.Join("\n",
                        new[] { completeSaveState, totals.Text, manualSaveError ?? autosaveError }.Where(text => !string.IsNullOrEmpty(text))));
                    toolTips.SetToolTip(detail, totals.Text);
                }
                finally { arranging = false; }
            };
            footer.Layout += (_, __) => arrange();
            foreach (var source in new[] { hint, saveState, totals })
            {
                Disposed += (_, __) => source.Dispose();
                source.TextChanged += (_, __) => arrange();
            }
            return footer;
        }

        internal static string AbbreviateStatusName(string text, Font font, int width)
        {
            if (AquaMetrics.TextWidth(text, font) <= width) return text;
            const string ellipsis = "…";
            if (AquaMetrics.TextWidth(ellipsis, font) > width) return "";
            int extension = text.EndsWith(".ats.json", StringComparison.OrdinalIgnoreCase) ? text.Length - 9 : text.LastIndexOf('.');
            var suffix = extension > 0 ? text.Substring(extension) : "";
            if (AquaMetrics.TextWidth(ellipsis + suffix, font) > width) suffix = "";
            string prefix = suffix.Length > 0 ? text.Substring(0, extension) : text;
            int[] starts = System.Globalization.StringInfo.ParseCombiningCharacters(prefix);
            Func<int, string> shortened = count => {
                int leading = (count * 2 + 2) / 3, trailing = count - leading;
                int end = leading == starts.Length ? prefix.Length : starts[leading];
                int tail = trailing == 0 ? prefix.Length : starts[starts.Length - trailing];
                return prefix.Substring(0, end) + ellipsis + prefix.Substring(tail) + suffix;
            };
            int low = 0, high = starts.Length;
            while (low < high)
            {
                int count = (low + high + 1) / 2;
                if (AquaMetrics.TextWidth(shortened(count), font) <= width) low = count;
                else high = count - 1;
            }
            return shortened(low);
        }

        private void UpdateStatusText()
        {
            bool failed = (manualSaveError ?? autosaveError) != null;
            compactSaveState = failed ? "保存失败" : history.Dirty || projectPath == null ? "未保存" : "已保存";
            string save = failed ? "JSON 保存失败" : history.Dirty ? "JSON 有未保存修改" :
                projectPath == null ? "JSON 未保存" : "JSON 已保存";
            completeSaveState = save + (Current.Native == null ? "  ·  SXF 未关联" :
                lastNativeWrite != null && SameTiming(lastNativeWrite, Current) ? "  ·  SXF 已写回" : "  ·  SXF 已关联");
            if (saveState.Text != completeSaveState) saveState.Text = completeSaveState;
            else fileStatus.Parent?.PerformLayout();
        }

        private void UpdateHeader(bool statistics)
        {
            ScheduleAutosave();
            UpdateDuration();
            shot.Text = Current.Name + (history.Dirty ? "  •" : "");
            UpdateStatusText();
            undo.Enabled = history.CanUndo;
            redo.Enabled = history.CanRedo;
            if (!statistics) return;
            var counts = Statistics.Count(Current.Layers.SelectMany(l => l.ActiveDrawings()));
            compactTotals = Current.Frames + " 帧 · " + Current.Fps + " fps";
            totals.Text = counts.Total + " 张   ·   " + counts.Complete + " 已完成   ·   " + counts.Unassigned + " 未分配     " + compactTotals;
        }

        private void Commit(Action<Sheet> action, string message, bool rebuild = false, bool preserveCatalog = false, bool production = false)
        {
            if (viewOnly && !production) return;
            grid.EndEdit();
            bool reuse = preserveCatalog && catalogSheet == Current;
            history.Edit(action);
            if (reuse) catalogSheet = Current;
            RefreshData(rebuild);
            hint.Text = message;
        }

        private void ChangeHistory(bool forward)
        {
            grid.EndEdit();
            var next = history.Peek(forward);
            if (viewOnly && next != null && !SameTiming(Current, next))
            { hint.Text = "此操作会修改摄影表，请先切到编辑模式"; return; }
            string names = string.Join("\t", Current.Layers.Select(l => l.Name));
            if (forward) history.Redo(); else history.Undo();
            RefreshData(names != string.Join("\t", Current.Layers.Select(l => l.Name)));
            hint.Text = forward ? "已重做" : "已撤销";
        }

        protected override bool ProcessCmdKey(ref Message msg, Keys key)
        {
            if (recentSurface != null)
            {
                if (key == (Keys.Control | Keys.F)) { openRecentSearch?.Invoke(); return true; }
                if (key == Keys.Escape && recentSearch != null && recentSearch.Visible && !recentSearch.Composing)
                { closeRecentSearch?.Invoke(); return true; }
                return base.ProcessCmdKey(ref msg, key);
            }
            if (recentMemoInput?.Focused == true) return false;
            if (key == (Keys.Control | Keys.F)) { ShowFind(); return true; }
            if (key == Keys.Escape && searchBar.Visible) { CloseFind(); return true; }
            if (searchTerm.Focused && (key == Keys.Enter || key == Keys.Up || key == Keys.Down))
            { MoveFind(key == Keys.Up ? -1 : 1); return true; }
            if (searchTerm.Focused || shotNote.ContainsFocus) return base.ProcessCmdKey(ref msg, key);
            if (viewOnly && (key == (Keys.Control | Keys.X) || key == (Keys.Control | Keys.V) ||
                key == (Keys.Control | Keys.Shift | Keys.V) || key == Keys.Delete ||
                key == (Keys.Control | Keys.Enter))) return true;
            if (inDrawingView || fillStrip.ContainsFocus)
            {
                if (key == (Keys.Control | Keys.Z)) { RunAction(() => ChangeHistory(false)); return true; }
                if (key == (Keys.Control | Keys.Y) || key == (Keys.Control | Keys.Shift | Keys.Z))
                { RunAction(() => ChangeHistory(true)); return true; }
            }
            if (!inDrawingView && (key == (Keys.Control | Keys.Shift | Keys.F)))
            {
                grid.EndEdit();
                (looping ? (fillFirst.Parent.Visible ? fillFirst : fillLoops) : fillCount).Focus();
                return true;
            }
            if (!inDrawingView && (key == (Keys.Control | Keys.Enter) || key == Keys.Enter && fillStrip.ContainsFocus))
            {
                RunAction(() => ApplyQuickFill());
                return true;
            }
            if (grid.ContainsFocus && !grid.IsCurrentCellInEditMode)
            {
                switch (key)
                {
                    case Keys.Control | Keys.C: RunAction(() => CopySelection(false)); return true;
                    case Keys.Control | Keys.X: RunAction(() => CopySelection(true)); return true;
                    case Keys.Control | Keys.V: RunAction(Paste); return true;
                    case Keys.Control | Keys.Shift | Keys.V: RunAction(PasteAcrossLayers); return true;
                    case Keys.Control | Keys.Z: RunAction(() => ChangeHistory(false)); return true;
                    case Keys.Control | Keys.Y:
                    case Keys.Control | Keys.Shift | Keys.Z: RunAction(() => ChangeHistory(true)); return true;
                    case Keys.Delete: RunAction(DeleteSelection); return true;
                }
            }
            return base.ProcessCmdKey(ref msg, key);
        }

        private IEnumerable<Tuple<int, int>> Selected()
        {
            var columns = grid.Columns.Cast<DataGridViewColumn>().Where(c => c.Selected).ToArray();
            if (columns.Length != 0)
                return columns.SelectMany(c => Enumerable.Range(0, grid.RowCount).Select(r => Tuple.Create(r, c.Index)));
            return grid.SelectedCells.Cast<DataGridViewCell>().Select(c => Tuple.Create(c.RowIndex, c.ColumnIndex));
        }

        private void SelectRectangle(Point origin, Point end)
        {
            SelectRectangle(grid, origin, end);
        }

        private static void SelectRectangle(DataGridView table, Point origin, Point end)
        {
            table.ClearSelection();
            for (int row = Math.Min(origin.Y, end.Y); row <= Math.Max(origin.Y, end.Y); row++)
                for (int column = Math.Min(origin.X, end.X); column <= Math.Max(origin.X, end.X); column++)
                    if (table.Columns[column].Visible) table[column, row].Selected = true;
        }

        private static void CopyTableText(string text)
        {
            var transfer = new DataObject();
            transfer.SetData(DataFormats.UnicodeText, true, text);
            transfer.SetData(DataFormats.Text, true, text);
            Clipboard.SetDataObject(transfer, true, 8, 30);
        }

        private void CopySelection(bool cut)
        {
            if (viewOnly && cut) return;
            if (inDrawingView)
            {
                var table = summaryToggle.Checked
                    ? new[] { personLayers, personTotals, drawingSummary, summaryUnassigned }.FirstOrDefault(t => t.ContainsFocus) ?? drawingSummary
                    : drawingGrid;
                CopyTableText(table.GetClipboardContent()?.GetText(TextDataFormat.UnicodeText) ?? "");
                return;
            }
            var picked = new HashSet<Tuple<int, int>>(Selected());
            if (picked.Count == 0) return;
            int firstRow = picked.Min(p => p.Item1), firstCol = picked.Min(p => p.Item2);
            int lastRow = picked.Max(p => p.Item1), lastCol = picked.Max(p => p.Item2);
            var rows = Enumerable.Range(firstRow, lastRow - firstRow + 1).Select(row =>
                Enumerable.Range(firstCol, lastCol - firstCol + 1).Select(column =>
                    picked.Contains(Tuple.Create(row, column)) ? Current.Layers[LayerIndex(column)].Cell(row, IsDouga(column)) : ""));
            string text = Tabular.Write(rows, '\t');
            // A terminal empty row needs the same record delimiter as a native clipboard table.
            CopyTableText(text + "\r\n");
            if (cut) DeleteSelection();
            else hint.Text = "已复制所选区域";
        }

        private void DeleteSelection()
        {
            var picked = Selected().Where(p => Current.Layers[LayerIndex(p.Item2)].Cell(p.Item1, IsDouga(p.Item2)).Length != 0).ToArray();
            if (picked.Length == 0) return;
            Commit(next => {
                foreach (var p in picked) next.Layers[LayerIndex(p.Item2)].Set(p.Item1, IsDouga(p.Item2), "");
            }, "已清除所选内容");
        }

        private static string ReadClipboardText()
        {
            var data = Clipboard.GetDataObject();
            return (data?.GetData(DataFormats.UnicodeText, true) as string) ??
                (data?.GetData(DataFormats.Text, true) as string);
        }

        private void Paste()
        {
            if (viewOnly || inDrawingView || grid.CurrentCell == null) return;
            string text = ReadClipboardText();
            if (!string.IsNullOrEmpty(text)) PasteText(text);
        }

        private void PasteAcrossLayers()
        {
            if (viewOnly || inDrawingView || grid.CurrentCell == null) return;
            string text = ReadClipboardText();
            if (!string.IsNullOrEmpty(text)) PasteText(text, true);
        }

        private void PasteText(string text, bool sameBank = false)
        {
            var rows = Tabular.Parse(text, '\t');
            int row = grid.CurrentCell.RowIndex;
            int col = grid.CurrentCell.ColumnIndex;
            var selection = Selected().ToArray();
            if (sameBank) selection = selection.Where(p => IsDouga(p.Item2) == IsDouga(col)).ToArray();
            if (selection.Length > 0)
            {
                row = selection.Min(p => p.Item1);
                col = selection.Min(p => p.Item2);
            }
            if (rows.Count == 1 && rows[0].Length == 1 && selection.Length > 1)
            {
                string value = rows[0][0];
                Commit(next => {
                    foreach (var group in selection.GroupBy(p => p.Item2))
                    {
                        int c = group.Key;
                        Layer layer = next.Layers[LayerIndex(c)];
                        bool douga = IsDouga(c);
                        string label = Symbols.Normalize(value);
                        Drawing drawing = douga && Symbols.IsDrawing(value)
                            ? layer.ActiveDrawings().FirstOrDefault(d => d.Label == label) ?? new Drawing { Label = label }
                            : null;
                        foreach (var p in group) layer.Set(p.Item1, douga, value, drawing);
                    }
                }, "已填充 " + selection.Length + " 格");
                return;
            }
            Commit(next => Editing.Fill(next, row, col, rows, sameBank), "已粘贴 " + rows.Count + " 行");
        }

        private Layer ActiveLayer()
        {
            if (grid.CurrentCell == null) throw new InvalidOperationException("请先选中一个图层。");
            return Current.Layers[LayerIndex(grid.CurrentCell.ColumnIndex)];
        }

        private void ConvertAll()
        {
            Dictionary<int, HashSet<int>> scope = null;
            if (!inDrawingView && (grid.SelectedCells.Count > 1 || grid.SelectedColumns.Count > 0))
                scope = Selected().GroupBy(cell => LayerIndex(cell.Item2))
                    .ToDictionary(group => group.Key, group => new HashSet<int>(group.Select(cell => cell.Item1)));
            Reconvert(-1, null, scope);
        }

        private void Reconvert(int index, Segment split, Dictionary<int, HashSet<int>> scope = null)
        {
            if (viewOnly) return;
            grid.EndEdit();
            Sheet next = Current.Copy();
            var issues = new List<Tuple<int, int, string>>();
            var removed = new List<string>();
            for (int i = 0; i < next.Layers.Count; i++)
            {
                if (index >= 0 && index != i) continue;
                HashSet<int> frames = null;
                if (scope != null && !scope.TryGetValue(i, out frames)) continue;
                var layer = next.Layers[i];
                if (layer.Genga.Count == 0) continue;
                if (split != null && !layer.SplitSegments.Remove(split.Occurrence))
                    layer.SplitSegments.Add(split.Occurrence);
                Conversion result = Conversion.Apply(layer, frames != null && frames.Count < Current.Frames ? frames : null, Current.Frames);
                foreach (int frame in result.Unsupported)
                    issues.Add(Tuple.Create(i, frame, layer.Cell(frame, false)));
                removed.AddRange(result.Detached.Select(d => layer.Name + "-" + d.Label));
            }
            if (issues.Count != 0) { ShowConversionIssues(issues); return; }
            if (removed.Count > 0 && Prompt(this,
                removed.Count + " 张已有制作记录的画张无法可靠对应。继续时会保留原记录，可在统计中处理。\n" +
                string.Join("、", removed.Take(12)), "检查画张身份", MessageBoxButtons.OKCancel,
                MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.OK) return;
            history.Commit(next);
            RefreshData();
            hint.Text = split == null ? (scope == null ? "转记完成" : "已转记选区") :
                "已更新第 " + (split.Start + 1) + "–" + (split.End + 1) + " 帧循环区段";
        }

        private void ShowConversionIssues(List<Tuple<int, int, string>> issues)
        {
            using (var dialog = new AquaDialog("转记已停止 · 原画符号未识别", new Size(550, 390), Font, resizable: true))
            {
                var table = ReadOnlyTable("图层", "帧", "原始内容");
                table.SelectionMode = DataGridViewSelectionMode.FullRowSelect;
                foreach (var issue in issues)
                {
                    string visible = string.Concat(issue.Item3.Select(c =>
                        char.IsControl(c) || char.IsWhiteSpace(c) || char.GetUnicodeCategory(c) == System.Globalization.UnicodeCategory.Format
                            ? "[U+" + ((int)c).ToString("X4") + "]" : c.ToString()));
                    table.Rows.Add(Current.Layers[issue.Item1].Name, issue.Item2 + 1, visible);
                }
                var actions = DialogActions();
                Tuple<int, int, string> chosen = null;
                FormButton(actions, "前往问题格", () => {
                    if (table.CurrentCell == null) return;
                    chosen = issues[table.CurrentCell.RowIndex];
                    dialog.Close();
                });
                FormButton(actions, "关闭", dialog.Close);
                MountAquaDialog(dialog, table, actions);
                ShowThemed(dialog);
                if (chosen != null) GoToCell(chosen.Item1, chosen.Item2);
            }
        }

        private void ToggleSegment()
        {
            grid.EndEdit();
            Layer layer = ActiveLayer();
            int frame = grid.CurrentCell.RowIndex;
            var segments = Conversion.FindSegments(layer);
            Segment segment = segments.FirstOrDefault(s => s.Start < frame && s.End > frame) ??
                              segments.FirstOrDefault(s => s.Start == frame);
            if (segment == null || segments.Count(s => s.Pattern == segment.Pattern) < 2)
                throw new InvalidOperationException("请选择一个重复区段的起始帧或中割位置。");
            Reconvert(LayerIndex(grid.CurrentCell.ColumnIndex), segment);
        }

        private HashSet<string> SelectedDrawings(bool keysOnly = false)
        {
            var ids = new HashSet<string>();
            if (inDrawingView)
            {
                foreach (DataGridViewCell cell in drawingGrid.SelectedCells)
                {
                    var entry = EntryAt(cell.RowIndex, cell.ColumnIndex);
                    if (entry != null && (!keysOnly || entry.Role == DrawingRole.Key)) ids.Add(entry.Id);
                }
                return ids;
            }
            foreach (var cell in Selected())
            {
                if (!IsDouga(cell.Item2))
                {
                    var layer = Current.Layers[LayerIndex(cell.Item2)];
                    var distinct = layer.DrawingAtFrame(cell.Item1);
                    string value = layer.Cell(cell.Item1, false);
                    if (distinct != null && (Symbols.IsDrawing(value) || !keysOnly && Symbols.IsInbetween(value))) ids.Add(distinct.Id);
                    continue;
                }
                int layerIndex = LayerIndex(cell.Item2);
                var exposure = Current.Layers[layerIndex].ExposureAtFrame(cell.Item1);
                if (exposure.DrawingId == null) continue;
                var drawings = Catalog.Layers[layerIndex];
                if (!keysOnly || drawings.RowById.TryGetValue(exposure.DrawingId, out int row) &&
                    drawings.Entries[row].Role == DrawingRole.Key) ids.Add(exposure.DrawingId);
            }
            return ids;
        }

        private void UpdateDrawings(Action<Drawing> action, string message, bool keysOnly = false)
        {
            grid.EndEdit();
            var ids = SelectedDrawings(keysOnly);
            if (ids.Count == 0)
            {
                hint.Text = keysOnly ? "请先选择有原画对应的画张。" : "请先选择动画栏中的画张。";
                return;
            }
            Commit(next => {
                foreach (var drawing in next.Layers.SelectMany(l => l.Drawings.Values))
                    if (ids.Contains(drawing.Id)) action(drawing);
            }, message + " " + ids.Count + " 张", preserveCatalog: true, production: true);
        }

        private sealed class PersonAssignmentItem : ToolStripMenuItem
        {
            private readonly Action<ToolStripDropDown, Point> onlyKeys;

            internal PersonAssignmentItem(string text, Action<ToolStripDropDown, Point> onlyKeys) : base(text)
            {
                this.onlyKeys = onlyKeys;
            }

            protected override void OnMouseUp(MouseEventArgs e)
            {
                if (e.Button == MouseButtons.Right) onlyKeys(Owner as ToolStripDropDown, Cursor.Position);
                else base.OnMouseUp(e);
            }
        }

        private void ShowKeyAssignment(ToolStripDropDown owner, Point point, string personId)
        {
            int epoch = projectEpoch;
            BeginInvoke(new Action(() => {
                if (IsDisposed || epoch != projectEpoch) return;
                owner?.Close();
                var menu = new ContextMenuStrip { Renderer = new AquaMenu() };
                var action = AddItem("仅分配原画", () => UpdateDrawings(
                    d => d.Assignee = personId, "已分配原画", true));
                menu.Items.Add(action);
                action.Enabled = SelectedDrawings(true).Count != 0;
                menu.Closed += (_, __) => menu.Dispose();
                menu.Show(this, PointToClient(point));
            }));
        }

        private void PopulateAssignments(ToolStripItemCollection items, bool personShortcut = false)
        {
            items.Clear();
            foreach (Person person in Current.People)
            {
                Person selected = person;
                if (personShortcut)
                {
                    var item = new PersonAssignmentItem(selected.Name, (owner, point) =>
                        ShowKeyAssignment(owner, point, selected.Id));
                    item.Click += (_, __) => RunAction(() => UpdateDrawings(d => d.Assignee = selected.Id, "已分配"));
                    items.Add(item);
                }
                else Add(items, selected.Name, () => UpdateDrawings(d => d.Assignee = selected.Id, "已分配"));
            }
            Add(items, "取消分配", () => UpdateDrawings(d => d.Assignee = null, "已取消分配"));
            if (Current.People.Count != 0 && SelectedDrawings(true).Count != 0)
            {
                var keysOnly = new ToolStripMenuItem("仅原画") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
                foreach (var person in Current.People)
                    Add(keysOnly.DropDownItems, person.Name, () => UpdateDrawings(d => d.Assignee = person.Id, "已分配原画", true));
                items.Add(keysOnly);
            }
            items.Add(new ToolStripSeparator());
            Add(items, "管理人员…", ManagePeople);
        }

        private void MarkComplete(bool complete)
        {
            UpdateDrawings(d => d.Complete = complete, complete ? "已标记完成" : "已取消完成");
        }
    }
}
