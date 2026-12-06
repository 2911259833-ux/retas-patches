using System;
using System.Collections.Generic;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private void NewProject()
        {
            if (!ResolveUnsaved()) return;
            projectPath = null;
            history.Reset(Sheet.New());
            RefreshData(true);
            hint.Text = "";
        }

        private void BrowseProject()
        {
            if (!ResolveUnsaved()) return;
            string path = PickOpen("摄影表 (*.sxf;*.ats.json)|*.sxf;*.ats.json|STYLOS 摄影表 (*.sxf)|*.sxf|高级摄影表 (*.ats.json)|*.ats.json");
            if (path == null) return;
            if (path.EndsWith(".sxf", StringComparison.OrdinalIgnoreCase)) OpenSnapshot(NativeBridge.ReadSxf(path));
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
            Sheet loaded = Storage.Load(path);
            history.Reset(loaded);
            projectPath = path;
            RefreshData(true);
            hint.Text = Path.GetFileName(path);
        }

        private bool ResolveUnsaved()
        {
            grid.EndEdit();
            if (!history.Dirty) return true;
            var result = MessageBox.Show(this, "保存此镜头的修改？", "高级摄影表",
                MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
            if (result == DialogResult.No) return true;
            if (result != DialogResult.Yes) return false;
            bool success = false;
            RunAction(() => success = SaveProject(false));
            return success;
        }

        private bool SaveProject(bool saveAs)
        {
            grid.EndEdit();
            string path = projectPath;
            if (path == null || saveAs)
                path = PickSave("高级摄影表 JSON (*.ats.json)|*.ats.json", Current.Name, ".ats.json");
            if (path == null) return false;
            if (!path.EndsWith(".ats.json", StringComparison.OrdinalIgnoreCase))
                throw new IOException("请选择 .ats.json 文件。");
            Storage.Validate(Current);
            Storage.Save(path, Storage.Encode(Current));
            projectPath = path;
            history.MarkSaved();
            UpdateHeader(false);
            hint.Text = "已保存 " + Path.GetFileName(path);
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

        private string PickSave(string filter, string defaultName, string suffix)
        {
            foreach (char invalid in Path.GetInvalidFileNameChars()) defaultName = defaultName.Replace(invalid, '_');
            using (var dialog = new SaveFileDialog {
                Filter = filter, FileName = defaultName + suffix, AddExtension = false, OverwritePrompt = false
            })
            {
                if (dialog.ShowDialog(this) != DialogResult.OK) return null;
                string result = dialog.FileName;
                if (!result.EndsWith(suffix, StringComparison.OrdinalIgnoreCase)) result += suffix;
                if (File.Exists(result) && MessageBox.Show(this, "替换 " + Path.GetFileName(result) + "？",
                    "确认覆盖", MessageBoxButtons.OKCancel, MessageBoxIcon.Warning,
                    MessageBoxDefaultButton.Button2) != DialogResult.OK) return null;
                return result;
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

        private string[] Ask(string title, string[] labels, string[] values)
        {
            using (var form = Panel(title, 470, 117 + labels.Length * 44))
            {
                var rows = new TableLayoutPanel {
                    Dock = DockStyle.Fill, ColumnCount = 2, Padding = new Padding(14), RowCount = labels.Length + 1
                };
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
                rows.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
                form.Controls.Add(rows);
                var editors = new TextBox[labels.Length];
                for (int i = 0; i < labels.Length; i++)
                {
                    rows.RowStyles.Add(new RowStyle(SizeType.Absolute, 39));
                    rows.Controls.Add(new Label { Text = labels[i], AutoSize = true, Anchor = AnchorStyles.Left }, 0, i);
                    editors[i] = new TextBox { Text = values[i], Dock = DockStyle.Fill };
                    rows.Controls.Add(editors[i], 1, i);
                }
                var buttons = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.RightToLeft };
                var accept = new Button { Text = title == "修改帧率" ? "应用" : "确定", DialogResult = DialogResult.OK, AutoSize = true };
                var cancel = new Button { Text = "取消", DialogResult = DialogResult.Cancel, AutoSize = true };
                buttons.Controls.Add(accept);
                buttons.Controls.Add(cancel);
                rows.Controls.Add(buttons, 1, labels.Length);
                form.AcceptButton = accept;
                form.CancelButton = cancel;
                form.ActiveControl = editors[0];
                return form.ShowDialog(this) == DialogResult.OK ? editors.Select(t => t.Text.Trim()).ToArray() : null;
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
                MessageBox.Show(this, "缩短后将移除末尾的曝光。继续吗？", "确认缩短本卡时长",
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
                MessageBox.Show(this, "缩短后将移除末尾的曝光。画张资料会保留在项目中。继续吗？",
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
            if (Current.Layers.Count == Sheet.MaxLayers) throw new InvalidOperationException("已达到图层上限。");
            string nextName = Enumerable.Range(0, Sheet.MaxLayers).Select(i => i < 26
                ? ((char)('A' + i)).ToString() : "A" + (char)('A' + i - 26))
                .FirstOrDefault(n => !Current.Layers.Any(l => l.Name.Equals(n, StringComparison.OrdinalIgnoreCase)));
            string[] values = Ask("添加图层", new[] { "图层名称" }, new[] { nextName ?? "" });
            if (values == null) return;
            CheckLayerName(values[0], -1);
            Commit(next => next.Layers.Add(new Layer { Name = values[0] }), "已添加图层 " + values[0], true);
            GoToCell(Current.Layers.Count - 1, grid.CurrentCell.RowIndex);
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
            var button = new Button { Text = text, AutoSize = true };
            button.Click += delegate { action(); };
            bar.Controls.Add(button);
            return button;
        }

        private void ManagePeople()
        {
            using (var window = Panel("镜头人员", 470, 360))
            {
                var list = new ListBox { Dock = DockStyle.Fill, IntegralHeight = false, DrawMode = DrawMode.OwnerDrawFixed, ItemHeight = 29 };
                list.DrawItem += (s, e) =>
                {
                    if (e.Index < 0 || e.Index >= Current.People.Count) return;
                    var person = Current.People[e.Index];
                    e.DrawBackground();
                    using (var brush = new SolidBrush(ColorTranslator.FromHtml(person.Color)))
                        e.Graphics.FillRectangle(brush, e.Bounds.X + 12, e.Bounds.Y + 8, 12, 12);
                    TextRenderer.DrawText(e.Graphics, person.Name, Font,
                        new Rectangle(e.Bounds.X + 34, e.Bounds.Y, e.Bounds.Width - 34, e.Bounds.Height),
                        e.ForeColor, TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
                    e.DrawFocusRectangle();
                };
                Action refresh = () => {
                    int selection = list.SelectedIndex;
                    list.Items.Clear();
                    foreach (Person person in Current.People) list.Items.Add(person.Name);
                    if (list.Items.Count != 0) list.SelectedIndex = Math.Max(0, Math.Min(selection, list.Items.Count - 1));
                };
                var commands = new FlowLayoutPanel { Dock = DockStyle.Bottom, AutoSize = true, Padding = new Padding(8) };
                window.Controls.Add(list);
                window.Controls.Add(commands);
                FormButton(commands, "添加…", () => RunAction(() => { EditPerson(null); refresh(); }));
                FormButton(commands, "修改…", () => RunAction(() => {
                    if (list.SelectedIndex >= 0) EditPerson(Current.People[list.SelectedIndex]);
                    refresh();
                }));
                FormButton(commands, "移除", () => RunAction(() => {
                    if (list.SelectedIndex < 0) return;
                    Person person = Current.People[list.SelectedIndex];
                    Commit(next => next.RemovePerson(person.Id), "已移除 " + person.Name);
                    refresh();
                }));
                FormButton(commands, "关闭", window.Close);
                refresh();
                window.ShowDialog(this);
            }
        }

        private void EditPerson(Person person)
        {
            string name = person == null ? "" : person.Name;
            string[] values = Ask(person == null ? "添加人员" : "修改人员", new[] { "姓名" }, new[] { name });
            if (values == null) return;
            if (values[0].Length == 0) throw new InvalidDataException("人员姓名不能为空。");
            string[] palette = { "#4279B6", "#2C8468", "#B96243", "#8758AC", "#987513", "#227A91" };
            string color = person == null ? palette[Current.People.Count % palette.Length] : person.Color;
            using (var picker = new ColorDialog { Color = ColorTranslator.FromHtml(color), FullOpen = true })
            {
                if (picker.ShowDialog(this) != DialogResult.OK) return;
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
                SelectionMode = DataGridViewSelectionMode.FullRowSelect
            };
            foreach (string column in columns) table.Columns.Add(column, column);
            return table;
        }

        private void ShowQuickReference()
        {
            using (var form = Panel("操作速查", 680, 460))
            using (var topics = new TabControl { Dock = DockStyle.Fill })
            {
                var pages = new[] {
                    new[] { "摄影表右键",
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
                        "前往律表｜跳到所选画张在摄影表中的曝光首帧。\n" +
                        "上一个／下一个曝光位置｜在同一张画的多处曝光之间切换。\n" +
                        "前往本层第一张画｜选中清单中当前层的首张画。\n" +
                        "分配人员｜给选中的画张设置负责人，也可取消分配。\n" +
                        "标记完成／取消完成｜修改所选画张的制作状态。复用位置共享同一份状态。" },
                    new[] { "保存与同步",
                        "文件 → 保存｜保存 .ats.json 项目，包含摄影表、人员分配和完成状态。\n" +
                        "文件 → 打开｜打开 .ats.json 项目可继续编辑已有制作记录。直接打开 SXF 会重新载入原生摄影表。\n" +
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
                form.ShowDialog(this);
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
                };
                FormButton(commands, "转移到当前所选画张", () => RunAction(() => {
                    if (peopleTable.CurrentCell == null || selected.Count != 1)
                        throw new InvalidOperationException("请在表格中只选择一张目标动画画张，再打开统计。");
                    string sourceId = (string)peopleTable.Rows[peopleTable.CurrentCell.RowIndex].Cells[1].Value;
                    var entry = archived.Single(item => item.Item2.Id == sourceId);
                    Layer originalLayer = Current.Layers[entry.Item1];
                    Drawing target;
                    if (!originalLayer.Drawings.TryGetValue(selected.Single(), out target))
                        throw new InvalidOperationException("请选择原图层内的目标画张。");
                    if (target.Managed || MessageBox.Show(form, "将记录转移到 " + originalLayer.Name + "-" + target.Label + "？",
                        "确认画张身份", MessageBoxButtons.OKCancel, MessageBoxIcon.Question) != DialogResult.OK)
                    {
                        if (target.Managed) throw new InvalidOperationException("目标已有制作记录。请先核对现有归属和状态。");
                        return;
                    }
                    Commit(next => {
                        var layer = next.Layers[entry.Item1];
                        layer.Drawings[target.Id].Assignee = entry.Item2.Assignee;
                        layer.Drawings[target.Id].Complete = entry.Item2.Complete;
                        layer.Drawings.Remove(entry.Item2.Id);
                    }, "已转移制作记录");
                    fill();
                }));
                fill();
                form.ShowDialog(this);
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
            OpenSnapshot(NativeBridge.ReadSxf(target));
        }

        private void WriteNative()
        {
            grid.EndEdit();
            if (Current.Native == null || Current.Native.Fps == 0)
                throw new InvalidOperationException("请先从已保存的 SXF 读取镜头。");
            string target = Current.Native.Target;
            var plan = NativeBridge.Plan(Current, NativeBridge.ReadSxf(target), null);
            if (plan.Edits.Count == 0 && plan.Fps == 0 && plan.Frames == 0) { hint.Text = "没有需要写入的改动"; return; }
            string rate = plan.Fps == 0 ? "" : "，帧率改为 " + plan.Fps + " fps";
            if (plan.Frames != 0) rate += "，本卡时长改为 " + plan.Frames + " 帧";
            if (Preference("SkipWritePrompt", 0, 1) == 0 &&
                !ConfirmNativeWrite(plan.Edits.Count, rate, target)) return;
            string backup;
            var observed = NativeBridge.Write(Current, out backup);
            Commit(next => {
                next.Native = observed;
                foreach (var drawing in next.Layers.SelectMany(layer => layer.ActiveDrawings()))
                    if (drawing.NativeLabel == null) drawing.NativeLabel = drawing.Label;
            }, backup == null ? "没有需要写入的改动" :
                "已写入并回读 · 备份 " + Path.GetFileName(backup));
        }

        private bool ConfirmNativeWrite(int cells, string rate, string target)
        {
            using (var form = new Form { Text = "写入 STYLOS 摄影表", Font = Font, AutoSize = true,
                AutoSizeMode = AutoSizeMode.GrowAndShrink, StartPosition = FormStartPosition.CenterParent,
                FormBorderStyle = FormBorderStyle.FixedDialog, ShowInTaskbar = false, MaximizeBox = false, MinimizeBox = false,
                BackColor = Pale, ForeColor = Ink })
            {
                var panel = new FlowLayoutPanel { AutoSize = true, FlowDirection = FlowDirection.TopDown,
                    WrapContents = false, Padding = new Padding(18), Dock = DockStyle.Fill };
                panel.Controls.Add(new Label { Text = "将在原文件写入 " + cells + " 格" + rate + "。写入前保留完整 SXF 备份。\n请先在 STYLOS 保存并关闭这张原生摄影表。\n\n" + target,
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
                if (form.ShowDialog(this) != DialogResult.OK) return false;
                if (skip.Checked) SavePreference("SkipWritePrompt", 1);
                return true;
            }
        }

        private void ShowNativeBackups()
        {
            if (Current.Native == null || Current.Native.Fps <= 0)
                throw new InvalidOperationException("请先读取已保存的 SXF。");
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
            Sheet imported = NativeBridge.Import(snapshot);
            Storage.Validate(imported);
            projectPath = null;
            history.Reset(imported);
            RefreshData(true);
            hint.Text = "已导入 STYLOS 摄影表 · " + Path.GetFileName(snapshot.Target);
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
                form.ShowDialog(this);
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
            var choice = MessageBox.Show(this, "核对交接完成后的数据请选择「是」。核对恢复后的原始数据请选择「否」。",
                "STYLOS 回读", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
            if (choice == DialogResult.Cancel) return;
            var differences = NativeBridge.Verify(plan, observed, choice == DialogResult.No);
            if (differences.Count == 0)
            {
                hint.Text = "摄影表回读一致";
                MessageBox.Show(this, "摄影表回读全部一致。请继续检查原生画张、动检和视频结果。", "STYLOS 回读");
                return;
            }
            string example = string.Join("、", differences.Take(20).Select(f => f <= 0 ? "表头" : "第 " + f + " 帧"));
            throw new InvalidDataException("回读内容有差异，共 " + differences.Count + " 行。\n" + example +
                "\n请检查目标工程，必要时恢复整个镜头副本后重新核对。");
        }

        private void CaptureEditor(string filename)
        {
            PerformLayout();
            Application.DoEvents();
            using (var image = new Bitmap(ClientSize.Width, ClientSize.Height))
            using (var graphics = Graphics.FromImage(image))
            {
                graphics.Clear(Color.Black);
                PaintEditorChildren(this, graphics, Point.Empty);
                image.Save(filename, System.Drawing.Imaging.ImageFormat.Png);
            }
        }

        private static void PaintEditorChildren(Control container, Graphics target, Point position)
        {
            foreach (Control control in container.Controls.Cast<Control>().Reverse())
            {
                if (!control.Visible || control.Width <= 0 || control.Height <= 0) continue;
                var point = Point.Add(position, new Size(control.Location));
                if (control is Panel)
                {
                    if (Equals(control.Tag,"metal") || Equals(control.Tag,"metal-part"))
                    {
                        var state = target.Save();
                        target.TranslateTransform(point.X,point.Y);
                        PaintMetal(control,new PaintEventArgs(target,control.ClientRectangle));
                        target.Restore(state);
                    }
                    else using (var fill = new SolidBrush(control.BackColor))
                        target.FillRectangle(fill, new Rectangle(point, control.Size));
                    PaintEditorChildren(control, target, point);
                }
                else if (control is MetalLabel label)
                {
                    var flags = TextFormatFlags.NoPadding | TextFormatFlags.VerticalCenter |
                        (label.TextAlign == ContentAlignment.MiddleCenter ? TextFormatFlags.HorizontalCenter : TextFormatFlags.Left);
                    var bounds = new Rectangle(point.X+label.Padding.Left,point.Y,
                        label.Width-label.Padding.Horizontal,label.Height);
                    TextRenderer.DrawText(target,label.Text,label.Font,bounds,label.ForeColor,flags);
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

        private void SmokeTest(string imageFile)
        {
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
                    menuImage.Save(Path.Combine(Path.GetDirectoryName(imageFile), "ats-1.6.3-menu.png"),
                        System.Drawing.Imaging.ImageFormat.Png);
                }
                popup.Close();
                CaptureEditor(imageFile);
                SwitchDrawingView(false);
                Scale(new SizeF(1.25f, 1.25f));
                PerformLayout();
                if (keyFillStrip.Visible == animationFillStrip.Visible)
                    throw new InvalidOperationException("125% 缩放后应仅显示当前模式。");
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "ats-1.6.3-layout-125.png"));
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
            history.MarkSaved();
            Console.WriteLine("WinForms smoke passed.");
        }
    }
}
