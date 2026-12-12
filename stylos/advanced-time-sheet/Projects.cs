using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using Microsoft.Win32;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    [DataContract]
    internal sealed class RecentProject
    {
        [DataMember] public string Path;
        [DataMember] public string ProjectId;
        [DataMember] public string Name;
        [DataMember] public string Work;
        [DataMember] public string ImageKey;
        [DataMember] public string Identity;
        [DataMember] public string LastKnownPath;
        [DataMember] public string VolumeID, FileID, FolderID, VolumeMount;
        [DataMember] public Dictionary<string, string> RelativePaths;
        [DataMember] public DateTime Created;
        [DataMember] public DateTime Modified;
        [DataMember] public DateTime Visited;
        [DataMember] public bool Pinned;
    }

    [DataContract]
    internal sealed class RecoveryProject
    {
        [DataMember] public string Path;
        [DataMember] public string Revision;
        [DataMember] public int ProcessId;
        [DataMember] public long Started;
        [DataMember] public Sheet Sheet;
    }

    internal sealed partial class Editor
    {
        private readonly string projectState = testMode
            ? Path.Combine(Path.GetTempPath(), "ATS-state-test-" + Guid.NewGuid().ToString("N"))
            : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "RETAS", "Advanced Time Sheet");
        private readonly string recoveryId = Guid.NewGuid().ToString("N");
        private string projectRevision;
        private Sheet recoveryRevision;
        private readonly Dictionary<string, Sheet> pendingRecent = new Dictionary<string, Sheet>(StringComparer.OrdinalIgnoreCase);
        private Control recentSurface;
        private Action flushRecentMemo;
        private ScrollableNote recentMemoInput;
        private string smokeMemo;
        private string lastMemoCopy;
        private Panel mainLayout;
        private string RecoveryPath { get { return Path.Combine(projectState, "recovery", recoveryId + ".json"); } }

        private void ClearRecovery()
        {
            recoveryRevision = null;
            try { if (File.Exists(RecoveryPath)) File.Delete(RecoveryPath); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        private static void WriteLocal<T>(string path, T value)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            Storage.Save(path, Storage.Encode(value));
        }

        private static bool IsLocalStateFailure(Exception exception)
        {
            return exception is IOException || exception is UnauthorizedAccessException ||
                exception is SerializationException || exception is InvalidDataContractException ||
                exception is System.Xml.XmlException || exception is System.Security.SecurityException;
        }

        private string RecordPath(string path)
        {
            using (var sha = System.Security.Cryptography.SHA256.Create())
                return Path.Combine(projectState, "recent", BitConverter.ToString(sha.ComputeHash(
                    System.Text.Encoding.UTF8.GetBytes(Path.GetFullPath(path).ToUpperInvariant()))).Replace("-", "") + ".json");
        }

        private static T ReadLocalRecord<T>(string path) where T : class
        {
            try { return Storage.Decode<T>(File.ReadAllBytes(path)); }
            catch (Exception e) when (IsLocalStateFailure(e)) { return null; }
        }

        private List<T> ReadRecords<T>(string folder) where T : class
        {
            var result = new List<T>();
            string root = Path.Combine(projectState, folder);
            if (!Directory.Exists(root)) return result;
            try
            {
                foreach (string file in Directory.EnumerateFiles(root, "*.json"))
                {
                    var record = ReadLocalRecord<T>(file);
                    if (record != null) result.Add(record);
                }
            }
            catch (Exception e) when (IsLocalStateFailure(e))
            {
                Trace.TraceWarning("Cannot enumerate ATS local records: {0}", e.Message);
            }
            return result;
        }

        private List<RecentProject> RecentRecords()
        {
            return ReadRecords<RecentProject>("recent").Where(entry => !string.IsNullOrEmpty(entry.Path))
                .OrderByDescending(entry => entry.Pinned).ThenByDescending(entry => entry.Visited).ToList();
        }

        private void DeleteRecent(RecentProject entry)
        {
            File.Delete(RecordPath(entry.Path));
            if (!string.IsNullOrEmpty(entry.ImageKey))
                File.Delete(Path.Combine(projectState, "thumbs", Path.GetFileName(entry.ImageKey) + ".png"));
        }

        private void TrimRecent()
        {
            var all = RecentRecords();
            foreach (var extra in all.Skip(300).Where(item => !item.Pinned)) DeleteRecent(extra);
        }

        private void QueueRecentProject(string path, Sheet sheet)
        {
            if (path == null) return;
            if (testMode) { RememberProject(path, sheet); return; }
            if (pendingRecent.Count == 0) Application.Idle += FlushRecentProjects;
            pendingRecent[path] = sheet;
        }

        private void FlushRecentProjects(object sender, EventArgs args)
        {
            Application.Idle -= FlushRecentProjects;
            foreach (var entry in pendingRecent) RememberProject(entry.Key, entry.Value);
            pendingRecent.Clear();
        }

        private bool RememberProject(string path, Sheet sheet, RecentProject relocated = null)
        {
            try
            {
                path = ProjectFiles.ValidLocation(path);
                if (path == null) return false;
                string record = RecordPath(path);
                RecentProject previous = ReadLocalRecord<RecentProject>(record);
                var myWork = MyWork(sheet);
                var pending = sheet.Layers.Select(layer => new { layer.Name, Count = layer.ActiveDrawings()
                    .Count(d => !d.Complete && myWork(d)) }).Where(layer => layer.Count > 0).ToArray();
                string root = Path.GetDirectoryName(path);
                string fileId = ProjectFiles.Identity(path, out string volume);
                string folderId = ProjectFiles.Identity(root, out string folderVolume);
                var relatives = new Dictionary<string, string> { ["JSON"] = Path.GetFileName(path) };
                string score = ProjectFiles.Relative(root, sheet.Native?.Target);
                if (score != null)
                {
                    relatives["SXF"] = score;
                    NativeBridge.AddRelativeBanks(root, sheet.Native.Target, relatives);
                }
                var entry = new RecentProject { Path = path, LastKnownPath = path, VolumeID = volume,
                    FileID = fileId, FolderID = volume == folderVolume ? folderId : null, VolumeMount = ProjectFiles.LocalVolume(path),
                    RelativePaths = relatives, Name = sheet.Name, ProjectId = sheet.ProjectId,
                    Created = File.GetCreationTime(path), Modified = File.GetLastWriteTime(path), Visited = DateTime.Now,
                    Pinned = previous?.Pinned == true || relocated?.Pinned == true,
                    Work = pending.Sum(layer => layer.Count) + " 张待完成" +
                        (pending.Length == 0 ? "" : " · " + string.Join("、", pending.Select(layer => layer.Name))) };
                entry.ImageKey = Path.GetFileNameWithoutExtension(record) + "-" + entry.Modified.Ticks;
                string image = Path.Combine(projectState, "thumbs", entry.ImageKey + ".png");
                if (!File.Exists(image))
                {
                    using (var bmp = BuildThumbnail(sheet))
                    using (var stream = new MemoryStream())
                    {
                        bmp.Save(stream, System.Drawing.Imaging.ImageFormat.Png);
                        Directory.CreateDirectory(Path.GetDirectoryName(image));
                        Storage.Save(image, stream.ToArray());
                    }
                }
                WriteLocal(record, entry);
                if (previous == null) TrimRecent();
                if (previous != null && previous.ImageKey != entry.ImageKey && !string.IsNullOrEmpty(previous.ImageKey))
                    File.Delete(Path.Combine(projectState, "thumbs", Path.GetFileName(previous.ImageKey) + ".png"));
                return true;
            }
            catch (Exception e) when (IsLocalStateFailure(e) || e is ExternalException || e is ArgumentException)
            {
                Trace.TraceWarning("Cannot update ATS recent file record: {0}", e.Message);
            }
            return false;
        }

        private Bitmap BuildThumbnail(Sheet sheet)
        {
            var bitmap = new Bitmap(240, 106);
            var catalog = new DrawingCatalog(sheet);
            var myWork = MyWork(sheet);
            int maximum = Math.Max(1, catalog.Layers.Max(layer => layer.Entries.Length));
            using (var ink = Graphics.FromImage(bitmap))
            using (var mine = new Pen(Color.FromArgb(40, 157, 208)))
            using (var dim = new Pen(Color.FromArgb(164, 183, 195)))
            {
                ink.Clear(Color.FromArgb(236, 244, 248));
                int step = Math.Max(1, (maximum + 47) / 48);
                for (int col = 0; col < sheet.Layers.Count; col++)
                {
                    int left = 9 + col * 222 / sheet.Layers.Count;
                    int right = 9 + (col + 1) * 222 / sheet.Layers.Count - 2;
                    var entries = catalog.Layers[col].Entries;
                    for (int row = 0; row < entries.Length; row += step)
                    {
                        var band = entries.Skip(row).Take(step).ToArray();
                        Pen stroke = band.Any(entry => {
                            var drawing = sheet.Layers[col].Drawings[entry.Id];
                            return !drawing.Complete && myWork(drawing);
                        }) ? mine : dim;
                        stroke.Width = band.Any(entry => entry.Role == DrawingRole.Key) ? 2 : 1;
                        int y = 9 + row * 88 / maximum;
                        ink.DrawLine(stroke, left, y, right, y);
                    }
                }
            }
            return bitmap;
        }

        private Func<Drawing, bool> MyWork(Sheet sheet)
        {
            if (!sheet.Layers.Any(layer => layer.ActiveDrawings().Any(item => item.Assignee != null))) return drawing => true;
            string person = SelfId(sheet);
            return drawing => !string.IsNullOrEmpty(person) && person == drawing.Assignee;
        }

        private void DismissRecent(bool reconcileCaption = true)
        {
            if (recentSurface == null) return;
            flushRecentMemo?.Invoke();
            flushRecentMemo = null;
            recentMemoInput = null;
            Controls.Remove(recentSurface);
            recentSurface.Dispose();
            recentSearch = null;
            openRecentSearch = closeRecentSearch = refreshRecentCards = null;
            recentSurface = null;
            mainLayout.Show();
            if (reconcileCaption) QueueCaptionLayout();
        }

        private void ShowRecent()
        {
            SaveFocusPosition();
            DismissRecent();
            FlushRecentProjects(null, EventArgs.Empty);
            TrimRecent();
            var entries = RecentRecords();
            var surface = new RecentViewport(CurrentAutoScaleDimensions.Height / 96f) { Dock = DockStyle.Fill, BackColor = Pale };
            var host = new Panel { Dock = DockStyle.Fill, BackColor = Pale, Visible = false, Bounds = mainLayout.Bounds };
            host.Controls.Add(surface);
            recentSurface = host;
            surface.SuspendLayout();
            var toolbarHost = new RecentActionBar();
            var toolbar = toolbarHost.Buttons;
            var actions = new TableLayoutPanel { ColumnCount = 2, RowCount = 1,
                Width = Math.Max(240, ClientSize.Width - 68), Margin = new Padding(0, 0, 0, 12) };
            actions.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
            actions.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
            actions.Controls.Add(toolbarHost, 0, 0);
            var memo = CreateRecentMemo();
            actions.Height = memo.Height + 5;
            actions.Controls.Add(memo, 1, 0);
            actions.SizeChanged += delegate {
                memo.Width = Math.Min(240, Math.Max(128, actions.Width / 3));
                memo.Invalidate();
            };
            int homeButtonHeight = (int)Math.Round(AquaMetrics.HomeHeight * CurrentAutoScaleDimensions.Height / 96);
            foreach (string name in new[] { "新建摄影表", "打开…" })
            {
                var action = new AquaButton(name, 110) { MinimumSize = new Size(110, homeButtonHeight) };
                action.Click += delegate { RunAction(name == "新建摄影表" ? (Action)NewProject : BrowseProject); };
                toolbar.Controls.Add(action);
            }
            var eyes = new RecentEyes { Width = Math.Max(240, ClientSize.Width - 68), Height = 112 };
            var memoMouse = new RecentMemoMouse(this, memo, eyes, recentMemoInput);
            Application.AddMessageFilter(memoMouse);
            surface.Disposed += (_, __) => Application.RemoveMessageFilter(memoMouse);
            surface.Controls.Add(eyes);
            if (projectPath != null || history.Dirty || Current.Native != null)
            {
                var back = new AquaButton("返回摄影表", 110) { MinimumSize = new Size(110, homeButtonHeight) };
                back.Click += delegate { DismissRecent(); };
                toolbar.Controls.Add(back);
            }
            surface.Controls.Add(actions);
            var recoveries = ReadRecords<RecoveryProject>("recovery").Where(r => r.Sheet != null && !RecoveryIsLive(r)).ToArray();
            if (recoveries.Length > 0)
            {
                var recoveryRow = new FlowLayoutPanel { Width = actions.Width,
                    Margin = new Padding(0, 0, 0, 12), Tag = "recent-recovery" };
                surface.Controls.Add(recoveryRow);
                foreach (var recovery in recoveries)
                {
                    var restore = new AquaButton("恢复 · " + recovery.Sheet.Name, 190) {
                        MinimumSize = new Size(190, homeButtonHeight), MaximumSize = new Size(actions.Width, 0), AutoEllipsis = true
                    };
                    actions.SizeChanged += (_, __) => restore.MaximumSize = new Size(actions.Width, 0);
                    restore.Click += delegate { RunAction(() => {
                        if (!ResolveUnsaved()) return;
                        var copy = recovery.Sheet.Copy();
                        Storage.Validate(copy);
                        copy.Native = null;
                        copy.NativeRelativePath = null;
                        copy.ProjectId = Guid.NewGuid().ToString("N");
                        LoadSheet(copy, null, "恢复了未保存的工程副本");
                        history.MarkUnsaved();
                        UpdateHeader(false);
                    }); };
                    recoveryRow.Controls.Add(restore);
                }
            }
            var selected = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            string anchor = null;
            var cards = new Dictionary<string, Control>(StringComparer.OrdinalIgnoreCase);
            var shown = new List<RecentProject>();
            Action paintSelection = () => {
                var theme = AquaTheme.For(this);
                foreach (var pair in cards)
                {
                    bool chosen = selected.Contains(pair.Key);
                    pair.Value.BackColor = chosen ? theme.Selection : theme.IsDark ? theme.Header : theme.Paper;
                    foreach (var label in pair.Value.Controls.OfType<Label>())
                        label.ForeColor = chosen ? theme.SelectionText : Equals(label.Tag, "recent-detail") ? theme.Muted : theme.Text;
                }
            };
            Action<string> render = query => {
                surface.SuspendLayout();
                try {
                    foreach (var card in cards.Values) card.Dispose();
                    cards.Clear();
                    shown = entries.Where(e => (e.Name ?? "").IndexOf(query, StringComparison.OrdinalIgnoreCase) >= 0 ||
                        (e.LastKnownPath ?? e.Path).IndexOf(query, StringComparison.OrdinalIgnoreCase) >= 0).Take(30).ToList();
                    selected.IntersectWith(shown.Select(item => item.Path));
                    foreach (var entry in shown)
                    {
                        var block = new FlowLayoutPanel { FlowDirection = FlowDirection.TopDown, WrapContents = false,
                            Width = surface.Px(252), Height = surface.Px(217), Margin = Padding.Empty, Tag = "recent-card", BackColor = Color.White };
                        var picture = new PictureBox { Width = surface.Px(240), Height = surface.Px(106), Margin = new Padding(surface.Px(6)), SizeMode = PictureBoxSizeMode.StretchImage };
                        string filename = Path.Combine(projectState, "thumbs", Path.GetFileName(entry.ImageKey ?? "") + ".png");
                        if (File.Exists(filename))
                        {
                            using (var image = Image.FromFile(filename)) picture.Image = new Bitmap(image);
                            picture.Disposed += delegate { if (picture.Image != null) picture.Image.Dispose(); };
                        }
                        if (entry.Pinned) picture.Paint += (_, e) => {
                            int side = Math.Max(14, Font.Height);
                            AquaMenu.PaintIcon(e.Graphics, IconImage("pin"), new Rectangle(picture.Width - side - 3, 3, side, side),
                                AquaTheme.Light, false, true);
                        };
                        block.Controls.Add(picture);
                        var title = new Label { Text = entry.Name, Width = surface.Px(240), BackColor = Color.Transparent,
                            AutoEllipsis = true, Font = new Font(Font, FontStyle.Bold), Padding = new Padding(7, 0, 0, 0),
                            TextAlign = ContentAlignment.MiddleLeft };
                        title.Height = title.Font.Height + 4;
                        title.Disposed += delegate { title.Font.Dispose(); };
                        block.Controls.Add(title);
                        block.Controls.Add(new Label { Text = entry.Work, Width = surface.Px(240), BackColor = Color.Transparent, Height = Font.Height + 4,
                            AutoEllipsis = true, Padding = new Padding(7, 0, 0, 0), TextAlign = ContentAlignment.MiddleLeft });
                        var modified = new Label { Text = "修改于 " + entry.Modified.ToString("yyyy-MM-dd"), Width = surface.Px(240),
                            BackColor = Color.Transparent, Tag = "recent-detail", ForeColor = Muted, Padding = new Padding(7, 0, 0, 0), TextAlign = ContentAlignment.MiddleLeft,
                            Font = new Font(Font.FontFamily, Font.Size - 1, FontStyle.Regular, Font.Unit) };
                        modified.Height = modified.Font.Height + 4;
                        modified.Disposed += delegate { modified.Font.Dispose(); };
                        string[] parts = (Path.GetDirectoryName(entry.LastKnownPath ?? entry.Path) ?? "").Split(
                            new[] { Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar }, StringSplitOptions.RemoveEmptyEntries);
                        string tail = (parts.Length > 3 ? "…" + Path.DirectorySeparatorChar : "") +
                            string.Join(Path.DirectorySeparatorChar.ToString(), parts.Skip(Math.Max(0, parts.Length - 3)));
                        var directory = new Label { Width = modified.Width, Height = modified.Height, Font = modified.Font,
                            Padding = modified.Padding, ForeColor = Muted, BackColor = Color.Transparent, Tag = "recent-detail" };
                        directory.Paint += (_, e) => {
                            string value = tail;
                            int skip = 0;
                            while (skip < tail.Length && TextRenderer.MeasureText(value, directory.Font).Width > directory.Width - 8)
                                value = "…" + tail.Substring(++skip);
                            TextRenderer.DrawText(e.Graphics, value, directory.Font, new Rectangle(7, 0, directory.Width - 7, directory.Height),
                                directory.ForeColor, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPrefix);
                        };
                        block.Height = Math.Max(block.Height, picture.Height + picture.Margin.Vertical +
                            title.Height + Font.Height + 4 + modified.Height * 2 + 12);
                        block.Controls.Add(directory);
                        block.Controls.Add(modified);
                        var menu = new ContextMenuStrip { Renderer = new AquaMenu() };
                        Add(menu.Items, "打开所在文件夹", () => OpenRecentFolder(entry));
                        menu.Items.Add(new ToolStripSeparator());
                        var pin = Add(menu.Items, entry.Pinned ? "取消置顶" : "置顶", () => {
                            var latest = ReadLocalRecord<RecentProject>(RecordPath(entry.Path));
                            if (latest == null) return;
                            latest.Pinned = !latest.Pinned;
                            WriteLocal(RecordPath(entry.Path), latest);
                            BeginInvoke(new Action(() => refreshRecentCards?.Invoke()));
                        });
                        var rename = Add(menu.Items, "重命名…", () => {
                            string path = ResolveRecentPath(entry);
                            if (path == null) throw new IOException("请先打开并重新定位该律表。");
                            var result = Ask("重命名镜头", new[] { "镜头名称" }, new[] { entry.Name });
                            if (result == null || string.IsNullOrWhiteSpace(result[0])) return;
                            if (string.Equals(path, projectPath, StringComparison.OrdinalIgnoreCase)) {
                                Commit(next => next.Name = result[0].Trim(), "镜头已重命名");
                                SaveProject(false);
                            } else {
                                var sheet = Storage.LoadProject(path, out string revision);
                                sheet.Name = result[0].Trim();
                                Storage.SaveProject(path, sheet, revision);
                                RememberProject(path, sheet, entry);
                            }
                            BeginInvoke(new Action(() => refreshRecentCards?.Invoke()));
                        });
                        menu.Items.Add(new ToolStripSeparator());
                        var remove = Add(menu.Items, "从最近记录中移除", () => {
                            foreach (var item in shown.Where(e => selected.Contains(e.Path)).ToArray()) DeleteRecent(item);
                            selected.Clear();
                            BeginInvoke(new Action(() => refreshRecentCards?.Invoke()));
                        });
                        menu.Opening += delegate {
                            if (!selected.Contains(entry.Path)) { selected.Clear(); selected.Add(entry.Path); paintSelection(); }
                            pin.Enabled = rename.Enabled = selected.Count == 1;
                            remove.Text = selected.Count > 1 ? "从最近记录中移除（" + selected.Count + " 项）" : "从最近记录中移除";
                        };
                        block.Disposed += delegate { menu.Dispose(); };
                        foreach (Control control in block.Controls.Cast<Control>().Concat(new Control[] { block }))
                        {
                            control.ContextMenuStrip = menu;
                            control.MouseDown += (_, ev) => {
                                if (ev.Button != MouseButtons.Left && ev.Button != MouseButtons.Right) return;
                                if (ev.Button == MouseButtons.Right && selected.Contains(entry.Path)) return;
                                if (ev.Button == MouseButtons.Left && (ModifierKeys & Keys.Shift) != 0 && shown.Any(e => e.Path == anchor)) {
                                    int first = shown.FindIndex(e => e.Path == anchor), last = shown.IndexOf(entry);
                                    selected.Clear();
                                    foreach (var item in shown.Skip(Math.Min(first,last)).Take(Math.Abs(first-last)+1)) selected.Add(item.Path);
                                } else {
                                    if ((ModifierKeys & Keys.Control) == 0 || ev.Button == MouseButtons.Right) selected.Clear();
                                    if (!selected.Add(entry.Path)) selected.Remove(entry.Path);
                                    anchor = entry.Path;
                                }
                                paintSelection();
                            };
                            control.MouseEnter += delegate {
                                string path = ProjectFiles.ValidLocation(entry.Path);
                                if (!RecentIdentityMatches(entry, path)) path = null;
                                toolTips.SetToolTip(control, Path.GetFileName(path ?? entry.Path) + "\n" +
                                    (path ?? "文件位置待确认") + "\n创建于 " + entry.Created.ToString("yyyy-MM-dd"));
                            };
                            control.DoubleClick += delegate { RunAction(() => OpenRecent(entry)); };
                        }
                        cards.Add(entry.Path, block);
                        surface.Controls.Add(block);
                    }
                    foreach (var card in cards.Values) AquaTheme.For(this).Recolor(card);
                    paintSelection();
                } finally { surface.ResumeLayout(true); }
            };
            Controls.Add(host);
            InstallRecentSearch(host, surface, memo, query => { render(query); return shown.Count; });
            refreshRecentCards = () => {
                FlushRecentProjects(null, EventArgs.Empty);
                entries = RecentRecords();
                int position = surface.Offset;
                render(recentSearch.Text.Trim());
                surface.ScrollTo(position);
            };
            render("");
            AquaTheme.For(this).Recolor(host);
            paintSelection();
            surface.ResumeLayout(true);
            host.BringToFront();
            host.Show();
            mainLayout.Hide();
        }

        private static bool RecoveryIsLive(RecoveryProject entry)
        {
            try
            {
                using (var process = Process.GetProcessById(entry.ProcessId))
                    return process.StartTime.ToUniversalTime().Ticks == entry.Started;
            }
            catch (ArgumentException) { return false; }
            catch (InvalidOperationException) { return false; }
            catch (System.ComponentModel.Win32Exception) { return true; }
        }

        private Control CreateRecentMemo()
        {
            const string key = @"HKEY_CURRENT_USER\Software\RETAS\AdvancedTimeSheet";
            string content = (testMode ? smokeMemo : Registry.GetValue(key, "RecentMemo", "") as string) ?? "";
            int iconSlot = Font.Height + 8;
            var note = new Panel { Width = 240, Height = 3 * Font.Height + 8, Margin = new Padding(2, 0, 3, 0),
                Padding = new Padding(iconSlot, 0, 0, 0), Tag = "recent-memo" };
            var text = new ScrollableNote(fadeOnly: true) {
                ScrollBars = ScrollBars.None, AccessibleName = "个人便签", MaxLength = 16000, Text = content,
                Dock = DockStyle.Fill, Tag = "recent-memo-text", BackColor = Pale, ForeColor = Ink };
            recentMemoInput = text;
            var placeholder = new Label { Text = "记点什么吧……", Dock = DockStyle.Fill, TextAlign = ContentAlignment.TopLeft,
                ForeColor = Muted, Cursor = Cursors.IBeam, TabStop = false };
            MemoCopy copy = null;
            Action showCopy = () => {
                if (testMode || text.TextLength != 0) return;
                if (lastMemoCopy == null)
                    try { lastMemoCopy = Registry.GetValue(key, "RecentMemoLastCopy", "") as string; }
                    catch (Exception e) when (IsLocalStateFailure(e)) { }
                var active = projectPath != null || Current.Native != null || history.Dirty;
                bool lastDrawing = active && ConfirmLastDrawing(Current);
                copy = MemoCopy.Choose(DateTime.Now, Preference("RecentMemoAvengersSeen", 0, 1) != 0, lastDrawing, lastMemoCopy);
                placeholder.Text = copy.Text;
                if (copy.Lock == null)
                {
                    lastMemoCopy = copy.Id;
                    try { Registry.SetValue(key, "RecentMemoLastCopy", lastMemoCopy); }
                    catch (Exception e) when (IsLocalStateFailure(e)) { }
                }
            };
            showCopy();
            Action unlock = () => {
                if (copy?.Lock == null || text.TextLength != 0) return;
                if (!copy.Expired(DateTime.Now)) SavePreference("RecentMemoAvengersSeen", 1);
                showCopy();
            };
            EventHandler checkExpiry = (_, __) => {
                if (copy?.Expired(DateTime.Now) == true) showCopy();
            };
            Activated += checkExpiry;
            note.Controls.Add(text);
            note.Controls.Add(placeholder);
            var icon = new Control { Width = iconSlot, Height = Font.Height + 3,
                BackColor = Pale, Cursor = Cursors.IBeam };
            icon.Paint += (_, e) => {
                int side = (int)Math.Round(16 * e.Graphics.DpiX / 96);
                var theme = AquaTheme.For(icon);
                AquaMenu.PaintIcon(e.Graphics, IconImage("square-pen"),
                    new Rectangle(2, Math.Max(0, (text.Font.Height + 3 - side) / 2), side, side), theme, false, true);
            };
            note.Controls.Add(icon);
            icon.BringToFront();
            placeholder.BringToFront();
            AquaTextMenu.Install(text);

            var save = new Timer { Interval = 500 };
            Action persist = () => {
                save.Stop();
                if (content == text.Text) return;
                if (testMode) smokeMemo = text.Text;
                else
                    try { Registry.SetValue(key, "RecentMemo", text.Text); }
                    catch (Exception e) when (IsLocalStateFailure(e)) { Trace.TraceWarning(e.Message); return; }
                content = text.Text;
            };
            flushRecentMemo = persist;
            Action updatePlaceholder = () => placeholder.Visible = text.TextLength == 0 && !text.Focused;
            updatePlaceholder();
            save.Tick += delegate { persist(); };
            text.TextChanged += delegate { updatePlaceholder(); save.Stop(); save.Start(); };
            text.GotFocus += delegate { updatePlaceholder(); };
            text.LostFocus += delegate {
                if (text.TextLength == 0 && (copy == null || copy.Expired(DateTime.Now))) showCopy();
                updatePlaceholder();
                // Let native EDIT/IME deliver its final text notification before saving.
                if (text.IsHandleCreated && !text.IsDisposed)
                    text.BeginInvoke(new Action(() => { if (!text.IsDisposed) persist(); }));
            };
            placeholder.Click += delegate { unlock(); text.Focus(); };
            icon.Click += delegate { unlock(); text.Focus(); };
            text.MouseDown += (_, e) => { if (e.Button == MouseButtons.Left) unlock(); };
            note.Disposed += delegate { Activated -= checkExpiry; save.Stop(); save.Dispose(); };
            return note;
        }

        internal static bool ConfirmLastDrawing(Sheet sheet)
        {
            bool known = sheet.Layers.All(layer =>
                layer.Douga.All(cue => layer.DrawingAt.ContainsKey(cue.Key) ||
                    Symbols.IsHold(Symbols.Normalize(cue.Value)) || Symbols.IsClear(Symbols.Normalize(cue.Value))) &&
                layer.Genga.All(cue => Symbols.IsClear(Symbols.Normalize(cue.Value)) ||
                    layer.DrawingAt.ContainsKey(cue.Key)));
            return known && sheet.Layers.SelectMany(layer => layer.ActiveDrawings())
                .Where(drawing => !drawing.Complete).Take(2).Count() == 1;
        }

        private sealed class RecentMemoMouse : IMessageFilter
        {
            private readonly Form owner;
            private readonly Control memo, focusTarget;
            private readonly ScrollableNote text;

            internal RecentMemoMouse(Form owner, Control memo, Control focusTarget, ScrollableNote text)
            {
                this.owner = owner; this.memo = memo; this.focusTarget = focusTarget; this.text = text;
            }

            public bool PreFilterMessage(ref Message message)
            {
                if ((message.Msg != 0x0201 && message.Msg != 0x020A && message.Msg != 0x00A1) || !memo.Visible)
                    return false;
                var source = Control.FromChildHandle(message.HWnd);
                if (source == null || source.FindForm() != owner) return false;
                long location = message.LParam.ToInt64();
                var point = new Point((short)location, (short)(location >> 16));
                if (message.Msg == 0x0201) point = source.PointToScreen(point);
                bool inMemo = memo.RectangleToScreen(memo.ClientRectangle).Contains(point);
                if (message.Msg == 0x020A)
                {
                    if (!inMemo || source == text) return false;
                    text.ScrollWheel((short)(message.WParam.ToInt64() >> 16));
                    return true;
                }
                if (!inMemo && text.ContainsFocus) focusTarget.Focus();
                return false;
            }
        }
        private string ResolveRecentPath(RecentProject entry)
        {
            string previous = entry.LastKnownPath ?? entry.Path;
            string folder = ProjectFiles.IsRecyclePath(previous) ? null : Path.GetDirectoryName(previous);
            string original = ProjectFiles.ValidLocation(previous);
            if (RecentIdentityMatches(entry, original))
            {
                if (string.IsNullOrEmpty(entry.FileID) && string.IsNullOrEmpty(entry.Identity) || SameRecentFile(entry, original))
                    return original;
                if (!string.IsNullOrEmpty(entry.ProjectId) && SameRecentFolder(entry, Path.GetDirectoryName(original))) return original;
            }

            string found = ProjectFiles.ValidLocation(ProjectFiles.FindById(previous, entry.VolumeMount, entry.VolumeID, entry.FileID));
            if (RecentIdentityMatches(entry, found)) return found;
            string movedFolder = ProjectFiles.ValidLocation(ProjectFiles.FindById(previous, entry.VolumeMount, entry.VolumeID, entry.FolderID));
            if (Directory.Exists(movedFolder))
            {
                var relative = entry.RelativePaths != null && entry.RelativePaths.TryGetValue("JSON", out string name)
                    ? name : Path.GetFileName(previous);
                var candidate = ProjectFiles.ValidLocation(ProjectFiles.Within(movedFolder, relative));
                if (!string.IsNullOrEmpty(entry.ProjectId) && RecentIdentityMatches(entry, candidate)) return candidate;
            }

            string parent = Path.GetDirectoryName(folder);
            string nearby = string.IsNullOrEmpty(parent) ? null : Path.GetDirectoryName(parent);
            var roots = new[] { folder, parent, nearby }.Concat(RecentRecords().Select(record => Path.GetDirectoryName(record.Path)))
                .Where(Directory.Exists).Distinct(StringComparer.OrdinalIgnoreCase).Take(10);
            var candidates = roots.Where(root => !ProjectFiles.IsRecyclePath(root)).SelectMany(RecentCandidates)
                .Take(360).Select(path => ProjectFiles.ValidLocation(path)).Where(path => path != null)
                .Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
            var same = candidates.Where(path => SameRecentFile(entry, path) && RecentIdentityMatches(entry, path)).ToArray();
            if (same.Length > 0) return same.Length == 1 ? same[0] : null;
            if (string.IsNullOrEmpty(entry.ProjectId)) return null;
            string projectScore = entry.RelativePaths != null && entry.RelativePaths.TryGetValue("SXF", out string stored)
                ? stored : null;
            var compatible = candidates.Where(path => RecentIdentityMatches(entry, path) &&
                (projectScore == null || File.Exists(ProjectFiles.Within(Path.GetDirectoryName(path), projectScore)))).ToArray();
            var preferred = compatible.Where(path => SameRecentFolder(entry, Path.GetDirectoryName(path))).ToArray();
            if (preferred.Length == 1) return preferred[0];
            return compatible.Length == 1 ? compatible[0] : null;
        }

        private static bool SameRecentFile(RecentProject entry, string path)
        {
            if (entry.FileID == null && entry.Identity == null) return false;
            string actual = ProjectFiles.Identity(path, out string volume);
            if (entry.FileID != null) return entry.VolumeID == volume && entry.FileID == actual;
            return entry.Identity == volume + actual || entry.Identity == ProjectFiles.LegacyIdentity(path);
        }

        private static bool SameRecentFolder(RecentProject entry, string folder) =>
            entry.FolderID != null && ProjectFiles.Identity(folder, out string volume) == entry.FolderID && volume == entry.VolumeID;

        private void OpenRecent(RecentProject entry)
        {
            if (!ResolveUnsaved()) return;
            string path = ResolveRecentPath(entry);
            if (path == null) RelocateRecent(entry);
            else if (string.Equals(path, entry.Path, StringComparison.OrdinalIgnoreCase)) OpenProject(path);
            else FinishRelocation(entry, path);
        }

        private void OpenRecentFolder(RecentProject entry)
        {
            string path = ResolveRecentPath(entry);
            if (path == null)
            {
                Prompt(this, "找不到可确认的摄影表位置。请在打开时重新定位。", "最近文件");
                return;
            }
            Process.Start(new ProcessStartInfo(Path.GetDirectoryName(path)) { UseShellExecute = true });
        }

        private static bool RecentIdentityMatches(RecentProject entry, string path)
        {
            if (!File.Exists(path)) return false;
            try { return string.IsNullOrEmpty(entry.ProjectId) || Storage.Load(path).ProjectId == entry.ProjectId; }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException ||
                e is System.Runtime.Serialization.SerializationException || e is System.Xml.XmlException || e is InvalidDataException)
            { return false; }
        }

        private static IEnumerable<string> RecentCandidates(string folder)
        {
            var pending = new Queue<Tuple<string, int>>();
            pending.Enqueue(Tuple.Create(folder, 0));
            int directories = 0;
            while (pending.Count > 0 && directories++ < 72)
            {
                var current = pending.Dequeue();
                string[] files, children;
                try
                {
                    files = Directory.EnumerateFiles(current.Item1, "*.ats.json").Take(32).ToArray();
                    children = current.Item2 >= 3 ? Array.Empty<string>() : Directory.EnumerateDirectories(current.Item1)
                        .Where(path => !ProjectFiles.IsRecyclePath(path) &&
                            (File.GetAttributes(path) & FileAttributes.ReparsePoint) == 0).Take(32).ToArray();
                }
                catch (IOException) { continue; }
                catch (UnauthorizedAccessException) { continue; }
                foreach (string path in files) yield return path;
                foreach (string child in children) pending.Enqueue(Tuple.Create(child, current.Item2 + 1));
            }
        }

        private void RelocateRecent(RecentProject entry)
        {
            string path = PickOpen("高级摄影表 (*.ats.json)|*.ats.json", "重新定位 " + entry.Name);
            if (path == null || !ResolveUnsaved()) return;
            path = RequireProjectLocation(path);
            var candidate = Storage.Load(path);
            if (!string.IsNullOrEmpty(entry.ProjectId) && entry.ProjectId != candidate.ProjectId)
                throw new InvalidDataException("此文件的工程标识与最近记录不一致。请使用「打开」打开其他工程。");
            FinishRelocation(entry, path);
        }

        private void FinishRelocation(RecentProject entry, string path)
        {
            string old = RecordPath(entry.Path);
            OpenProject(path);
            if (RememberProject(path, Current, entry) && !string.Equals(old, RecordPath(path), StringComparison.OrdinalIgnoreCase))
                File.Delete(old);
        }

        private void MergeProject()
        {
            if (viewOnly) return;
            grid.EndEdit();
            CommitNote();
            string path = PickOpen("高级摄影表 (*.ats.json)|*.ats.json", "选择同事的律表");
            if (path == null) return;
            var incoming = Storage.Load(path);
            string contributor;
            string[] layers, peopleIds;
            if (!ChooseMergeScope(incoming, out layers, out peopleIds, out contributor)) return;
            var operation = new ProjectMerge(false, layers, peopleIds);
            var combined = operation.Apply(Current, incoming);
            if (operation.Conflicts.Count != 0)
            {
                var result = Prompt(this, "发现 " + operation.Conflicts.Count + " 处差异。\n" +
                    string.Join("\n", operation.Conflicts.Take(10)) +
                    "\n\n「是」优先用同事的值，「否」保留本地值，「取消」放弃合并。画张身份冲突和已经完成的记录会保留。",
                    "合并摄影表", MessageBoxButtons.YesNoCancel, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button3);
                if (result == DialogResult.Cancel) return;
                if (result == DialogResult.Yes)
                {
                    operation = new ProjectMerge(true, layers, peopleIds);
                    combined = operation.Apply(Current, incoming);
                }
            }
            string backup = projectPath == null ? Path.Combine(projectState, "merge-backups", Guid.NewGuid() + ".ats.json") :
                projectPath + "." + Guid.NewGuid().ToString("N") + ".merge-backup.ats.json";
            WriteLocal(backup, Current);
            combined.MergeReceipts.Add(new MergeReceipt {
                When = DateTimeOffset.Now.ToString("o"), Source = Path.GetFileName(path), Contributor = contributor,
                Rows = operation.Imported, Layers = layers.ToList()
            });
            history.Commit(combined);
            RefreshData(true);
            hint.Text = "已合并，可撤销 · 备份已保存";
        }

        private bool ChooseMergeScope(Sheet incoming, out string[] layers, out string[] peopleIds, out string contributor)
        {
            layers = peopleIds = null;
            contributor = null;
            using (var window = new AquaDialog("选择合并内容", new Size(540, 410), Font, resizable: true))
            {
                var body = new TableLayoutPanel { ColumnCount = 2, RowCount = 3 };
                body.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
                body.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
                body.RowStyles.Add(new RowStyle(SizeType.AutoSize));
                body.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
                body.RowStyles.Add(new RowStyle(SizeType.AutoSize));
                var sheet = new AquaCheck { Text = "合并律表", AutoSize = true, Checked = true };
                var progress = new AquaCheck { Text = "合并人员分配与完成进度", AutoSize = true,
                    Checked = incoming.People.Count > 0, Enabled = incoming.People.Count > 0 };
                var names = new CheckedListBox { Dock = DockStyle.Fill, CheckOnClick = true, IntegralHeight = false };
                var members = new CheckedListBox { Dock = DockStyle.Fill, CheckOnClick = true, IntegralHeight = false };
                foreach (var layer in incoming.Layers) names.Items.Add(layer.Name, true);
                var duplicateNames = new HashSet<string>(incoming.People.GroupBy(person => person.Name)
                    .Where(group => group.Count() > 1).Select(group => group.Key));
                foreach (var person in incoming.People)
                    members.Items.Add(duplicateNames.Contains(person.Name)
                        ? person.Name + " · " + person.Id.Substring(0, Math.Min(8, person.Id.Length)) : person.Name, true);
                sheet.CheckedChanged += (_, __) => names.Enabled = sheet.Checked;
                progress.CheckedChanged += (_, __) => members.Enabled = progress.Checked;
                members.Enabled = progress.Checked;
                body.Controls.Add(sheet, 0, 0);
                body.Controls.Add(progress, 1, 0);
                body.Controls.Add(names, 0, 1);
                body.Controls.Add(members, 1, 1);
                body.Controls.Add(new Label { Text = "提交人（可选）", AutoSize = true, Anchor = AnchorStyles.Left }, 0, 2);
                var author = new AquaEntry { Text = incoming.Author ?? "", Anchor = AnchorStyles.Left | AnchorStyles.Right };
                body.Controls.Add(author, 1, 2);
                var actions = DialogActions();
                var accept = new AquaButton("合并", 82, true);
                accept.Click += (_, __) => {
                    if ((sheet.Checked && names.CheckedIndices.Count != 0) || (progress.Checked && members.CheckedIndices.Count != 0))
                        window.DialogResult = DialogResult.OK;
                };
                var cancel = new AquaButton("取消", 78) { DialogResult = DialogResult.Cancel };
                actions.Controls.Add(accept);
                actions.Controls.Add(cancel);
                MountAquaDialog(window, body, actions);
                window.AcceptButton = accept;
                window.CancelButton = cancel;
                if (ShowThemed(window) != DialogResult.OK) return false;
                layers = sheet.Checked ? names.CheckedIndices.Cast<int>().Select(index => incoming.Layers[index].Name).ToArray() : Array.Empty<string>();
                peopleIds = progress.Checked ? members.CheckedIndices.Cast<int>().Select(index => incoming.People[index].Id).ToArray() : Array.Empty<string>();
                contributor = author.Text.Trim();
                return true;
            }
        }

        private void ShowMergeReceipts()
        {
            using (var window = new AquaDialog("合并记录", new Size(760, 450), Font, resizable: true))
            {
                var body = new TableLayoutPanel { ColumnCount = 1, RowCount = 2 };
                body.RowStyles.Add(new RowStyle(SizeType.Percent, 48));
                body.RowStyles.Add(new RowStyle(SizeType.Percent, 52));
                var events = ReadOnlyTable("合并时间", "来源文件", "提交人", "图层", "状态");
                var rows = ReadOnlyTable("人员", "图层", "分配画张", "已完成画张", "新增完成");
                var receipts = Current.MergeReceipts.AsEnumerable().Reverse().ToArray();
                events.SelectionMode = DataGridViewSelectionMode.FullRowSelect;
                for (int i = 0; i < receipts.Length; i++)
                {
                    var receipt = receipts[i];
                    string time = DateTimeOffset.TryParse(receipt.When, out var stamp) ? stamp.LocalDateTime.ToString("g") : receipt.When;
                    events.Rows.Add(time, receipt.Source, receipt.Contributor, string.Join("、", receipt.Layers),
                        receipt.Undone ? "已撤销" : "已合并");
                }
                Action update = () => {
                    rows.Rows.Clear();
                    if (events.CurrentCell == null || events.CurrentCell.RowIndex >= receipts.Length) return;
                    foreach (var item in receipts[events.CurrentCell.RowIndex].Rows)
                    {
                        string assigned = string.Join("、", item.Assigned), complete = string.Join("、", item.Complete);
                        int row = rows.Rows.Add(item.Person, item.Layer, item.Assigned.Count + " 张 · " + assigned,
                            item.Complete.Count + " 张 · " + complete, item.NewlyComplete);
                        rows[2, row].ToolTipText = assigned;
                        rows[3, row].ToolTipText = complete;
                    }
                };
                events.SelectionChanged += (_, __) => update();
                body.Controls.Add(events, 0, 0);
                body.Controls.Add(rows, 0, 1);
                var commands = DialogActions();
                FormButton(commands, "关闭", window.Close);
                MountAquaDialog(window, body, commands);
                update();
                ShowThemed(window);
            }
        }

        private void RegisterProjectOpenWith()
        {
            using (var app = Registry.CurrentUser.CreateSubKey(@"Software\Classes\Applications\AdvancedTimeSheet.exe"))
            {
                app.SetValue("FriendlyAppName", "高级摄影表");
                using (var types = app.CreateSubKey("SupportedTypes")) types.SetValue(".json", "");
                using (var command = app.CreateSubKey(@"shell\open\command"))
                    command.SetValue("", "\"" + Application.ExecutablePath + "\" \"%1\"");
            }
            hint.Text = "已注册。可在资源管理器的「打开方式」里选择高级摄影表。";
        }
    }

    internal sealed class RecentEyes : Control
    {
        private const int OpenHeight = 43;
        private readonly Timer timer = new Timer { Interval = 40 };
        private readonly Stopwatch entrance = new Stopwatch();
        private Point lastCursor;
        private int eyeHeight = OpenHeight;
        private PointF sharedTarget, trackedLeft, trackedRight;
        private float eyeScale = 1f;
        private long lastTick;
        private Form host;

        internal RecentEyes()
        {
            AccessibleName = "最近项目";
            SetStyle(ControlStyles.Selectable, true);
            TabStop = false;
            DoubleBuffered = true;
            timer.Tick += delegate {
                Point cursor = Cursor.Position;
                if (Math.Abs(cursor.X - lastCursor.X) > 1 || Math.Abs(cursor.Y - lastCursor.Y) > 1) lastCursor = cursor;
                long now = entrance.ElapsedMilliseconds;
                bool changed = UpdateTracking(PointToClient(lastCursor), now);
                timer.Interval = changed ? 25 : 75;
                if (changed) Invalidate(Rectangle.Inflate(new Rectangle(Width / 2, Height / 2, 1, 1),
                    (int)Math.Ceiling(44 * eyeScale), (int)Math.Ceiling(24 * eyeScale)));
            };
        }

        private void UpdateActivity(object sender, EventArgs e)
        {
            if (Visible && IsHandleCreated && (host == null || host.WindowState != FormWindowState.Minimized))
            {
                lastCursor = Cursor.Position;
                if (entrance.ElapsedTicks != 0) entrance.Start();
                timer.Start();
                Invalidate();
            }
            else
            {
                timer.Stop();
                entrance.Stop();
            }
        }

        protected override void OnVisibleChanged(EventArgs e)
        {
            base.OnVisibleChanged(e);
            if (!IsDisposed) UpdateActivity(this, e);
        }

        protected override void OnHandleCreated(EventArgs e)
        {
            base.OnHandleCreated(e);
            using (var graphics = CreateGraphics()) eyeScale = graphics.DpiX / 96f;
            host = FindForm();
            if (host != null) host.Resize += UpdateActivity;
            UpdateActivity(this, e);
        }

        protected override void OnHandleDestroyed(EventArgs e)
        {
            if (host != null) host.Resize -= UpdateActivity;
            host = null;
            timer.Stop();
            entrance.Stop();
            base.OnHandleDestroyed(e);
        }

        internal static int BlinkHeight(long elapsed)
        {
            const int firstBlink = 270;
            const int period = 4600;
            if (elapsed < firstBlink) return OpenHeight;
            long phase = (elapsed - firstBlink) % period;
            if (phase >= 200) return OpenHeight;
            // Close a little faster than the lids reopen.
            float openness = phase <= 80 ? (80 - phase) / 80f : (phase - 80) / 120f;
            return 5 + (int)Math.Round(openness * (OpenHeight - 5));
        }

        internal static void PupilOffsets(PointF cursorOffset, float scale, out PointF left, out PointF right)
        {
            const double focus = 55;
            double x = cursorOffset.X / scale * (38d / 23), y = cursorOffset.Y / scale * (82d / OpenHeight);
            double d = 65 - focus * .45 + .85 * (Math.Sqrt(y * y + 100) - 10);
            double v = 24 * Math.Tanh(y / 85);
            double h = 18 * Math.Sqrt(Math.Max(0, 1 - Math.Pow(v / 29, 2)));
            float offsetY = (float)(v * OpenHeight / 82 * scale);
            double width = h * 35 / 64 * scale;
            left = new PointF((float)(width * Math.Tanh((x + 38) / d)), offsetY);
            right = new PointF((float)(width * Math.Tanh((x - 38) / d)), offsetY);
        }

        internal bool UpdateTracking(Point local, long now)
        {
            int height = BlinkHeight(now);
            var target = new PointF(local.X - Width / 2, local.Y - Height / 2);
            float elapsed = Math.Min(90, Math.Max(1, now - lastTick));
            lastTick = now;
            float dx = target.X - sharedTarget.X, dy = target.Y - sharedTarget.Y;
            float amount = (float)(1 - Math.Exp(-elapsed / 34));
            if (dx * dx + dy * dy < .16f) sharedTarget = target;
            else sharedTarget = new PointF(sharedTarget.X + dx * amount, sharedTarget.Y + dy * amount);
            PupilOffsets(sharedTarget, eyeScale, out PointF left, out PointF right);
            bool changed = height != eyeHeight ||
                Math.Abs(left.X - trackedLeft.X) + Math.Abs(right.X - trackedRight.X) + Math.Abs(left.Y - trackedLeft.Y) > .025f;
            if (!changed) return false;
            eyeHeight = height;
            trackedLeft = left;
            trackedRight = right;
            return true;
        }

        internal PointF LeftPupil => trackedLeft;
        internal PointF RightPupil => trackedRight;

        protected override void OnPaint(PaintEventArgs e)
        {
            base.OnPaint(e);
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            if (timer.Enabled && !entrance.IsRunning)
            {
                lastCursor = Cursor.Position;
                entrance.Start();
            }
            float width = 35 * eyeScale;
            float height = eyeHeight * eyeScale;
            var theme = AquaTheme.For(this);
            using (var white = new SolidBrush(theme.IsDark ? theme.Text : Color.FromArgb(251, 254, 255)))
            using (var dark = new SolidBrush(Color.FromArgb(31, 54, 69)))
            using (var rim = new Pen(Color.FromArgb(139, 163, 181), 1.5f))
            {
                foreach (int side in new[] { -1, 1 })
                {
                    float x = Width / 2 + side * 23 * eyeScale;
                    float y = Height / 2;
                    var outline = new RectangleF(x - width / 2, y - height / 2 + (OpenHeight - eyeHeight) * eyeScale / 32, width, height);
                    e.Graphics.FillEllipse(white, outline);
                    e.Graphics.DrawEllipse(rim, outline);
                    var pupil = side < 0 ? trackedLeft : trackedRight;
                    var state = e.Graphics.Save();
                    using (var clip = new GraphicsPath())
                    {
                        clip.AddEllipse(outline);
                        e.Graphics.SetClip(clip, CombineMode.Intersect);
                        e.Graphics.FillEllipse(dark, x + pupil.X - 6 * eyeScale, y + pupil.Y - 7 * eyeScale, 12 * eyeScale, 14 * eyeScale);
                        e.Graphics.FillEllipse(white, x + pupil.X - 2 * eyeScale, y + pupil.Y - 4 * eyeScale, 3 * eyeScale, 3 * eyeScale);
                    }
                    e.Graphics.Restore(state);
                }
            }
        }

        protected override void Dispose(bool disposing)
        {
            base.Dispose(disposing);
            if (disposing) timer.Dispose();
        }
    }

}
