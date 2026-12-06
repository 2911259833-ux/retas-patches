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
        private readonly Label shot = new MetalLabel(), totals = new Label(), hint = new Label();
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

        [DllImport("user32.dll")]
        private static extern bool IsWindow(IntPtr handle);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr handle, System.Text.StringBuilder name, int length);

        [DllImport("user32.dll", EntryPoint = "SetWindowLongW")]
        private static extern IntPtr SetWindowLong32(IntPtr window, int index, IntPtr value);

        [DllImport("user32.dll", EntryPoint = "SetWindowLongPtrW")]
        private static extern IntPtr SetWindowLong64(IntPtr window, int index, IntPtr value);

        protected override CreateParams CreateParams
        {
            get
            {
                CreateParams result = base.CreateParams;
                result.Style &= ~0x00C00000; // Custom caption, retain the native resize frame.
                if (stylosOwner != IntPtr.Zero) result.Parent = stylosOwner;
                return result;
            }
        }

        [STAThread]
        private static void Main(string[] args)
        {
            testMode = args.Length > 0 && args[0] == "--smoke-test";
            SetProcessDPIAware();
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            using (var app = new Editor())
            {
                if (args.Length >= 1 && args[0] == "--smoke-test")
                {
                    int result = 1;
                    app.Shown += delegate {
                        try
                        {
                            app.SmokeTest(args.Length == 3 ? args[2] : null);
                            if (args.Length >= 2)
                            {
                                var sheet = NativeBridge.Import(NativeBridge.ReadSxf(args[1]));
                                Storage.Validate(sheet);
                                Console.WriteLine("SXF smoke passed: " + sheet.Frames + " frames, " +
                                    sheet.Layers.Count + " layers, " + sheet.Fps + " fps.");
                            }
                            result = 0;
                        }
                        catch (Exception e) { Console.Error.WriteLine(e); }
                        finally { app.history.MarkSaved(); app.Close(); }
                    };
                    Application.Run(app);
                    Environment.ExitCode = result;
                    return;
                }
                if (args.Length == 3 && args[0] == "--host-score")
                {
                    uint owner;
                    if (uint.TryParse(args[1], out owner)) app.AttachToStylos(new IntPtr((long)owner));
                    string path = args[2];
                    app.Shown += delegate {
                        if (path.Length == 0)
                            app.hint.Text = "无法识别当前摄影表。可从「文件 → 打开」手动选择 SXF。";
                        else app.RunAction(() => app.OpenSnapshot(NativeBridge.ReadSxf(path)));
                    };
                }
                else if (args.Length == 2 && args[0] == "--stylos-score")
                    app.Shown += delegate { app.RunAction(() => app.ImportSxf(args[1])); };
                else if (args.Length == 1 && args[0].EndsWith(".sxf", StringComparison.OrdinalIgnoreCase))
                    app.RunAction(() => app.OpenSnapshot(NativeBridge.ReadSxf(args[0])));
                else if (args.Length == 1) app.RunAction(() => app.OpenProject(args[0]));
                Application.Run(app);
            }
        }

        private void AttachToStylos(IntPtr owner)
        {
            var name = new System.Text.StringBuilder(40);
            if (GetClassName(owner, name, name.Capacity) == 0 || name.ToString() != "DrawFrameWnd") return;
            stylosOwner = owner;
            ShowInTaskbar = false;
            StartPosition = FormStartPosition.CenterParent;
            Shown += delegate {
                // WinForms may assign its own hidden taskbar owner when showing a form.
                // Attach the finished top-level window to its real Stylos frame.
                const int ownerIndex = -8;
                if (IntPtr.Size == 8) SetWindowLong64(Handle, ownerIndex, owner);
                else SetWindowLong32(Handle, ownerIndex, owner);
            };
            var lifetime = new Timer { Interval = 750 };
            lifetime.Tick += delegate {
                if (IsWindow(owner)) return;
                lifetime.Stop();
                Close();
            };
            FormClosed += delegate { lifetime.Dispose(); };
            lifetime.Start();
        }

        public Editor()
        {
            Text = "Advanced Time Sheet";
            Font = new Font("Microsoft YaHei UI", 10, FontStyle.Regular, GraphicsUnit.Point);
            Size = new Size(1120, 760);
            MinimumSize = new Size(870, 480);
            StartPosition = FormStartPosition.CenterScreen;
            AutoScaleMode = AutoScaleMode.Dpi;
            BackColor = Color.White;

            var layout = new TableLayoutPanel {
                Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 5, Margin = Padding.Empty
            };
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            Controls.Add(layout);
            var caption = CreateCaption();
            Controls.Add(caption);

            var bar = new ToolStrip {
                GripStyle = ToolStripGripStyle.Hidden, Dock = DockStyle.Fill, Renderer = new AquaMenu(),
                BackColor = Pale, Margin = Padding.Empty, ForeColor = Ink, Font = Font, Padding = new Padding(8, 2, 8, 2)
            };
            var file = new ToolStripDropDownButton("文件");
            Add(file.DropDownItems, "新建", NewProject, Keys.Control | Keys.N);
            Add(file.DropDownItems, "打开…", BrowseProject, Keys.Control | Keys.O);
            Add(file.DropDownItems, "保存", () => SaveProject(false), Keys.Control | Keys.S);
            Add(file.DropDownItems, "另存为…", () => SaveProject(true));
            file.DropDownItems.Add(new ToolStripSeparator());
            Add(file.DropDownItems, "导出摄影表 CSV…", () => ExportCsv(false));
            Add(file.DropDownItems, "导出画张与制作状态 CSV…", () => ExportCsv(true));
            Add(file.DropDownItems, "导出画张清单 CSV…", ExportDrawingList);
            Add(file.DropDownItems, "导出 Excel 工作簿…", ExportWorkbook);
            var stylos = new ToolStripDropDownButton("STYLOS");
            Add(stylos.DropDownItems, "从 SXF 读取已保存摄影表…", ImportSxf);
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
            Add(sheet.DropDownItems, "添加图层…", AddLayer);
            Add(sheet.DropDownItems, "重命名当前图层…", RenameLayer);
            Add(sheet.DropDownItems, "绑定当前原画参考…", BindReference);
            Add(sheet.DropDownItems, "管理人员…", ManagePeople);
            Add(sheet.DropDownItems, "制作统计与待确认身份…", ShowStatistics);
            convertButton = new ToolStripButton("自动转记") { ForeColor = Ink, Font = new Font(Font, FontStyle.Bold) };
            convertButton.Click += delegate { RunAction(ConvertAll); };
            assignments.DropDownOpening += delegate { PopulateAssignments(assignments.DropDownItems); };
            undo.Click += delegate { RunAction(() => ChangeHistory(false)); };
            redo.Click += delegate { RunAction(() => ChangeHistory(true)); };
            var help = new ToolStripDropDownButton("帮助");
            Add(help.DropDownItems, "操作速查", ShowQuickReference);
            foreach (var item in new[] { file, sheet, stylos, help, assignments }) item.ShowDropDownArrow = false;
            bar.Items.AddRange(new ToolStripItem[] { file, sheet, stylos, help });
            layout.Controls.Add(bar, 0, 0);
            foreach (var menu in new[] {file,sheet,stylos,help,assignments}) { menu.DropDown.Renderer = new AquaMenu(); menu.DropDown.Opacity = .97; }
            var commands = new ToolStrip { AutoSize = true, Padding = Padding.Empty, GripStyle = ToolStripGripStyle.Hidden,
                Renderer = new AquaMenu(), BackColor = Pale, Tag = "commands", ImageScalingSize = new Size(16,16), Margin = new Padding(8, 4, 2, 0) };
            SetIcon(undo, "undo-2"); SetIcon(redo, "redo-2"); SetIcon(assignments, "user-round");
            undo.Name = "undo"; redo.Name = "redo";
            undo.Width = redo.Width = 42;
            undo.Margin = redo.Margin = Padding.Empty;
            convertButton.Padding = new Padding(10,0,10,0);
            SetIcon(completion, "check");
            completion.Click += delegate { RunAction(() => MarkComplete(completion.CheckState != CheckState.Checked)); };
            commands.Items.AddRange(new ToolStripItem[] { undo, redo, new ToolStripSeparator(), assignments, completion, new ToolStripSeparator(), convertButton });
            shot.Dock = DockStyle.Fill;
            shot.Margin = Padding.Empty;
            shot.Padding = new Padding(7, 7, 2, 6);
            shot.AutoSize = true;
            shot.BackColor = Pale;
            shot.ForeColor = Ink;
            shot.Font = new Font(Font.FontFamily, 12, FontStyle.Bold);
            var header = new MetalPanel { Dock = DockStyle.Fill, AutoSize = true, WrapContents = false,
                Margin = Padding.Empty, BackColor = Color.White };
            header.BackColor = Pale;
            header.Controls.Add(commands);
            header.Controls.Add(shot);
            var duration = new MetalPanel(false) { AutoSize = true, WrapContents = false, Margin = new Padding(8, 6, 0, 0) };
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
            layout.Controls.Add(header, 0, 1);

            ConfigureGrid();
            var body = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, RowCount = 2, Margin = Padding.Empty };
            body.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            body.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            body.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            body.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
            var sidebar = CreateSidebar();
            body.Controls.Add(sidebar, 0, 0); body.SetRowSpan(sidebar, 2);
            body.Controls.Add(CreateWorkspaceTools(), 1, 0);
            body.Controls.Add(CreateWorkspace(), 1, 1);
            layout.Controls.Add(body, 0, 3);
            var footer = new TableLayoutPanel {
                Dock = DockStyle.Fill, ColumnCount = 2, AutoSize = true, BackColor = Pale, Padding = new Padding(12, 5, 12, 5)
            };
            footer.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            footer.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            foreach (Label label in new[] { hint, totals })
            {
                label.AutoSize = true;
                label.ForeColor = Muted;
                footer.Controls.Add(label);
            }
            layout.Controls.Add(footer, 0, 4);
            FormClosing += (s, e) => { if (!ResolveUnsaved()) e.Cancel = true; };
            RefreshData(true);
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
                if (e.ColumnIndex < 0 || e.RowIndex < 0 || !IsDouga(e.ColumnIndex)) return;
                var layer = Current.Layers[LayerIndex(e.ColumnIndex)];
                var exposure = layer.ExposureAtFrame(e.RowIndex);
                Drawing d = exposure.DrawingId == null ? null : layer.Drawings[exposure.DrawingId];
                if (d == null) return;
                e.ToolTipText = (d.Assignee == null ? "未分配" : people[d.Assignee].Name) +
                    (d.Complete ? " · 已完成" : " · 未完成") +
                    (d.Reference == null ? "" : "\n" + d.Reference);
            };
            grid.RowPostPaint += (s, e) =>
            {
                TextRenderer.DrawText(e.Graphics, Symbols.Number(e.RowIndex + 1), Font,
                    new Rectangle(e.RowBounds.Left, e.RowBounds.Top, grid.RowHeadersWidth - 10, e.RowBounds.Height),
                    Muted, TextFormatFlags.Right | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding);
            };
            grid.ColumnHeaderMouseClick += (s, e) =>
            {
                if (e.Button != MouseButtons.Left) return;
                grid.CurrentCell = grid[e.ColumnIndex, Math.Max(0, grid.FirstDisplayedScrollingRowIndex)];
                grid.ClearSelection();
                grid.Columns[e.ColumnIndex].Selected = true;
            };
            grid.CellMouseDown += (s, e) =>
            {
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
            var context = new ContextMenuStrip { Renderer = new AquaMenu() };
            Add(context.Items, "复制", () => CopySelection(false));
            Add(context.Items, "剪切", () => CopySelection(true));
            Add(context.Items, "粘贴", Paste);
            Add(context.Items, "粘贴到同类列", PasteAcrossLayers);
            Add(context.Items, "清除内容", DeleteSelection);
            Add(context.Items, "在画张清单中定位", () => LocateDrawing(true));
            Add(context.Items, "前往本层第一张画", () => LocateLayerFirst(false));
            var animationActions = new ToolStripItem[] {
                AddItem("锁定动画编号…", () => AnimationNumber(false)),
                AddItem("指定复用…", () => AnimationNumber(true)),
                AddItem("插入动画…", InsertAnimation),
                AddItem("调整后续动画编号…", RenumberRange)
            };
            context.Items.AddRange(animationActions);
            context.Opening += delegate {
                bool animation = grid.CurrentCell != null && IsDouga(grid.CurrentCell.ColumnIndex);
                foreach (var item in animationActions) item.Visible = animation;
            };
            context.Items.Add(new ToolStripSeparator());
            Add(context.Items, "将此循环区段独立 / 恢复复用", ToggleSegment);
            Add(context.Items, "绑定原画参考…", BindReference);
            grid.ContextMenuStrip = context;
            ConfigureFrameScroll();
        }

        private int LayerIndex(int column) { return column % Current.Layers.Count; }

        private bool IsDouga(int column) { return column >= Current.Layers.Count; }

        private void FormatCell(object sender, DataGridViewCellFormattingEventArgs e)
        {
            if (e.ColumnIndex < 0 || e.RowIndex < 0) return;
            bool douga = IsDouga(e.ColumnIndex);
            e.CellStyle.BackColor = Color.White;
            if ((e.RowIndex + 1) % Current.Fps == 0) e.CellStyle.ForeColor = Accent;
            if (!douga) return;
            Drawing drawing = DisplayDrawing(e.RowIndex, e.ColumnIndex);
            Color? color = DrawingColor(drawing);
            if (color.HasValue) e.CellStyle.BackColor = Tint(color.Value);
        }

        private void PaintCellMarker(object sender, DataGridViewCellPaintingEventArgs e)
        {
            if (e.RowIndex == -1 && e.ColumnIndex >= 0 && grid.ColumnCount == Current.Layers.Count * 2)
            {
                PaintGroupHeader(e);
                return;
            }
            if (e.ColumnIndex < 0 || e.RowIndex < 0) return;
            bool douga = IsDouga(e.ColumnIndex);
            Drawing drawing = douga ? DisplayDrawing(e.RowIndex, e.ColumnIndex) : null;
            bool period = (e.RowIndex + 1) % Current.Fps == 0;
            bool boundary = e.ColumnIndex == keysScroll.Value + keysScroll.LargeChange - 1;
            bool focus = grid.CurrentCellAddress == new Point(e.ColumnIndex, e.RowIndex);
            if (drawing == null && !boundary && !period && !focus) return;
            e.Paint(e.ClipBounds, e.PaintParts);
            int right = e.CellBounds.Right - 1;
            int bottom = e.CellBounds.Bottom - 1;
            if (boundary) {
                e.Graphics.DrawLine(Pens.Silver, right-1, e.CellBounds.Top, right-1, bottom);
                e.Graphics.DrawLine(Pens.LightSlateGray, right, e.CellBounds.Top, right, bottom);
            }
            if (period) e.Graphics.DrawLine(Pens.LightSlateGray, e.CellBounds.Left, bottom, right, bottom);
            PaintDrawingState(e.Graphics, e.CellBounds, drawing);
            if (focus) PaintGridFocus(e.Graphics, e.CellBounds);
            e.Handled = true;
        }

        private static void PaintGridFocus(Graphics graphics, Rectangle bounds)
        {
            bounds.Inflate(-1, -1);
            using (var pen = new Pen(AquaPaint.Ice))
                graphics.DrawRectangle(pen, bounds);
        }

        private Color? DrawingColor(Drawing drawing)
        {
            Person person;
            return drawing != null && drawing.Assignee != null && people.TryGetValue(drawing.Assignee, out person)
                ? (Color?)ColorTranslator.FromHtml(person.Color) : null;
        }

        private static Color Tint(Color color)
        {
            return Color.FromArgb(210 + color.R / 6, 210 + color.G / 6, 210 + color.B / 6);
        }

        private void PaintDrawingState(Graphics graphics, Rectangle bounds, Drawing drawing)
        {
            Color? color = DrawingColor(drawing);
            if (color.HasValue)
                using (var brush = new SolidBrush(color.Value))
                    graphics.FillRectangle(brush, bounds.Left + 2, bounds.Top + 4, 3, bounds.Height - 8);
            if (drawing != null && drawing.Complete)
                TextRenderer.DrawText(graphics, "✓", Font, new Rectangle(bounds.Right - 22, bounds.Top, 20, bounds.Height),
                    Color.SeaGreen, TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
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

        private void Add(ToolStripItemCollection menu, string label, Action action, Keys shortcut = Keys.None)
        {
            var item = new ToolStripMenuItem(label);
            if (shortcut != Keys.None) item.ShortcutKeys = shortcut;
            item.Click += delegate { RunAction(action); };
            menu.Add(item);
        }

        private void RunAction(Action action)
        {
            try { action(); }
            catch (Exception e)
            {
                MessageBox.Show(this, e.Message, "无法完成操作", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            }
        }

        private void RefreshData(bool rebuild = false)
        {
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
                            HeaderCell = { Style = { BackColor = role == "原画" ? Pale : Color.FromArgb(218, 228, 237) } },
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

        private void UpdateHeader(bool statistics)
        {
            UpdateDuration();
            shot.Text = Current.Name + (history.Dirty ? "  •" : "");
            undo.Enabled = history.CanUndo;
            redo.Enabled = history.CanRedo;
            if (!statistics) return;
            var counts = Statistics.Count(Current.Layers.SelectMany(l => l.ActiveDrawings()));
            totals.Text = counts.Total + " 张   ·   " + counts.Complete + " 已完成   ·   " + counts.Unassigned + " 未分配     " + Current.Frames + " 帧 · " + Current.Fps + " fps";
        }

        private void Commit(Action<Sheet> action, string message, bool rebuild = false, bool preserveCatalog = false)
        {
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
            string names = string.Join("\t", Current.Layers.Select(l => l.Name));
            if (forward) history.Redo(); else history.Undo();
            RefreshData(names != string.Join("\t", Current.Layers.Select(l => l.Name)));
            hint.Text = forward ? "已重做" : "已撤销";
        }

        protected override bool ProcessCmdKey(ref Message msg, Keys key)
        {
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

        private void CopySelection(bool cut)
        {
            var picked = new HashSet<Tuple<int, int>>(Selected());
            if (picked.Count == 0) return;
            int firstRow = picked.Min(p => p.Item1), firstCol = picked.Min(p => p.Item2);
            int lastRow = picked.Max(p => p.Item1), lastCol = picked.Max(p => p.Item2);
            var rows = Enumerable.Range(firstRow, lastRow - firstRow + 1).Select(row =>
                Enumerable.Range(firstCol, lastCol - firstCol + 1).Select(column =>
                    picked.Contains(Tuple.Create(row, column)) ? Current.Layers[LayerIndex(column)].Cell(row, IsDouga(column)) : ""));
            string text = Tabular.Write(rows, '\t');
            // A terminal empty row needs the same record delimiter as a native clipboard table.
            Clipboard.SetDataObject(text + "\r\n", true);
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

        private void Paste()
        {
            if (grid.CurrentCell == null || !Clipboard.ContainsText()) return;
            PasteText(Clipboard.GetText());
        }

        private void PasteAcrossLayers()
        {
            if (grid.CurrentCell == null || !Clipboard.ContainsText()) return;
            PasteText(Clipboard.GetText(), true);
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

        private void ConvertAll() { Reconvert(-1, null); }

        private void Reconvert(int index, Segment split)
        {
            grid.EndEdit();
            Sheet next = Current.Copy();
            var issues = new List<string>();
            var removed = new List<string>();
            for (int i = 0; i < next.Layers.Count; i++)
            {
                if (index >= 0 && index != i) continue;
                var layer = next.Layers[i];
                if (split != null && !layer.SplitSegments.Remove(split.Occurrence))
                    layer.SplitSegments.Add(split.Occurrence);
                Conversion result = Conversion.Apply(layer);
                if (result.Unsupported.Count > 0)
                    issues.Add(layer.Name + " · 第 " + string.Join("、", result.Unsupported.Take(12).Select(f => f + 1)) + " 帧");
                removed.AddRange(result.Detached.Select(d => layer.Name + "-" + d.Label));
            }
            if (issues.Count != 0)
                throw new InvalidDataException("以下位置包含语义未识别的原画符号。转记已停止。\n" + string.Join("\n", issues));
            if (removed.Count > 0 && MessageBox.Show(this,
                removed.Count + " 张已有制作记录的画张无法可靠对应。继续时会保留原记录，可在统计中处理。\n" +
                string.Join("、", removed.Take(12)), "检查画张身份", MessageBoxButtons.OKCancel,
                MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.OK) return;
            history.Commit(next);
            RefreshData();
            hint.Text = split == null ? "转记完成" :
                "已更新第 " + (split.Start + 1) + "–" + (split.End + 1) + " 帧循环区段";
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

        private HashSet<string> SelectedDrawings()
        {
            var ids = new HashSet<string>();
            if (inDrawingView)
            {
                foreach (DataGridViewCell cell in drawingGrid.SelectedCells)
                {
                    var entry = EntryAt(cell.RowIndex, cell.ColumnIndex);
                    if (entry != null) ids.Add(entry.Id);
                }
                return ids;
            }
            foreach (var cell in Selected())
            {
                if (!IsDouga(cell.Item2))
                {
                    var layer = Current.Layers[LayerIndex(cell.Item2)];
                    var distinct = layer.DrawingAtFrame(cell.Item1);
                    if (distinct != null && Symbols.IsDrawing(layer.Cell(cell.Item1, false))) ids.Add(distinct.Id);
                    continue;
                }
                var exposure = Current.Layers[LayerIndex(cell.Item2)].ExposureAtFrame(cell.Item1);
                if (exposure.DrawingId != null) ids.Add(exposure.DrawingId);
            }
            return ids;
        }

        private void UpdateDrawings(Action<Drawing> action, string message)
        {
            grid.EndEdit();
            var ids = SelectedDrawings();
            if (ids.Count == 0)
            {
                hint.Text = "请先选择动画栏中的画张。";
                return;
            }
            Commit(next => {
                foreach (var drawing in next.Layers.SelectMany(l => l.Drawings.Values))
                    if (ids.Contains(drawing.Id)) action(drawing);
            }, message + " " + ids.Count + " 张", preserveCatalog: true);
        }

        private void PopulateAssignments(ToolStripItemCollection items)
        {
            items.Clear();
            foreach (Person person in Current.People)
            {
                Person selected = person;
                Add(items, selected.Name, () => UpdateDrawings(d => d.Assignee = selected.Id, "已分配"));
            }
            Add(items, "取消分配", () => UpdateDrawings(d => d.Assignee = null, "已取消分配"));
            items.Add(new ToolStripSeparator());
            Add(items, "管理人员…", ManagePeople);
        }

        private void MarkComplete(bool complete)
        {
            UpdateDrawings(d => d.Complete = complete, complete ? "已标记完成" : "已取消完成");
        }
    }
}
