using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private bool lightOriginal, trackOriginal, lightBusy, lightQueryPending;
        private Action queuedOriginal;
        private int lightSession;
        private const int LightCanvasClosed = 0x8041;
        private readonly Timer lightRefresh = new Timer { Interval = 600 };
        private readonly HashSet<string> lightPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        private readonly Dictionary<Tuple<string, bool>, HashSet<string>> lightLabels =
            new Dictionary<Tuple<string, bool>, HashSet<string>>();
        private readonly List<Point> scoreLightClicks = new List<Point>(), listLightClicks = new List<Point>();
        private string lightOwnedPath;
        private event Action LightSnapshotChanged;

        private bool FollowingLightOriginal => lightOriginal && trackOriginal;

        private void InitializeLightTable()
        {
            lightRefresh.Tick += (_, __) => RefreshLightSnapshot();
            Shown += (_, __) => lightRefresh.Start();
            Disposed += (_, __) => lightRefresh.Dispose();
        }

        private void ResetLightOriginal()
        {
            lightSession++;
            lightOriginal = false;
            queuedOriginal = null;
        }

        private void ClearLightSnapshot()
        {
            if (lightPaths.Count == 0 && lightOwnedPath == null) return;
            lightPaths.Clear();
            lightLabels.Clear();
            lightOwnedPath = null;
            InvalidateLightMarkers();
        }

        private void InvalidateLightMarkers()
        {
            grid.Invalidate();
            drawingGrid.Invalidate();
            LightSnapshotChanged?.Invoke();
        }

        private async void RefreshLightSnapshot()
        {
            if (lightBusy || lightQueryPending || !IsHandleCreated || !Visible ||
                WindowState == FormWindowState.Minimized || recentSurface != null) return;
            string score = Current.Native?.Target;
            var owner = LiveStylosWindow();
            if (score == null || owner == IntPtr.Zero) return;
            var sender = Handle;
            lightQueryPending = true;
            try { await Task.Run(() => NativeBridge.QueryLightTable(score, owner, sender)); }
            finally { lightQueryPending = false; }
        }

        private void ApplyLightSnapshot(string snapshot)
        {
            var lines = snapshot.Split('\n');
            string score = Current.Native?.Target;
            if (score == null || recentSurface != null ||
                !string.Equals(score, lines[0], StringComparison.OrdinalIgnoreCase)) return;
            var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            string owned = null;
            foreach (string line in lines.Skip(1))
            {
                if (line.Length < 3 || line[1] != '|') continue;
                string path = line.Substring(2);
                paths.Add(path);
                if (line[0] == 'T') owned = path;
            }
            bool pathsChanged = !lightPaths.SetEquals(paths);
            if (!pathsChanged && string.Equals(owned, lightOwnedPath, StringComparison.OrdinalIgnoreCase)) return;
            lightOwnedPath = owned;
            if (pathsChanged)
            {
                lightPaths.Clear();
                lightPaths.UnionWith(paths);
                lightLabels.Clear();
                foreach (var layer in Current.Layers)
                    foreach (bool animation in new[] { false, true })
                        try {
                            lightLabels[Tuple.Create(layer.Name, animation)] =
                                NativeBridge.LightTableLabels(score, layer.Name, animation, paths);
                        }
                        catch (InvalidDataException) {}
                        catch (IOException) {}
                        catch (UnauthorizedAccessException) {}
                        catch (ArgumentException) {}
            }
            InvalidateLightMarkers();
        }

        private bool HasLightReference(int index, bool animation, string label)
        {
            if (lightPaths.Count == 0 || string.IsNullOrEmpty(label) || index < 0 || index >= Current.Layers.Count)
                return false;
            var layer = Current.Layers[index];
            if (!animation && (layer.References.TryGetValue(label, out var path) ||
                layer.References.TryGetValue(Symbols.ReferenceSource(label), out path)))
                return path != null && lightPaths.Contains(path);

            return lightLabels.TryGetValue(Tuple.Create(layer.Name, animation), out var labels) &&
                labels.Contains(Symbols.Normalize(label));
        }

        private bool HasScoreLightReference(int row, int column)
        {
            if (lightPaths.Count == 0) return false;
            int index = LayerIndex(column);
            var layer = Current.Layers[index];
            if (!IsDouga(column)) return HasLightReference(index, false, layer.Cell(row, false));
            if (!Symbols.IsDrawing(layer.Cell(row, true))) return false;
            var drawing = DisplayDrawing(row, column);
            return drawing != null && HasLightReference(index, true, drawing.NativeLabel ?? drawing.Label);
        }

        private void PaintLightMarker(DataGridViewCellPaintingEventArgs e)
        {
            var bounds = e.CellBounds;
            float scale = e.Graphics.DpiX / 96f;
            int size = Math.Max(1, (int)Math.Round(14 * scale));
            int left = bounds.Left + (int)Math.Round(8 * scale);
            int gap = (int)Math.Round(3 * scale);
            if (bounds.Height < size + 2 || left + size + gap > bounds.Left + bounds.Width / 2) return;
            var text = Convert.ToString(e.FormattedValue) ?? "";
            if (text.Length != 0)
            {
                int width = TextRenderer.MeasureText(e.Graphics, text, e.CellStyle.Font, Size.Empty,
                    TextFormatFlags.SingleLine | TextFormatFlags.NoPadding).Width;
                if (left + size + gap > bounds.Left + (bounds.Width - width) / 2) return;
            }
            string icon = dark ? "lightbulb-lit" : "lightbulb-on-light";
            e.Graphics.DrawImage(IconImage(icon), left, bounds.Top + (bounds.Height - size) / 2, size, size);
        }

        private static void RememberLightClick(List<Point> clicks, DataGridViewCellMouseEventArgs e)
        {
            if (e.Button != MouseButtons.Left) return;
            if ((Control.ModifierKeys & Keys.Control) == 0) clicks.Clear();
            if (e.RowIndex < 0 || e.ColumnIndex < 0) return;
            var point = new Point(e.ColumnIndex, e.RowIndex);
            clicks.Remove(point);
            clicks.Add(point);
        }

        private static Tuple<int, bool, string>[] LightBatch(DataGridView view, List<Point> clicks,
            Func<Point, Tuple<int, bool, string>> at, Tuple<int, bool, string> selected)
        {
            if (selected == null) return Array.Empty<Tuple<int, bool, string>>();
            var cells = view.SelectedCells.Cast<DataGridViewCell>()
                .Select(cell => new Point(cell.ColumnIndex, cell.RowIndex)).ToArray();
            return cells.Length <= 1 ? new[] { selected } :
                clicks.Where(cells.Contains).Concat(cells.OrderBy(cell => cell.Y).ThenBy(cell => cell.X))
                    .Distinct().Select(at).Where(target => target != null).Distinct().ToArray();
        }

        private string LightOriginalPath(Tuple<int, bool, string> target)
        {
            if (Current.Native == null || target == null || !target.Item2) return null;
            string label = OriginalSource(target.Item1, target.Item3);
            if (label == null) return null;
            try { return NativeBridge.ResolveDrawingFile(Current, Current.Layers[target.Item1], false, label, projectPath); }
            catch (InvalidDataException) { return null; }
            catch (IOException) { return null; }
            catch (UnauthorizedAccessException) { return null; }
        }

        private ToolStripMenuItem CreateLightTableMenu(Func<Tuple<int, bool, string>> selection,
            Func<Tuple<int, bool, string>[]> batch)
        {
            var menu = new ToolStripMenuItem("透光台") {
                DropDown = new ToolStripDropDownMenu { Renderer = new AquaMenu() }
            };
            var add = AddItem("加入当前画张", () => AddLightBatch(batch()));
            var separator = new ToolStripSeparator();
            var original = AddItem("透原画", () => {
                var target = selection();
                if (target == null) return;
                string path = LightOriginalPath(target);
                if (path != null && lightPaths.Contains(path))
                {
                    if (string.Equals(path, lightOwnedPath, StringComparison.OrdinalIgnoreCase))
                        AddLightReference(target.Item1, false, OriginalSource(target.Item1, target.Item3), true, remove: true);
                }
                else AddOriginalReference(target.Item1, target.Item3, true);
            });
            var follow = AddItem("跟踪原画", () => {
                trackOriginal = !trackOriginal;
                SavePreference("TrackLightOriginal", trackOriginal ? 1 : 0);
                if (!trackOriginal) queuedOriginal = null;
            });
            menu.DropDownItems.AddRange(new ToolStripItem[] { add, separator, original, follow });
            Action updateState = () => {
                var target = selection();
                bool animation = target != null && target.Item2;
                var targets = batch();
                add.Text = targets.Length > 1 ? "加入所选画张" : animation ? "加入当前动画张" : "加入当前原画";
                add.Enabled = Current.Native != null && targets.Length != 0 && !lightBusy;
                separator.Visible = original.Visible = follow.Visible = animation;
                string path = LightOriginalPath(target);
                original.Checked = path != null && lightPaths.Contains(path);
                bool owned = string.Equals(path, lightOwnedPath, StringComparison.OrdinalIgnoreCase);
                original.Enabled = path != null && !lightBusy && (!original.Checked || owned);
                follow.Checked = trackOriginal;
                follow.Enabled = !lightBusy;
            };
            menu.DropDownOpening += (_, __) => {
                updateState();
                LightSnapshotChanged -= updateState;
                LightSnapshotChanged += updateState;
                RefreshLightSnapshot();
            };
            menu.DropDownClosed += (_, __) => LightSnapshotChanged -= updateState;
            menu.Disposed += (_, __) => LightSnapshotChanged -= updateState;
            return menu;
        }

        private Tuple<int, bool, string> LightSelection(Point? location)
        {
            var cell = location.HasValue ? grid[location.Value.X, location.Value.Y] : grid.CurrentCell;
            if (cell == null) return null;
            int index = LayerIndex(cell.ColumnIndex);
            var layer = Current.Layers[index];
            if (IsDouga(cell.ColumnIndex))
            {
                string id = layer.ExposureAtFrame(cell.RowIndex).DrawingId;
                return id == null ? null : Tuple.Create(index, true, id);
            }
            string label = layer.Cell(cell.RowIndex, false);
            return Symbols.IsDrawing(label) ? Tuple.Create(index, false, label) : null;
        }

        private Tuple<int, bool, string> ListLightSelection(Point? location = null)
        {
            var point = location ?? drawingGrid.CurrentCellAddress;
            var entry = EntryAt(point.Y, point.X);
            return entry == null ? null : Tuple.Create(point.X, true, entry.Id);
        }

        private string OriginalSource(int layer, string id)
        {
            if (layer < 0 || layer >= Current.Layers.Count) return null;
            var list = Catalog.Layers[layer];
            if (!list.RowById.TryGetValue(id, out int row)) return null;
            var sources = list.Entries[row].Sources;
            return sources.Count == 1 ? sources.First() : null;
        }

        private void AddOriginalReference(int layer, string id, bool explicitAction)
        {
            string source = OriginalSource(layer, id);
            if (source == null) return;
            if (lightBusy)
            {
                if (!explicitAction)
                {
                    int epoch = projectEpoch;
                    queuedOriginal = () => {
                        if (FollowingLightOriginal && projectEpoch == epoch) AddOriginalReference(layer, id, false);
                    };
                }
                return;
            }
            AddLightReference(layer, false, source, true, explicitAction);
        }

        private void AddLightReference(int index, bool animation, string source, bool tracking, bool explicitAction = true,
            bool remove = false)
        {
            RunLightUpdate(new[] { Tuple.Create(index, animation, source) }, tracking, explicitAction, remove);
        }

        private void AddLightBatch(Tuple<int, bool, string>[] targets)
        {
            RunLightUpdate(targets, false, true, false);
        }

        private async void RunLightUpdate(Tuple<int, bool, string>[] targets, bool tracking, bool explicitAction, bool remove)
        {
            if (lightBusy || targets.Length == 0 || Current.Native == null) return;
            lightBusy = true;
            int epoch = projectEpoch, session = lightSession;
            try
            {
                var files = new List<Tuple<int, bool, string, string>>();
                var distinct = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                foreach (var target in targets)
                {
                    var layer = Current.Layers[target.Item1];
                    string source = target.Item3;
                    if (target.Item2)
                    {
                        if (!layer.Drawings.TryGetValue(source, out var drawing)) continue;
                        source = drawing.NativeLabel ?? drawing.Label;
                    }
                    string file = NativeBridge.ResolveDrawingFile(Current, layer, target.Item2, source, projectPath);
                    if (distinct.Add(file))
                        files.Add(Tuple.Create(target.Item1, target.Item2, source, file));
                }
                if (files.Count == 0) return;
                int[] opacity = new int[files.Count];
                if (!tracking && files.Count == 2 && !files[0].Item2 && !files[1].Item2 &&
                    files[0].Item1 == files[1].Item1 &&
                    !lightPaths.Contains(files[0].Item4) && !lightPaths.Contains(files[1].Item4) &&
                    int.TryParse(Symbols.Normalize(files[0].Item3), out int first) &&
                    int.TryParse(Symbols.Normalize(files[1].Item3), out int second) && first != second)
                {
                    opacity[0] = first < second ? 30 : 50;
                    opacity[1] = first < second ? 50 : 30;
                }
                string score = Current.Native.Target;
                var owner = LiveStylosWindow();
                var sender = Handle;
                var host = await Task.Run(() => {
                    for (int i = 0; i < files.Count; i++)
                    {
                        var target = NativeBridge.UpdateLightTable(files[i].Item4, score, owner, sender, tracking, explicitAction,
                            () => IsDisposed || epoch != projectEpoch || session != lightSession ||
                                tracking && !explicitAction && !FollowingLightOriginal, opacity[i], remove);
                        if (target == IntPtr.Zero) return IntPtr.Zero;
                        owner = target;
                    }
                    return owner;
                });
                if (IsDisposed || epoch != projectEpoch || session != lightSession || host == IntPtr.Zero) return;
                if (LiveStylosWindow() == IntPtr.Zero) AttachToStylos(host);
                if (remove) ResetLightOriginal();
                else if (tracking && explicitAction) lightOriginal = true;
                if (explicitAction) hint.Text = remove ? "已从透光台移除对应原画" :
                    tracking ? "已将对应原画加入透光台" : "已加入透光台";
            }
            catch (Exception error) when (error is IOException || error is InvalidDataException ||
                error is UnauthorizedAccessException || error is InvalidOperationException || error is ArgumentException)
            {
                if (explicitAction && !IsDisposed && epoch == projectEpoch) RunAction(() => { throw error; });
            }
            finally
            {
                lightBusy = false;
                RefreshLightSnapshot();
                var pending = queuedOriginal;
                queuedOriginal = null;
                pending?.Invoke();
            }
        }
    }
}
