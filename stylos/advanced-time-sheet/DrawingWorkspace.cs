using System;
using System.Collections.Generic;
using System.Drawing;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private readonly TimelineGrid drawingGrid = new TimelineGrid();
        private TimelineGrid drawingSummary, summaryUnassigned;
        private TimelineGrid personLayers, personTotals;
        private Control summarySurface;
        private ScrollableGridPage personPage;
        private Sheet summarySheet;
        private ScrollableGridPage drawingPage, summaryPage;
        private readonly ToolStripButton timelineTab = new ToolStripButton("摄影表");
        private readonly ToolStripButton drawingTab = new ToolStripButton("画张清单");
        private readonly ToolStripButton summaryToggle = new ToolStripButton("统计");
        private ToolStripButton convertButton;

        private readonly FlowLayoutPanel fillStrip = new MetalPanel(false), locationStrip = new MetalPanel(false);
        private readonly FlowLayoutPanel keyFillStrip = new MetalPanel(false), animationFillStrip = new MetalPanel(false);
        private readonly AquaNumber fillStart = Number(1, Sheet.MaxFrames, 1, 64), keyStart = Number(1, Sheet.MaxFrames, 1, 64);
        private readonly AquaNumber fillCount = Number(0, Sheet.MaxFrames, 3, 49);
        private readonly AquaNumber fillFirst = Number(1, 99999999, 1, 54), fillLast = Number(1, 99999999, 6, 54);
        private readonly AquaNumber fillLoops = Number(1, Sheet.MaxFrames, 1, 48);
        private readonly AquaChoice keyBeatChoice = BeatsChoice(), animationBeatChoice = BeatsChoice();
        private readonly AquaChoice incrementChoice = new AquaChoice(73, "+1", "+2", "其他…");
        private readonly AquaCheck helpKeys = new AquaCheck { Text = "我来帮你填原画", AutoSize = true, ForeColor = Ink };
        private readonly Label fillPreview = new Label(), keyPreview = new Label(), locationText = new Label(), locationCount = new Label();
        private readonly Button previousUse = new AquaButton("↑", 29), nextUse = new AquaButton("↓", 29);
        private readonly Button closeLocation = new AquaButton("×", 29);
        private int customKeyBeats, customAnimationBeats, customIncrement;
        private DrawingEntry navigation;
        private int navigationLayer;
        private bool locationDismissed;
        private bool inDrawingView;
        private DrawingCatalog catalog;
        private Sheet catalogSheet;
        private Font drawingBold;
        private Point? drawingDragOrigin;
        private Point drawingDragEnd;
        private string locationId;
        private int locationIndex;
        private int suggestedStart = 1;

        private DrawingCatalog Catalog
        {
            get
            {
                if (catalogSheet != Current)
                {
                    catalog = new DrawingCatalog(Current);
                    catalogSheet = Current;
                }
                return catalog;
            }
        }

        private Control CreateWorkspace()
        {
            var grids = new Panel { Dock = DockStyle.Fill, Margin = Padding.Empty };
            grids.Controls.Add(CreateTimelineSurface());
            ConfigureDrawingGrid();
            drawingPage = new ScrollableGridPage(drawingGrid);
            drawingPage.Hide();
            grids.Controls.Add(drawingPage);
            drawingGrid.CellBorderStyle = DataGridViewCellBorderStyle.Single;
            EnableEmptyRows(drawingGrid);
            drawingSummary = ReadOnlyTable(DrawingCounts.Headings.Take(DrawingCounts.Headings.Length - 1).ToArray());
            drawingSummary.Margin = Padding.Empty;
            drawingSummary.BackgroundColor = Color.White;
            drawingSummary.Height = 145;
            drawingSummary.Dock = DockStyle.Top;
            drawingSummary.TabStop = false;
            drawingSummary.BorderStyle = BorderStyle.None;
            drawingSummary.GridColor = Border;
            drawingSummary.CellBorderStyle = DataGridViewCellBorderStyle.Single;
            EnableEmptyRows(drawingSummary);
            drawingSummary.EnableHeadersVisualStyles = false;
            drawingSummary.ColumnHeadersDefaultCellStyle.BackColor = Pale;
            drawingSummary.ColumnHeadersDefaultCellStyle.ForeColor = Ink;
            drawingSummary.ColumnHeadersDefaultCellStyle.SelectionBackColor = Pale;
            drawingSummary.ColumnHeadersDefaultCellStyle.SelectionForeColor = Ink;
            drawingSummary.DefaultCellStyle.BackColor = Color.White;
            drawingSummary.DefaultCellStyle.ForeColor = Ink;
            drawingSummary.DefaultCellStyle.SelectionBackColor = Color.White;
            drawingSummary.DefaultCellStyle.SelectionForeColor = Ink;
            foreach (DataGridViewColumn column in drawingSummary.Columns)
            {
                column.SortMode = DataGridViewColumnSortMode.NotSortable;
                column.MinimumWidth = 105;
            }
            var layerColumn = drawingSummary.Columns[0];
            layerColumn.AutoSizeMode = DataGridViewAutoSizeColumnMode.None;
            layerColumn.Width = layerColumn.MinimumWidth;
            layerColumn.Frozen = true;
            summaryPage = new ScrollableGridPage(drawingSummary);
            summarySurface = CreateSummarySurface();
            summarySurface.Hide();
            grids.Controls.Add(summarySurface);

            timelineTab.Checked = true;
            timelineTab.Click += delegate { ShowPage(false, false); };
            drawingTab.Click += delegate { ShowPage(true, false); };
            summaryToggle.Click += delegate { ShowPage(true, true); };
            return grids;
        }

        private static void EnableEmptyRows(TimelineGrid table)
        {
            table.Paint += PaintEmptyRows;
            // DataGridView can scroll existing pixels instead of repainting them.
            // The decorative rows are outside the grid's own row collection.
            EventHandler repaint = delegate {
                var area = EmptyRowsBounds(table);
                if (!area.IsEmpty) table.Invalidate(area);
            };
            table.Scroll += (sender, args) => repaint(sender, args);
            table.SizeChanged += repaint;
            table.ColumnWidthChanged += (sender, args) => repaint(sender, args);
        }

        private static Rectangle EmptyRowsBounds(DataGridView table)
        {
            int top = table.ColumnHeadersHeight;
            if (table.RowCount != 0)
            {
                var last = table.GetRowDisplayRectangle(table.RowCount-1,false);
                if (last.IsEmpty) return Rectangle.Empty;
                top = last.Bottom;
            }
            int bottom = table.ClientSize.Height;
            foreach (var bar in table.Controls.OfType<HScrollBar>())
                if (bar.Visible) bottom = Math.Min(bottom,bar.Top);
            return top < bottom ? Rectangle.FromLTRB(0, top, table.ClientSize.Width, bottom) : Rectangle.Empty;
        }

        private static void PaintEmptyRows(object sender, PaintEventArgs e)
        {
            var table = (DataGridView)sender;
            Rectangle area = EmptyRowsBounds(table);
            if (!area.IntersectsWith(e.ClipRectangle)) return;
            using (var background = new SolidBrush(table.BackgroundColor))
                e.Graphics.FillRectangle(background, area);

            var frozen = table.Columns.GetLastColumn(DataGridViewElementStates.Visible |
                DataGridViewElementStates.Frozen, DataGridViewElementStates.None);
            int frozenRight = frozen == null ? 0 : table.GetCellDisplayRectangle(frozen.Index, -1, true).Right;
            using (var pen = new Pen(table.GridColor))
            {
                for (int y = area.Top + table.RowTemplate.Height - 1; y < area.Bottom; y += table.RowTemplate.Height)
                    e.Graphics.DrawLine(pen, area.Left, y, area.Right - 1, y);
                foreach (DataGridViewColumn column in table.Columns)
                {
                    if (!column.Visible) continue;
                    var bounds = table.GetCellDisplayRectangle(column.Index, -1, false);
                    int edge = bounds.Right - 1;
                    if (bounds.Width > 0 && edge >= (column.Frozen ? area.Left : frozenRight) && edge < area.Right)
                        e.Graphics.DrawLine(pen, edge, area.Top, edge, area.Bottom - 1);
                }
            }
        }

        private Control CreateWorkspaceTools()
        {
            var layout = new MetalPanel { FlowDirection = FlowDirection.TopDown, AutoSize = true,
                WrapContents = false, Dock = DockStyle.Fill, Margin = Padding.Empty, BackColor = Color.White };
            foreach (var strip in new[] { fillStrip, keyFillStrip, animationFillStrip, locationStrip })
            {
                strip.AutoSize = true;
                strip.WrapContents = false;
                strip.Margin = Padding.Empty;
            }
            fillStrip.FlowDirection = FlowDirection.LeftToRight;
            pencil.Segment = 1; loopMode.Segment = 2;
            pencil.Margin = new Padding(0,0,0,0);
            previousUse.Image = IconImage("arrow-up"); nextUse.Image = IconImage("arrow-down"); closeLocation.Image = IconImage("x");
            pencil.Image = IconImage("pencil");
            loopMode.Image = IconImage("infinity");
            pencil.AccessibleName = "批量填原画";
            loopMode.AccessibleName = "循环";
            toolTips.SetToolTip(loopMode,"循环编号或重复选区"); toolTips.SetToolTip(pencil,"批量填原画");
            pencil.Click += delegate { SetLoop(false); };
            loopMode.Click += delegate { SetLoop(true); };
            var modes = new MetalPanel(false) { Margin = new Padding(0,0,11,0),
                AutoSize = true, WrapContents = false };
            loopMode.Margin = Padding.Empty;
            modes.Controls.Add(pencil);
            modes.Controls.Add(loopMode);
            fillStrip.Controls.Add(modes);
            fillStrip.Padding = new Padding(12, 3, 8, 3);

            keyFillStrip.Controls.Add(Field("中割", fillCount));
            keyFillStrip.Controls.Add(Caption("张"));
            keyFillStrip.Controls.Add(keyBeatChoice);
            keyBeatChoice.Margin = new Padding(6,0,14,0);
            helpKeys.Margin = new Padding(0,0,12,0);
            helpKeys.MinimumSize = new Size(0, AquaMetrics.ControlHeight);
            incrementChoice.Margin = new Padding(0,0,14,0);


            keyFillStrip.Controls.Add(helpKeys);
            keyFillStrip.Controls.Add(incrementChoice);
            SetWorkspaceLabel(keyPreview);
            AddFillButton(keyFillStrip);


            animationFillStrip.Controls.Add(Field("编号", fillFirst));
            animationFillStrip.Controls.Add(Field("至", fillLast));
            animationFillStrip.Controls.Add(Field("起始帧", fillStart));
            animationFillStrip.Controls.Add(animationBeatChoice);
            animationFillStrip.Controls.Add(Field("循环", fillLoops));
            AddFillButton(animationFillStrip);
            SetWorkspaceLabel(fillPreview);
            animationFillStrip.Controls.Add(fillPreview);
            fillStrip.Controls.Add(keyFillStrip);
            fillStrip.Controls.Add(animationFillStrip);

            locationStrip.Padding = new Padding(12, 3, 0, 3);
            SetWorkspaceLabel(locationText);
            locationText.AutoEllipsis = true;
            locationText.MaximumSize = new Size(520, 0);
            locationStrip.Controls.Add(locationText);
            locationStrip.Controls.Add(previousUse);
            locationStrip.Controls.Add(locationCount);
            locationStrip.Controls.Add(nextUse);
            locationStrip.Controls.Add(closeLocation);
            SetWorkspaceLabel(locationCount);
            previousUse.AccessibleName = "上一个曝光位置";
            nextUse.AccessibleName = "下一个曝光位置";
            closeLocation.AccessibleName = "关闭曝光导航";
            previousUse.Click += delegate { ChangeUse(-1); };
            nextUse.Click += delegate { ChangeUse(1); };
            closeLocation.Click += delegate { navigation = null; locationDismissed = true; UpdateLocation(); };
            layout.Controls.Add(fillStrip);
            layout.Controls.Add(locationStrip);
            locationStrip.Hide();

            keyBeatChoice.SelectedIndex = Preference("KeyBeat", 0, 4);
            animationBeatChoice.SelectedIndex = Preference("AnimationBeat", 2, 4);
            incrementChoice.SelectedIndex = Preference("KeyIncrement", 0, 2);
            customKeyBeats = Preference("CustomKeyBeat", 4, Sheet.MaxFrames, 1);
            customAnimationBeats = Preference("CustomAnimationBeat", 4, Sheet.MaxFrames, 1);
            customIncrement = Preference("CustomIncrement", 3, 99999999, 1);
            helpKeys.Checked = Preference("HelpKey", 0, 1) != 0;
            fillCount.Value = Preference("MidCount", 3, Sheet.MaxFrames);
            fillFirst.Value = Preference("FirstNumber", 1, 99999999, 1);
            fillLast.Value = Preference("LastNumber", 6, 99999999, 1);
            fillLoops.Value = Preference("Loops", 1, Sheet.MaxFrames, 1);

            foreach (var input in new[] { fillStart, keyStart, fillCount, fillFirst, fillLast, fillLoops })
                input.TextChanged += delegate { UpdateFillPreview(); };
            keyBeatChoice.SelectionChangeCommitted += delegate {
                ChooseCustom(keyBeatChoice, 4, ref customKeyBeats, "自定原画拍数");
                if (keyStart.Value == suggestedStart) UpdateFillAnchor();
                else UpdateFillPreview();
                SaveFillPreferences(false);
                BeginInvoke(new Action(() => { var field = looping ? fillLoops : fillCount; field.Focus(); field.Select(0, field.Text.Length); }));
            };
            animationBeatChoice.SelectionChangeCommitted += delegate {
                ChooseCustom(animationBeatChoice, 4, ref customAnimationBeats, "自定动画拍数");
                UpdateFillPreview();
                SaveFillPreferences(false);
                BeginInvoke(new Action(() => { var field = looping ? fillLoops : fillCount; field.Focus(); field.Select(0, field.Text.Length); }));
            };
            incrementChoice.SelectionChangeCommitted += delegate {
                ChooseCustom(incrementChoice, 2, ref customIncrement, "自定原画编号增量");
                SaveFillPreferences(false);
                UpdateFillPreview();
            };
            helpKeys.CheckedChanged += delegate {
                SavePreference("HelpKey", helpKeys.Checked ? 1 : 0);
                UpdateFillPreview();
            };
            grid.CurrentCellChanged += delegate { UpdateFillAnchor(); };
            grid.SelectionChanged += delegate { if (looping && !layingOut) { UpdateRepeatControls(); UpdateFillPreview(); } };
            drawingGrid.SelectionChanged += delegate { UpdateCompletion(); };
            return layout;
        }

        private static Label Caption(string text)
        {
            return new MetalLabel { Text = text, AutoSize = true, ForeColor = Ink, Margin = new Padding(0, 0, AquaMetrics.Space, 0),
                MinimumSize = new Size(0, AquaMetrics.ControlHeight), TextAlign = ContentAlignment.MiddleLeft };
        }

        private void AddFillButton(Control row)
        {
            var button = new AquaButton("", 48) { Image = IconImage("list-end"), AccessibleName = "填入摄影表（Enter）" };
            toolTips.SetToolTip(button, button.AccessibleName);
            button.Click += delegate { RunAction(() => ApplyQuickFill()); };
            row.Controls.Add(button);
        }

        private void ChooseCustom(AquaChoice choice, int customIndex, ref int value, string title)
        {
            if (choice.SelectedIndex != customIndex) return;
            var answer = Ask(title, new[] { title }, new[] { Symbols.Number(value) });
            int next;
            if (answer != null && int.TryParse(answer[0], out next) && next >= 1 &&
                next <= (customIndex == 2 ? 99999999 : Sheet.MaxFrames)) value = next;
            else choice.SelectedIndex = Preference(choice == keyBeatChoice ? "KeyBeat" :
                choice == animationBeatChoice ? "AnimationBeat" : "KeyIncrement", 0, customIndex);
            choice.Items[customIndex] = (customIndex == 2 ? "+" : "拍") + value + " · 其他…";
        }

        private void SaveFillPreferences(bool numbers)
        {
            SavePreference("KeyBeat", keyBeatChoice.SelectedIndex);
            SavePreference("AnimationBeat", animationBeatChoice.SelectedIndex);
            SavePreference("KeyIncrement", incrementChoice.SelectedIndex);
            SavePreference("CustomKeyBeat", customKeyBeats);
            SavePreference("CustomAnimationBeat", customAnimationBeats);
            SavePreference("CustomIncrement", customIncrement);
            if (!numbers) return;
            SavePreference("MidCount", (int)fillCount.Value);
            SavePreference("FirstNumber", (int)fillFirst.Value);
            SavePreference("LastNumber", (int)fillLast.Value);
            SavePreference("Loops", (int)fillLoops.Value);
        }

        private void SetWorkspaceLabel(Label label)
        {
            label.AutoSize = true;
            label.ForeColor = Muted;
            label.Margin = new Padding(6, 5, 6, 0);
        }

        private static AquaNumber Number(int min, int max, int value, int width)
        {
            return new AquaNumber { Minimum = min, Maximum = max, Value = value, Width = width,
                BackColor = Color.White, ForeColor = Ink, Margin = Padding.Empty };
        }

        private static Control Field(string text, AquaNumber value)
        {
            var column = new MetalPanel(false) { AutoSize = true, WrapContents = false, Margin = new Padding(0, 0, 6, 0) };
            value.AccessibleName = text;
            column.Controls.Add(Caption(text));
            column.Controls.Add(value);
            return column;
        }

        private static int Input(AquaNumber field)
        {
            int value;
            if (!int.TryParse(field.Text, NumberStyles.Integer, CultureInfo.CurrentCulture, out value) ||
                value < field.Minimum || value > field.Maximum)
                throw new InvalidOperationException("请检查「" + field.AccessibleName + "」的数值。");
            return value;
        }

        private int Beats(bool animation, int frame, Layer layer)
        {
            int mode = (animation ? animationBeatChoice : keyBeatChoice).SelectedIndex;
            return mode == 0 ? QuickFill.AutomaticBeats(layer, frame, animation)
                : mode == 4 ? (animation ? customAnimationBeats : customKeyBeats) : Math.Max(1, mode);
        }

        private void UpdateFillAnchor()
        {
            var cell = grid.CurrentCell;
            if (cell == null || cell.ColumnIndex >= Current.Layers.Count * 2) return;
            bool animation = IsDouga(cell.ColumnIndex);
            if (animation || lastAnimation) looping = animation;
            lastAnimation = animation;
            UpdateModes(animation);
            fillStart.Value = cell.RowIndex + 1;
            var layer = Current.Layers[LayerIndex(cell.ColumnIndex)];
            if (!animation)
            {
                int start = cell.RowIndex + 1;
                if (Symbols.IsDrawing(layer.Cell(cell.RowIndex, false)))
                    start += Beats(false, cell.RowIndex, layer);
                suggestedStart = Math.Min(Sheet.MaxFrames, start);
                keyStart.Value = suggestedStart;
            }
            UpdateFillPreview();
        }

        private QuickFill GetFill()
        {
            if (grid.CurrentCell == null) throw new InvalidOperationException("请先选择要填充的图层。");
            var cell = grid.CurrentCell;
            bool animation = IsDouga(cell.ColumnIndex);
            var layer = Current.Layers[LayerIndex(cell.ColumnIndex)];
            int start = Input(looping ? fillStart : keyStart) - 1;
            int beats = Beats(animation, animation ? start : Math.Min(start, cell.RowIndex), layer);
            if (looping)
            {
                int first, last;
                if (SelectedSpan(out first, out last))
                    return QuickFill.Repeat(layer, animation, first, last, Input(fillLoops));
                int beatMode = animationBeatChoice.SelectedIndex;
                int step = beatMode == 0 ? QuickFill.AutomaticBeats(layer, start, animation) :
                    beatMode == 4 ? customAnimationBeats : beatMode;
                return QuickFill.Numbers(start, Input(fillFirst), Input(fillLast), step, Input(fillLoops), animation);
            }
            if (!helpKeys.Checked) return QuickFill.Inbetweens(start, Input(fillCount), beats);
            string prior = "";
            foreach (int cue in layer.PreviousKeyCues(Math.Min(start - 1, cell.RowIndex)))
            {
                string text = Symbols.Normalize(layer.Cell(cue, false));
                if (Symbols.IsInbetween(text) || Symbols.IsHold(text)) continue;
                prior = text;
                break;
            }
            int choice = incrementChoice.SelectedIndex;
            return QuickFill.ContinueKey(start, Input(fillCount), beats, prior, choice == 2 ? customIncrement : choice + 1);
        }

        private void UpdateFillPreview()
        {
            if (grid.CurrentCell == null || grid.CurrentCell.ColumnIndex >= Current.Layers.Count * 2) return;
            bool animation = IsDouga(grid.CurrentCell.ColumnIndex);
            Label preview = looping ? fillPreview : keyPreview;
            (looping ? keyPreview : fillPreview).Text = "";
            try
            {
                var plan = GetFill();
                preview.Text = plan.Required > Current.Frames && Current.Native != null
                    ? "超过原生总帧数" : "占 " + plan.Length + " 帧" +
                        (plan.ContinuesKey ? " · 下张原画第 " + (plan.Next + 1) + " 帧" : "");
            }
            catch (Exception ex) when (ex is InvalidOperationException || ex is System.IO.InvalidDataException)
            {
                preview.Text = helpKeys.Checked && !animation ? "选择起始原画并检查参数" : "检查参数";
            }
        }

        private bool ApplyQuickFill()
        {
            return ApplyQuickFill((plan, collisions) => Prompt(this,
                "从第 " + (plan.Start + 1) + " 帧填充时会改动 " + collisions + " 格已有数据。继续吗？",
                "确认填充", MessageBoxButtons.OKCancel, MessageBoxIcon.Warning,
                MessageBoxDefaultButton.Button2) == DialogResult.OK);
        }

        private bool ApplyQuickFill(Func<QuickFill, int, bool> confirm)
        {
            grid.EndEdit();
            var plan = GetFill();
            int column = grid.CurrentCell.ColumnIndex;
            int layer = LayerIndex(column);
            if (plan.Required > Current.Frames && Current.Native != null)
                throw new InvalidOperationException("填充会超过原生摄影表的总帧数。");
            int collisions = plan.Conflicts(Current.Layers[layer]).Length;
            if (collisions != 0 && !confirm(plan, collisions)) return false;
            Sheet next = Current.CopyLayer(layer);
            plan.Apply(next, layer, collisions != 0);
            history.Commit(next);
            SaveFillPreferences(true);
            RefreshData();
            grid.CurrentCell = grid[column, Math.Min(plan.Next, Current.Frames - 1)];
            UpdateFillAnchor();
            if (looping) fillStart.Value = Math.Min(Sheet.MaxFrames, plan.Next + 1);
            if (plan.ContinuesKey)
            {
                fillCount.Focus();
                fillCount.Select(0, fillCount.Text.Length);
            }
            else grid.Focus();
            hint.Text = plan.ContinuesKey ? "已续填原画 · 输入下组中割张数后按 Enter" : "已填充 " + plan.Length + " 帧";
            return true;
        }

        private void ConfigureDrawingGrid()
        {
            drawingBold = new Font(Font, FontStyle.Bold);
            FormClosed += delegate { drawingBold.Dispose(); };
            drawingGrid.Dock = DockStyle.Fill;
            drawingGrid.Margin = Padding.Empty;
            drawingGrid.BackgroundColor = Color.White;
            drawingGrid.GridColor = Border;
            drawingGrid.BorderStyle = BorderStyle.None;
            drawingGrid.ReadOnly = true;
            drawingGrid.VirtualMode = true;
            drawingGrid.RowHeadersVisible = false;
            drawingGrid.AllowUserToAddRows = drawingGrid.AllowUserToDeleteRows = drawingGrid.AllowUserToResizeRows = false;
            drawingGrid.SelectionMode = DataGridViewSelectionMode.ColumnHeaderSelect;
            drawingGrid.MultiSelect = true;
            drawingGrid.RowTemplate.Height = 26;
            drawingGrid.EnableHeadersVisualStyles = false;
            drawingGrid.ColumnHeadersDefaultCellStyle.BackColor = Pale;
            drawingGrid.ColumnHeadersDefaultCellStyle.ForeColor = Ink;
            drawingGrid.ColumnHeadersDefaultCellStyle.SelectionBackColor = AquaPaint.Selection;
            drawingGrid.ColumnHeadersDefaultCellStyle.SelectionForeColor = Ink;
            drawingGrid.ColumnHeadersDefaultCellStyle.Alignment = DataGridViewContentAlignment.MiddleCenter;
            drawingGrid.DefaultCellStyle = grid.DefaultCellStyle.Clone();
            drawingGrid.CellValueNeeded += (sender, e) => {
                var entry = EntryAt(e.RowIndex, e.ColumnIndex);
                e.Value = entry == null ? "" : Current.Layers[e.ColumnIndex].Drawings[entry.Id].Label;
            };
            drawingGrid.CellFormatting += (sender, e) => {
                var theme = dark ? AquaTheme.Dark : AquaTheme.Light;
                e.CellStyle.BackColor = theme.Paper;
                e.CellStyle.ForeColor = theme.Text;
                var entry = EntryAt(e.RowIndex, e.ColumnIndex);
                if (entry == null) return;
                if (entry.Role == DrawingRole.Key) e.CellStyle.Font = drawingBold;
                if (entry.Role == DrawingRole.Key && keyFont != null) e.CellStyle.Font = keyFont;
                if (focusMode)
                {
                    bool mine = focusWork.Contains(entry.Id);
                    e.CellStyle.BackColor = mine ? AquaTheme.Dark.Pending : AquaTheme.Dark.Paper;
                    e.CellStyle.ForeColor = mine ?
                        (entry.Role == DrawingRole.Inbetween ? AquaTheme.Dark.InbetweenText : AquaTheme.Dark.PendingText) :
                        AquaTheme.Dark.Muted;
                    return;
                }
                Color? owner = DrawingColor(Current.Layers[e.ColumnIndex].Drawings[entry.Id]);
                if (owner.HasValue) e.CellStyle.BackColor = Tint(owner.Value);
                if (entry.Role == DrawingRole.Inbetween) e.CellStyle.ForeColor = theme.InbetweenText;
            };
            drawingGrid.CellPainting += (sender, e) => {
                var entry = EntryAt(e.RowIndex, e.ColumnIndex);
                if (entry == null) return;
                Drawing drawing = Current.Layers[e.ColumnIndex].Drawings[entry.Id];
                bool focus = drawingGrid.CurrentCellAddress == new Point(e.ColumnIndex, e.RowIndex);
                bool onLightTable = HasLightReference(e.ColumnIndex, true, drawing.NativeLabel ?? drawing.Label);
                if (!drawing.Complete && drawing.Assignee == null && !focus && !onLightTable) return;
                e.Paint(e.ClipBounds, e.PaintParts);
                PaintDrawingState(e, drawing);
                if (onLightTable) PaintLightMarker(e);
                if (focus) PaintGridFocus(e.Graphics, e.CellBounds);
                e.Handled = true;
            };
            drawingGrid.CellToolTipTextNeeded += (sender, e) => {
                var entry = EntryAt(e.RowIndex, e.ColumnIndex);
                if (entry == null) return;
                var drawing = Current.Layers[e.ColumnIndex].Drawings[entry.Id];
                Person person;
                string name = drawing.Assignee != null && people.TryGetValue(drawing.Assignee, out person) ? person.Name : "未分配";
                e.ToolTipText = EntryInfo(entry, e.ColumnIndex, 0) + "\n" + name +
                    (drawing.Complete ? " · 已完成" : " · 未完成") +
                    (HasLightReference(e.ColumnIndex, true, drawing.NativeLabel ?? drawing.Label) ? "\n已加入透光台" : "");
            };
            drawingGrid.CurrentCellChanged += (sender, e) => UpdateLocation();
            drawingGrid.CellMouseDown += (sender, e) => {
                RememberLightClick(listLightClicks, e);
                if (EntryAt(e.RowIndex, e.ColumnIndex) == null) return;
                if (e.Button == MouseButtons.Left && (ModifierKeys & (Keys.Control | Keys.Shift)) == Keys.None)
                    drawingDragEnd = (drawingDragOrigin = new Point(e.ColumnIndex, e.RowIndex)).Value;
                if (e.Button == MouseButtons.Right && drawingGrid.CurrentCell != drawingGrid[e.ColumnIndex, e.RowIndex])
                {
                    bool selected = drawingGrid[e.ColumnIndex, e.RowIndex].Selected;
                    var keep = selected ? drawingGrid.SelectedCells.Cast<DataGridViewCell>().ToArray() : new DataGridViewCell[0];
                    drawingGrid.CurrentCell = drawingGrid[e.ColumnIndex, e.RowIndex];
                    foreach (var cell in keep) cell.Selected = true;
                }
            };
            drawingGrid.MouseMove += (sender, e) => {
                if (!drawingDragOrigin.HasValue || e.Button != MouseButtons.Left) return;
                var hit = drawingGrid.HitTest(e.X, e.Y);
                if (hit.Type != DataGridViewHitTestType.Cell) return;
                Point end = new Point(hit.ColumnIndex, hit.RowIndex);
                if (end == drawingDragEnd) return;
                drawingDragEnd = end;
                SelectRectangle(drawingGrid, drawingDragOrigin.Value, end);
            };
            drawingGrid.MouseUp += (sender, e) => drawingDragOrigin = null;
            drawingGrid.CellDoubleClick += (sender, e) => RunAction(() => {
                var entry = EntryAt(e.RowIndex, e.ColumnIndex);
                if (entry != null)
                {
                    var layer = Current.Layers[e.ColumnIndex];
                    var drawing = layer.Drawings[entry.Id];
                    OpenDrawing(layer, true, drawing.NativeLabel ?? drawing.Label);
                }
            });
            var menu = new ContextMenuStrip();
            menu.Renderer = new AquaMenu();
            var goToScore = AddItem("前往律表", GoToExposure);
            menu.Items.Add(goToScore);
            menu.Items.Add(CreateLightTableMenu(() => ListLightSelection(),
                () => LightBatch(drawingGrid, listLightClicks, point => ListLightSelection(point), ListLightSelection())));
            menu.Items.Add(new ToolStripSeparator());
            var assign = new ToolStripMenuItem("分配人员") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            menu.Items.Add(assign);
            Add(menu.Items, "标记完成", () => MarkComplete(true));
            Add(menu.Items, "取消完成", () => MarkComplete(false));
            menu.Opening += delegate {
                goToScore.Enabled = CurrentEntry() != null;
                PopulateAssignments(assign.DropDownItems);
            };
            menu.Items.Add(new ToolStripSeparator());
            Add(menu.Items, "前往本层第一张画", () => LocateLayerFirst(true));
            drawingGrid.ContextMenuStrip = menu;

        }

        private DrawingEntry EntryAt(int row, int column)
        {
            if (row < 0 || column < 0 || column >= Current.Layers.Count || !inDrawingView) return null;
            var entries = DisplayedEntries(column);
            return row < entries.Length ? entries[row] : null;
        }

        private DrawingEntry CurrentEntry()
        {
            var cell = drawingGrid.CurrentCell;
            return cell == null ? null : EntryAt(cell.RowIndex, cell.ColumnIndex);
        }

        private void RefreshDrawingGrid()
        {
            if (!inDrawingView) return;
            int cols = Current.Layers.Count;
            UpdateDisplayedDrawings();
            int rows = visibleDrawings.Max(entries => entries.Length);
            if (drawingGrid.ColumnCount != cols)
            {
                drawingGrid.Columns.Clear();
                for (int i = 0; i < cols; i++)
                    drawingGrid.Columns.Add(new DataGridViewTextBoxColumn { Width = 115,
                        SortMode = DataGridViewColumnSortMode.NotSortable });
            }
            if (drawingGrid.RowCount != rows) drawingGrid.RowCount = rows;
            for (int col = 0; col < cols; col++)
            {
                drawingGrid.Columns[col].HeaderText = Current.Layers[col].Name + " · " + visibleDrawings[col].Length + " 张";
                drawingGrid.Columns[col].Visible = !hiddenLayers.Contains(Current.Layers[col].Name);
            }
            var layerOrder = Enumerable.Range(0, cols).OrderByDescending(col => focusMode &&
                focusOrder.Contains(Current.Layers[col].Name)).ToArray();
            for (int i = 0; i < layerOrder.Length; i++) drawingGrid.Columns[layerOrder[i]].DisplayIndex = i;
            drawingGrid.Invalidate();
            drawingPage.UpdateViewport();
            RefreshDrawingSummary();
            UpdateLocation();
        }

        private void RefreshDrawingSummary()
        {
            summarySurface.Visible = inDrawingView && summaryToggle.Checked;
            if (!summarySurface.Visible) return;
            summarySurface.BringToFront();
            if (summarySheet == Current) return;
            drawingSummary.Rows.Clear();
            summaryUnassigned.Rows.Clear();
            foreach (var row in Catalog.CountRows(Current).Skip(1))
            {
                drawingSummary.Rows.Add(row.Take(row.Length - 1).ToArray());
                summaryUnassigned.Rows.Add(row.Last());
            }
            summaryPage.UpdateViewport();
            RefreshPersonSummary();
            summarySheet = Current;
        }

        private Control CreateSummarySurface()
        {
            var surface = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Margin = Padding.Empty };
            surface.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            surface.RowStyles.Add(new RowStyle(SizeType.Percent, 55));
            surface.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            surface.RowStyles.Add(new RowStyle(SizeType.Percent, 45));
            var upper = new Panel { Dock = DockStyle.Fill, Margin = Padding.Empty, BackColor = Pale };
            summaryUnassigned = ReadOnlyTable("未分配");
            summaryUnassigned.EnableHeadersVisualStyles = false;
            summaryUnassigned.BorderStyle = BorderStyle.None;
            summaryUnassigned.ScrollBars = ScrollBars.None;
            summaryUnassigned.Dock = DockStyle.Top;
            var unassignedRail = new Panel { Dock = DockStyle.Right, Width = 105, BackColor = Pale };
            unassignedRail.Controls.Add(summaryUnassigned);
            summaryUnassigned.ColumnHeadersHeightSizeMode = DataGridViewColumnHeadersHeightSizeMode.DisableResizing;
            EnableEmptyRows(summaryUnassigned);
            upper.Controls.Add(summaryPage);
            upper.Controls.Add(unassignedRail);
            Action align = () => {
                summaryUnassigned.Height = drawingSummary.Height;
                summaryUnassigned.ColumnHeadersHeight = drawingSummary.ColumnHeadersHeight;
                summaryUnassigned.RowTemplate.Height = drawingSummary.RowTemplate.Height;
                foreach (DataGridViewRow row in summaryUnassigned.Rows) row.Height = drawingSummary.RowTemplate.Height;
                int top = drawingSummary.FirstDisplayedScrollingRowIndex;
                if (top >= 0 && top < summaryUnassigned.RowCount &&
                    summaryUnassigned.FirstDisplayedScrollingRowIndex != top) summaryUnassigned.FirstDisplayedScrollingRowIndex = top;
            };
            drawingSummary.SizeChanged += (_, __) => align();
            drawingSummary.ColumnHeadersHeightChanged += (_, __) => align();
            drawingSummary.Scroll += (_, __) => align();
            summaryUnassigned.RowsAdded += (_, __) => align();
            surface.Controls.Add(upper, 0, 0);
            surface.Controls.Add(new Label { Text = "人员分工", AutoSize = true, Margin = new Padding(9, 5, 0, 4), ForeColor = Ink }, 0, 1);
            var bottom = new Panel { Dock = DockStyle.Fill, Margin = Padding.Empty, BackColor = Pale };
            personLayers = ReadOnlyTable();
            personTotals = ReadOnlyTable("合计", "已完成", "未完成");
            foreach (var table in new[] { personLayers, personTotals })
            {
                table.BorderStyle = BorderStyle.None;
                table.CellBorderStyle = DataGridViewCellBorderStyle.Single;
                table.EnableHeadersVisualStyles = false;
                table.ColumnHeadersDefaultCellStyle.BackColor = Pale;
                table.ColumnHeadersDefaultCellStyle.SelectionBackColor = Pale;
                table.ColumnHeadersDefaultCellStyle.SelectionForeColor = Ink;
                table.DefaultCellStyle.SelectionBackColor = Color.FromArgb(237, 245, 250);
                table.DefaultCellStyle.SelectionForeColor = Ink;
                table.ColumnHeadersHeight = drawingSummary.ColumnHeadersHeight;
                foreach (DataGridViewColumn column in table.Columns) column.SortMode = DataGridViewColumnSortMode.NotSortable;
                EnableEmptyRows(table);
            }
            personLayers.CellPainting += (sender, e) => {
                if (e.RowIndex < 0 || e.ColumnIndex != 0 || !(personLayers[0, e.RowIndex].Tag is Color)) return;
                e.Paint(e.ClipBounds, DataGridViewPaintParts.All);
                using (var brush = new SolidBrush((Color)personLayers[0, e.RowIndex].Tag))
                    e.Graphics.FillEllipse(brush, e.CellBounds.Left + 6, e.CellBounds.Top + (e.CellBounds.Height - 7) / 2, 7, 7);
                e.Handled = true;
            };
            personLayers.CellDoubleClick += (_, e) => {
                if (e.RowIndex < 0 || e.ColumnIndex != 0 || e.RowIndex >= Current.People.Count) return;
                LocatePerson(Current.People[e.RowIndex].Id);
            };
            personTotals.ScrollBars = ScrollBars.None;
            personTotals.Dock = DockStyle.Top;
            var totalsRail = new Panel { Dock = DockStyle.Right, Width = 190, BackColor = Pale };
            totalsRail.Controls.Add(personTotals);
            personPage = new ScrollableGridPage(personLayers);
            bottom.Controls.Add(personPage);
            bottom.Controls.Add(totalsRail);
            personLayers.SizeChanged += delegate { personTotals.Height = personLayers.Height; };
            personLayers.Scroll += delegate {
                int row = personLayers.FirstDisplayedScrollingRowIndex;
                if (row >= 0 && row < personTotals.RowCount) personTotals.FirstDisplayedScrollingRowIndex = row;
            };
            surface.Controls.Add(bottom, 0, 2);
            return surface;
        }

        private void RefreshPersonSummary()
        {
            personLayers.Rows.Clear();
            personTotals.Rows.Clear();
            personLayers.Columns.Clear();
            personLayers.Columns.Add(new DataGridViewTextBoxColumn {
                HeaderText = "人员", Width = 110, Frozen = true, AutoSizeMode = DataGridViewAutoSizeColumnMode.None,
                SortMode = DataGridViewColumnSortMode.NotSortable
            });
            foreach (var layer in Current.Layers)
                personLayers.Columns.Add(new DataGridViewTextBoxColumn {
                    HeaderText = layer.Name, MinimumWidth = 110, SortMode = DataGridViewColumnSortMode.NotSortable
                });
            var assignmentsByLayer = Current.Layers.Select((layer, index) =>
                Catalog.Layers[index].Entries.Select(entry => layer.Drawings[entry.Id])
                    .ToLookup(drawing => drawing.Assignee ?? "")).ToArray();
            foreach (var person in Current.People.Concat(new Person[] { null }))
            {
                string id = person == null ? null : person.Id;
                var cells = new[] { person == null ? "未分配" : person.Name }.ToList();
                int total = 0, done = 0;
                foreach (var assignments in assignmentsByLayer)
                {
                    var drawings = assignments[id ?? ""];
                    cells.Add(FormatAssignmentRanges(drawings.Select(drawing => drawing.Label)));
                    total += drawings.Count();
                    done += drawings.Count(drawing => drawing.Complete);
                }
                int row = personLayers.Rows.Add(cells.ToArray());
                if (person != null)
                {
                    personLayers[0, row].Tag = ColorTranslator.FromHtml(person.Color);
                    personLayers[0, row].Style.Padding = new Padding(14, 0, 0, 0);
                }
                for (int col = 1; col < cells.Count; col++)
                {
                    var layer = Current.Layers[col - 1];
                    var entries = Catalog.Layers[col - 1].Entries.Where(entry => layer.Drawings[entry.Id].Assignee == id).ToArray();
                    int keys = entries.Count(entry => entry.Role == DrawingRole.Key);
                    int mids = entries.Count(entry => entry.Role == DrawingRole.Inbetween);
                    int other = entries.Length - keys - mids;
                    personLayers[col, row].ToolTipText = cells[col] + "\r\n原画 " + keys + " 张 · 中割 " + mids +
                        " 张 · 共 " + entries.Length + " 张" + (other == 0 ? "" : " · 未分类 " + other + " 张");
                }
                personTotals.Rows.Add(total, done, total - done);
            }
            personPage.UpdateViewport();
        }

        internal static string FormatAssignmentRanges(IEnumerable<string> labels)
        {
            var parts = new List<string>();
            int first = 0, last = 0;
            foreach (string label in labels)
            {
                int number;
                bool plain = int.TryParse(label, NumberStyles.None, CultureInfo.InvariantCulture, out number) &&
                    number > 0 && Symbols.Number(number) == label;
                if (plain && first > 0 && (long)number == (long)last + 1) { last = number; continue; }
                if (first > 0) parts.Add(first == last ? Symbols.Number(first) : first + "–" + last);
                first = last = plain ? number : 0;
                if (!plain) parts.Add(label);
            }
            if (first > 0) parts.Add(first == last ? Symbols.Number(first) : first + "–" + last);
            return parts.Count == 0 ? "—" : string.Join("、", parts);
        }

        private void SwitchDrawingView(bool drawing, bool focusFromFrame = true)
        {
            if (inDrawingView == drawing) return;
            summaryToggle.Checked = false;
            grid.EndEdit();
            inDrawingView = drawing;
            drawingTab.Checked = drawing;
            timelineTab.Checked = !drawing;
            convertButton.Enabled = !drawing && !viewOnly;
            timelineSurface.Visible = !drawing;
            drawingPage.Visible = drawing;
            fillStrip.Visible = !drawing;
            if (drawing) { navigation = null; locationDismissed = false; }
            if (drawing)
            {
                RefreshDrawingGrid();
                if (focusFromFrame) LocateDrawing(false);
                drawingGrid.Focus();
            }
            else
            {
                RefreshDrawingSummary();
                grid.Focus();
                UpdateFillAnchor();
            }
            UpdateLocation();
        }

        private void LocateDrawing(bool requireMatch)
        {
            var cell = grid.CurrentCell;
            if (cell == null) return;
            int layerIndex = LayerIndex(cell.ColumnIndex);
            var layer = Current.Layers[layerIndex];
            string id = IsDouga(cell.ColumnIndex) ? layer.ExposureAtFrame(cell.RowIndex).DrawingId :
                layer.DrawingAtFrame(cell.RowIndex)?.Id;
            int row;
            if (id == null || !Catalog.Layers[layerIndex].RowById.TryGetValue(id, out row))
            {
                if (requireMatch) throw new InvalidOperationException("当前帧没有可定位的画张。");
                return;
            }
            SwitchDrawingView(true, false);
            if (!SelectListDrawing(layerIndex, id)) { hint.Text = "当前筛选下未显示该画张"; return; }
            var entry = CurrentEntry();
            locationIndex = Math.Max(0, entry.Starts.FindLastIndex(frame => frame <= cell.RowIndex));
            UpdateLocation();
        }

        private void GoToExposure()
        {
            var entry = CurrentEntry();
            if (entry == null) return;
            int layer = drawingGrid.CurrentCell.ColumnIndex;
            int frame = entry.Starts[locationIndex];
            string label = Current.Layers[layer].Drawings[entry.Id].Label;
            SwitchDrawingView(false);
            navigation = entry;
            navigationLayer = layer;
            locationDismissed = false;
            GoToCell(layer + Current.Layers.Count, frame);
            grid.ClearSelection();
            grid.CurrentCell.Selected = true;
            grid.FirstDisplayedScrollingRowIndex = frame;
            grid.Focus();
            UpdateLocation();
            ShowLocationFeedback(Current.Layers[layer].Name + " 层 · " + label + " · 第 " + (frame + 1) + " 帧");
        }

        private async void ShowLocationFeedback(string message)
        {
            hint.Text = message;
            await Task.Delay(1800);
            if (!IsDisposed && hint.Text == message) hint.Text = "";
        }

        private void LocateLayerFirst(bool inList)
        {
            int column = inList ? (drawingGrid.CurrentCell?.ColumnIndex ?? 0) : (grid.CurrentCell?.ColumnIndex ?? 0);
            int index = inList ? column : LayerIndex(column);
            var first = Catalog.Layers[index].Entries.OrderBy(d => d.Starts[0]).FirstOrDefault();
            if (first == null) { hint.Text = "本层暂无动画画张"; return; }
            if (inList)
            {
                if (!SelectListDrawing(index, first.Id)) hint.Text = "当前筛选下未显示该画张";
                locationIndex = 0;
                UpdateLocation();
            }
            else
            {
                GoToCell(index + Current.Layers.Count, first.Starts[0]);
                grid.FirstDisplayedScrollingRowIndex = first.Starts[0];
                ShowLocationFeedback(Current.Layers[index].Name + " 层 · 第一张画");
            }
        }

        private void ChangeUse(int delta)
        {
            var entry = inDrawingView ? CurrentEntry() : navigation;
            if (entry == null) return;
            locationIndex = (locationIndex + delta + entry.Starts.Count) % entry.Starts.Count;
            if (!inDrawingView)
            {
                int frame = entry.Starts[locationIndex];
                GoToCell(navigationLayer + Current.Layers.Count, frame);
                grid.ClearSelection();
                grid.CurrentCell.Selected = true;
                grid.FirstDisplayedScrollingRowIndex = frame;
                grid.Focus();
            }
            UpdateLocation();
        }

        private void UpdateLocation()
        {
            var entry = inDrawingView ? CurrentEntry() : navigation;
            if (inDrawingView)
            {
                string id = entry?.Id;
                if (locationId != id) { locationId = id; locationIndex = 0; locationDismissed = false; }
            }
            bool multiple = !locationDismissed && entry != null && entry.Starts.Count > 1;
            locationStrip.Visible = !summaryToggle.Checked && (inDrawingView || multiple);
            previousUse.Visible = nextUse.Visible = closeLocation.Visible = locationCount.Visible = multiple;
            if (entry == null) { locationText.Text = "选择画张可查看曝光位置"; return; }
            locationIndex = Math.Min(locationIndex, entry.Starts.Count - 1);
            locationCount.Text = (locationIndex + 1) + " / " + entry.Starts.Count;
            locationText.Text = EntryInfo(entry, inDrawingView ? drawingGrid.CurrentCell.ColumnIndex : navigationLayer, locationIndex);
        }

        private string EntryInfo(DrawingEntry entry, int column, int index)
        {
            var layer = Current.Layers[column];
            string source = entry.Sources.Count == 0 ? "" : " · 原画 " + string.Join("、", entry.Sources);
            return layer.Name + "-" + layer.Drawings[entry.Id].Label + " · " + entry.RoleText + source +
                " · 第 " + (entry.Starts[index] + 1) + " 帧";
        }
    }
}
