using System;
using System.Collections.Generic;
using System.Drawing;
using System.Globalization;
using System.Linq;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private bool viewOnly;
        private bool frameSearchScope;
        private bool secondLines = true;
        private readonly HashSet<string> hiddenLayers = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        private readonly List<ToolStripItem> editingCommands = new List<ToolStripItem>();
        private Control durationEditing;
        private AquaButton modeButton;
        private FlowLayoutPanel searchBar;
        private AquaChoice searchMode;
        private AquaButton searchLayer;
        private TextBox searchTerm;
        private Label searchPosition;
        private AquaButton previousMatch, nextMatch;
        private ContextMenuStrip searchLayers;
        private readonly List<int> searchMatches = new List<int>();
        private int searchLayerIndex, searchIndex;
        private int zoom = 100;
        private Font timingFont, keyFont;
        private bool refreshingSearch;

        private static bool SameTiming(Sheet left, Sheet right)
        {
            if (left.Frames != right.Frames || left.Fps != right.Fps || left.Layers.Count != right.Layers.Count) return false;
            return left.Layers.Zip(right.Layers, (a, b) => a.Name == b.Name &&
                a.Genga.SequenceEqual(b.Genga) && a.Douga.SequenceEqual(b.Douga) &&
                a.DrawingAt.Count == b.DrawingAt.Count &&
                a.DrawingAt.All(cue => b.DrawingAt.ContainsKey(cue.Key) && b.DrawingAt[cue.Key] == cue.Value))
                .All(match => match);
        }

        private Control CreateModeButton()
        {
            modeButton = new AquaButton("编辑／阅览", 58, true) { Bondi = true, Margin = new Padding(2, 0, 9, 1) };
            modeButton.AccessibleName = "编辑／阅览";
            modeButton.Text = "编辑";
            toolTips.SetToolTip(modeButton, "当前为编辑模式，点击切换到阅览");
            modeButton.Click += delegate { SetViewMode(!viewOnly); };
            return modeButton;
        }

        private void SetViewMode(bool readOnly)
        {
            grid.EndEdit();
            viewOnly = readOnly;
            grid.ReadOnly = readOnly;
            modeButton.primary = !readOnly;
            modeButton.Text = readOnly ? "阅览" : "编辑";
            toolTips.SetToolTip(modeButton, readOnly ? "当前为阅览模式，点击切换到编辑" : "当前为编辑模式，点击切换到阅览");
            foreach (var item in editingCommands) item.Enabled = !readOnly;
            durationEditing.Enabled = !readOnly;
            fillStrip.Enabled = !readOnly;
            UpdateHeader(false);
            hint.Text = readOnly ? "阅览模式 · 摄影表已锁定" : "编辑模式";
        }

        private ToolStripDropDownButton CreateEditMenu()
        {
            var menu = new ToolStripDropDownButton("编辑") { ShowDropDownArrow = false };
            Add(menu.DropDownItems, "撤销", () => ChangeHistory(false), Keys.Control | Keys.Z);
            Add(menu.DropDownItems, "重做", () => ChangeHistory(true), Keys.Control | Keys.Shift | Keys.Z);
            menu.DropDownItems.Add(new ToolStripSeparator());
            Add(menu.DropDownItems, "复制", () => CopySelection(false), Keys.Control | Keys.C);
            Add(menu.DropDownItems, "粘贴", Paste, Keys.Control | Keys.V);
            editingCommands.Add(menu.DropDownItems[4]);
            Add(menu.DropDownItems, "全选", () => (inDrawingView ? drawingGrid : grid).SelectAll(), Keys.Control | Keys.A);
            Add(menu.DropDownItems, "查找…", ShowFind, Keys.Control | Keys.F);
            return menu;
        }

        private ToolStripDropDownButton CreateDisplayMenu()
        {
            var menu = new ToolStripDropDownButton("显示") { ShowDropDownArrow = false };
            var sizes = new ToolStripMenuItem("缩放") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            foreach (int size in new[] { 75, 90, 100, 110, 125, 150 })
            {
                int value = size;
                Add(sizes.DropDownItems, size == 100 ? "100%（默认）" : size + "%", () => SetZoom(value));
            }
            menu.DropDownItems.Add(sizes);
            var visibility = new ToolStripMenuItem("图层可见性…") { DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() } };
            visibility.DropDownOpening += delegate {
                visibility.DropDownItems.Clear();
                Add(visibility.DropDownItems, "全部显示", () => { hiddenLayers.Clear(); ApplyLayerVisibility(); });
                foreach (var layer in Current.Layers)
                {
                    string name = layer.Name;
                    Add(visibility.DropDownItems, name, () => {
                        if (!hiddenLayers.Remove(name) && Current.Layers.Count(l => !hiddenLayers.Contains(l.Name)) > 1)
                            hiddenLayers.Add(name);
                        ApplyLayerVisibility();
                    });
                    ((ToolStripMenuItem)visibility.DropDownItems[visibility.DropDownItems.Count - 1]).Checked = !hiddenLayers.Contains(name);
                }
            };
            menu.DropDownItems.Add(visibility);
            var seconds = new ToolStripMenuItem("秒数分隔线") { Checked = secondLines, CheckOnClick = true };
            seconds.CheckedChanged += delegate { secondLines = seconds.Checked; grid.Invalidate(); };
            menu.DropDownItems.Add(seconds);
            menu.DropDownItems.Add(new ToolStripSeparator());
            Add(menu.DropDownItems, "前往本层第一张画", () => LocateLayerFirst(inDrawingView));
            Add(menu.DropDownItems, "前往本层最后一张画", LocateLayerLast);
            ConfigureDisplayOptions(menu.DropDownItems);
            return menu;
        }

        private void LocateLayerLast()
        {
            int column = inDrawingView ? drawingGrid.CurrentCellAddress.X : grid.CurrentCellAddress.X;
            if (column < 0) return;
            int layer = inDrawingView ? column : LayerIndex(column);
            var entry = Catalog.Layers[layer].Entries.OrderByDescending(item => item.Starts.Last()).FirstOrDefault();
            if (entry == null) { hint.Text = "本层没有动画画张"; return; }
            if (inDrawingView)
                SelectListDrawing(layer, entry.Id);
            else GoToCell(column, entry.Starts.Last());
        }

        private void ApplyLayerVisibility()
        {
            LayoutBanks();
            if (inDrawingView) RefreshDrawingGrid();
        }

        private void SetZoom(int value)
        {
            if (value == zoom && timingFont != null) return;
            zoom = value;
            var oldTiming = timingFont;
            var oldKey = keyFont;
            timingFont = new Font(Font.FontFamily, Font.Size * zoom / 100f);
            keyFont = new Font(Font.FontFamily, Font.Size * zoom / 100f, FontStyle.Bold);
            foreach (var table in new[] { grid, drawingGrid, drawingSummary, summaryUnassigned, personLayers, personTotals })
            {
                table.DefaultCellStyle.Font = timingFont;
                table.ColumnHeadersDefaultCellStyle.Font = timingFont;
                table.ColumnHeadersHeight = timingFont.Height * (table == grid ? 2 : 1) + (table == grid ? 12 : 10);
                table.RowTemplate.Height = timingFont.Height + 8;
                if (table.VirtualMode && table.RowCount > 0) table.UpdateRowHeightInfo(0, true);
                else if (!table.VirtualMode) foreach (DataGridViewRow row in table.Rows) row.Height = table.RowTemplate.Height;
                table.Invalidate();
            }
            if (oldTiming != null) oldTiming.Dispose();
            if (oldKey != null) oldKey.Dispose();
            LayoutBanks();
            UpdateFrameScroll();
        }

        private void AddZoomWheel(TimelineGrid table)
        {
            table.ZoomWheel += (sender, eventArgs) => {
                if (eventArgs.Delta == 0) return;
                int[] sizes = { 75, 90, 100, 110, 125, 150 };
                int index = Array.IndexOf(sizes, zoom);
                SetZoom(sizes[Math.Max(0, Math.Min(sizes.Length - 1, index + Math.Sign(eventArgs.Delta)))]);
            };
            table.RowHeightInfoNeeded += (_, args) => {
                args.Height = table.RowTemplate.Height;
            };
        }

        private Control CreateSearchBar()
        {
            searchBar = new FlowLayoutPanel { AutoSize = true, Dock = DockStyle.Fill, BackColor = Pale,
                Padding = new Padding(9, 3, 8, 3), WrapContents = false, Visible = false };
            var glass = new Panel { Size = new Size(21, 22), Margin = new Padding(0, 2, 5, 0) };
            glass.Paint += (_, args) => {
                args.Graphics.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                using (var pen = new Pen(AquaTheme.For(glass).Text, 1.7f))
                {
                    args.Graphics.DrawEllipse(pen, 3, 4, 10, 10);
                    args.Graphics.DrawLine(pen, 12, 13, 17, 18);
                }
            };
            searchMode = new AquaChoice(100, "帧号", "原画编号", "动画编号", "画张编号");
            searchLayer = new AquaButton("A", 70);
            searchLayers = new ContextMenuStrip { Renderer = new AquaMenu() };
            searchBar.Disposed += delegate { searchLayers.Dispose(); };
            searchLayer.Click += delegate {
                searchLayers.Items.Clear();
                for (int i = 0; i < Current.Layers.Count; i++)
                {
                    int index = i;
                    Add(searchLayers.Items, Current.Layers[i].Name, () => { searchLayerIndex = index; RefreshFind(); });
                }
                searchLayers.Show(searchLayer, new Point(0, searchLayer.Height));
            };
            searchMode.SelectionChangeCommitted += delegate { RefreshFind(); };
            searchTerm = new TextBox { Width = 175, AccessibleName = "查找编号", Margin = new Padding(4, 3, 4, 0) };
            AquaTextMenu.Install(searchTerm);
            searchTerm.TextChanged += delegate { if (!refreshingSearch) RefreshFind(); };
            previousMatch = new AquaButton("↑", 28);
            nextMatch = new AquaButton("↓", 28);
            searchPosition = new Label { AutoSize = true, ForeColor = Ink, Margin = new Padding(4, 5, 4, 0) };
            previousMatch.Click += delegate { MoveFind(-1); };
            nextMatch.Click += delegate { MoveFind(1); };
            var close = new AquaButton("×", 30);
            close.Click += delegate { CloseFind(); };
            searchBar.Controls.AddRange(new Control[] { glass, searchMode, searchLayer, searchTerm,
                previousMatch, searchPosition, nextMatch, close });
            searchBar.Hide();
            return searchBar;
        }

        private void ShowFind()
        {
            if (summaryToggle.Checked || recentSurface != null) return;
            bool wasOpen = searchBar.Visible;
            if (!wasOpen)
            {
                int column = inDrawingView ? drawingGrid.CurrentCellAddress.X : grid.CurrentCellAddress.X;
                if (inDrawingView) searchMode.SelectedIndex = 3;
                else searchMode.SelectedIndex = frameSearchScope || column < 0 ? 0 : IsDouga(column) ? 2 : 1;
                searchLayerIndex = Math.Max(0, inDrawingView ? column : column < 0 ? 0 : LayerIndex(column));
                refreshingSearch = true;
                searchTerm.Clear();
                refreshingSearch = false;
                searchBar.Show();
                RefreshFind();
            }
            searchTerm.Focus();
            searchTerm.SelectAll();
        }

        private void CloseFind()
        {
            searchBar.Hide();
            if (inDrawingView) drawingGrid.Focus();
            else grid.Focus();
        }

        private void RefreshFind()
        {
            if (!searchBar.Visible) return;
            searchLayerIndex = Math.Max(0, Math.Min(searchLayerIndex, Current.Layers.Count - 1));
            searchLayer.Enabled = searchMode.SelectedIndex != 0;
            searchLayer.Text = Current.Layers[searchLayerIndex].Name;
            searchMatches.Clear();
            searchIndex = 0;
            string term = Symbols.Normalize(searchTerm.Text);
            var layer = Current.Layers[searchLayerIndex];
            if (term.Length != 0)
            {
                if (searchMode.SelectedIndex == 0)
                {
                    int frame;
                    if (int.TryParse(term, NumberStyles.None, CultureInfo.InvariantCulture, out frame) && frame > 0 && frame <= Current.Frames)
                        searchMatches.Add(frame - 1);
                }
                else if (searchMode.SelectedIndex == 1)
                {
                    string prior = null;
                    foreach (var cue in layer.Genga)
                    {
                        string value = Symbols.Normalize(cue.Value);
                        if (Symbols.IsHold(value)) continue;
                        if (value.Equals(term, StringComparison.OrdinalIgnoreCase) && value != prior) searchMatches.Add(cue.Key);
                        prior = value;
                    }
                }
                else
                {
                    var index = Catalog.Layers[searchLayerIndex];
                    var entries = searchMode.SelectedIndex == 3 ? DisplayedEntries(searchLayerIndex) : index.Entries;
                    for (int row = 0; row < entries.Length; row++)
                    {
                        var entry = entries[row];
                        if (!string.Equals(layer.Drawings[entry.Id].Label, term, StringComparison.OrdinalIgnoreCase)) continue;
                        if (searchMode.SelectedIndex == 3) searchMatches.Add(row);
                        else searchMatches.AddRange(entry.Starts);
                    }
                    searchMatches.Sort();
                }
            }
            UpdateFindPosition();
        }

        private void MoveFind(int delta)
        {
            if (searchMatches.Count == 0) return;
            searchIndex = (searchIndex + delta + searchMatches.Count) % searchMatches.Count;
            UpdateFindPosition();
        }

        private void UpdateFindPosition()
        {
            int count = searchMatches.Count;
            previousMatch.Enabled = nextMatch.Enabled = count > 1;
            searchPosition.Text = count == 0 ? (searchTerm.Text.Length == 0 ? "" : "无结果") : (searchIndex + 1) + "/" + count;
            if (count == 0) return;
            int value = searchMatches[searchIndex];
            if (searchMode.SelectedIndex == 3)
            {
                if (!inDrawingView || summaryToggle.Checked) ShowPage(true, false);
                hiddenLayers.Remove(Current.Layers[searchLayerIndex].Name);
                ApplyLayerVisibility();
                drawingGrid.ClearSelection();
                drawingGrid.CurrentCell = drawingGrid[searchLayerIndex, value];
                drawingGrid.CurrentCell.Selected = true;
            }
            else
            {
                if (inDrawingView) ShowPage(false, false);
                int column = searchMode.SelectedIndex == 0 ? Math.Max(0, grid.CurrentCellAddress.X) :
                    searchLayerIndex + (searchMode.SelectedIndex == 2 ? Current.Layers.Count : 0);
                hiddenLayers.Remove(Current.Layers[LayerIndex(column)].Name);
                LayoutBanks();
                grid.ClearSelection();
                GoToCell(column, value);
                grid.CurrentCell.Selected = true;
            }
            if (!searchTerm.Focused) searchTerm.Focus();
        }
    }
}
