using System;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private void SmokeLightReferences(Sheet fixture, string first, string second, string animation, string imageFile)
        {
            LoadSheet(fixture, null, "测试透光台");
            ShowPage(false, false);
            var layer = Current.Layers[0];
            int keyFrame = layer.Genga.First(cue => Symbols.Normalize(cue.Value) == "1").Key;
            int column = Current.Layers.Count;
            int animationFrame = layer.Douga.First(cue => Symbols.Normalize(cue.Value) == "1").Key;
            var drawing = layer.DrawingAtFrame(animationFrame);
            var original = OriginalSource(0, drawing.Id);
            if (original == null) throw new InvalidOperationException("The lighting fixture lacks a unique original.");
            string score = Current.Native.Target;
            ApplyLightSnapshot(score + "\nT|" + first + "\nM|" + animation);
            if (!HasScoreLightReference(keyFrame, 0) || !HasScoreLightReference(animationFrame, column) ||
                !HasLightReference(0, true, drawing.NativeLabel ?? drawing.Label))
                throw new InvalidOperationException("Native light references did not map to the numbered cells.");
            grid.CurrentCell = grid[column, animationFrame];
            grid.ClearSelection();
            grid[column, animationFrame].Selected = true;
            var sample = new Point(column, animationFrame);
            var key = new Point(0, keyFrame);
            grid[0, keyFrame].Selected = true;
            var selected = LightBatch(grid, new System.Collections.Generic.List<Point> { sample, key },
                point => LightSelection(point), LightSelection(sample));
            if (selected.Length != 2 || !selected[0].Item2 || selected[1].Item2)
                throw new InvalidOperationException("The mixed light reference selection lost click order.");

            int previousTheme = preferenceTheme;
            foreach (bool darkTheme in new[] { false, true })
            {
                preferenceTheme = darkTheme ? 1 : 0;
                ApplyTheme();
                if (imageFile == null) continue;
                string folder = Path.GetDirectoryName(imageFile);
                string suffix = darkTheme ? "dark" : "light";
                CaptureEditor(Path.Combine(folder, "light-table-sheet-" + suffix + ".png"));
                ShowPage(true, false);
                CaptureEditor(Path.Combine(folder, "light-table-list-" + suffix + ".png"));
                ShowPage(false, false);
            }
            preferenceTheme = previousTheme;
            ApplyTheme();
            ApplyLightSnapshot(score + "\nT|" + second + "\nM|" + animation);
            if (HasScoreLightReference(keyFrame, 0) || !HasLightReference(0, false, "2") ||
                !HasScoreLightReference(animationFrame, column) || lightOwnedPath != second)
                throw new InvalidOperationException("Switching the tracked original left the old marker active.");
            ApplyLightSnapshot(score);
            if (HasScoreLightReference(animationFrame, column) || lightOwnedPath != null)
                throw new InvalidOperationException("Ending the canvas session did not clear its light references.");
            Console.WriteLine("Light-table fixture smoke passed: cell membership, click order, and replacement.");
        }

        private void SmokeRecentMoves(string source, string scratch)
        {
            var parent = Path.Combine(scratch, "Shots");
            var original = Path.Combine(parent, "Active", "cut-a");
            Directory.CreateDirectory(original);
            var projectScore = Path.Combine(original, Path.GetFileName(source));
            File.Copy(source, projectScore);
            var production = NativeBridge.Import(NativeBridge.ReadSxf(projectScore));
            var sample = NativeBridge.ResolveDrawingFile(NativeBridge.Import(NativeBridge.ReadSxf(source)),
                production.Layers[0], true, "1");
            var bank = Path.GetDirectoryName(sample);
            var movedBank = Path.Combine(original, "Inbetween", production.Layers[0].Name);
            Directory.CreateDirectory(movedBank);
            File.Copy(sample, Path.Combine(movedBank, Path.GetFileName(sample)));
            File.Copy(Path.Combine(bank, "cfinfo.cf6"), Path.Combine(movedBank, "cfinfo.cf6"));
            production.NativeRelativePath = Path.GetFileName(projectScore);
            production.Note = "整组移动测试";
            var firstPath = Path.Combine(original, "cut-a.ats.json");
            Storage.Save(firstPath, Storage.Encode(production));
            OpenProject(firstPath);
            var entry = RecentRecords().Single(record => record.Path == firstPath);
            if (entry.RelativePaths["DGA"] != "Inbetween" || entry.RelativePaths["SXF"] != Path.GetFileName(source))
                throw new InvalidOperationException("Recent did not retain project-relative drawing and score paths.");
            entry.Pinned = true;
            WriteLocal(RecordPath(firstPath), entry);
            var placed = new[] { Path.Combine(parent, "cut-a"), Path.Combine(parent, "Delivery", "cut-a"),
                Path.Combine(parent, "Archive", "cut-a"), Path.Combine(parent, "Archive", "改名镜头") };
            string current = original;
            int byFile = 0, byFolder = 0;
            foreach (var next in placed)
            {
                Directory.CreateDirectory(Path.GetDirectoryName(next));
                Directory.Move(current, next);
                var json = Path.Combine(next, "cut-a.ats.json");
                if (ProjectFiles.FindById(entry.LastKnownPath, entry.VolumeMount, entry.VolumeID, entry.FileID) == json) byFile++;
                if (ProjectFiles.FindById(entry.LastKnownPath, entry.VolumeMount, entry.VolumeID, entry.FolderID) == next) byFolder++;
                var located = ResolveRecentPath(entry);
                if (located != json) throw new InvalidOperationException("Recent could not locate a moved directory: " + next);
                FinishRelocation(entry, located);
                entry = RecentRecords().Single(record => record.Path == json);
                if (entry.LastKnownPath != json || !entry.Pinned || Current.ProjectId != production.ProjectId ||
                    Current.Native?.Target != Path.Combine(next, Path.GetFileName(source)) ||
                    !File.Exists(NativeBridge.ResolveDrawingFile(Current, Current.Layers[0], true, "1")))
                    throw new InvalidOperationException("Moving the directory lost its association, pin or drawing.");
                current = next;
            }

            string finalized = Path.Combine(current, "cut-a.ats.json");
            string beforeHash = Storage.ProjectRevision(finalized);
            var revised = Current.Copy();
            revised.Note += "，已原子保存";
            Storage.SaveProject(finalized, revised, beforeHash);
            RememberProject(finalized, revised);
            entry = RecentRecords().Single(record => record.Path == finalized);
            if (entry.FileID != ProjectFiles.Identity(finalized, out string volume) || entry.VolumeID != volume)
                throw new InvalidOperationException("Recent kept the retired identity after atomic replacement.");

            string scratchCandidate = Path.Combine(parent, "OldPath");
            Directory.CreateDirectory(scratchCandidate);
            string unrelated = Path.Combine(scratchCandidate, Path.GetFileName(finalized));
            Storage.Save(unrelated, Storage.Encode(Sheet.New("同名无关镜头")));
            var stale = new RecentProject { Path = unrelated, ProjectId = entry.ProjectId };
            if (ResolveRecentPath(stale) != finalized)
                throw new InvalidOperationException("The nearby UUID fallback accepted another project at the stale path.");
            string duplicate = Path.Combine(scratchCandidate, "backup.ats.json");
            File.Copy(finalized, duplicate);
            if (ResolveRecentPath(stale) != null)
                throw new InvalidOperationException("The nearby search guessed between two copies with the same UUID.");
            File.Delete(duplicate);
            var recycled = Path.Combine(parent, "$RECYCLE.BIN", "$R-ats-smoke");
            Directory.CreateDirectory(Path.GetDirectoryName(recycled));
            var former = current;
            Directory.Move(former, recycled);
            var recycledProject = Path.Combine(recycled, Path.GetFileName(finalized));
            if (ProjectFiles.ValidLocation(recycledProject) != null || RememberProject(recycledProject, Current) ||
                ResolveRecentPath(entry) != null)
                throw new InvalidOperationException("A recycled project was accepted or cached.");
            var cachedRecycled = new RecentProject { Path = recycledProject, LastKnownPath = recycledProject,
                ProjectId = entry.ProjectId, VolumeID = entry.VolumeID, FileID = entry.FileID, FolderID = entry.FolderID };
            if (ResolveRecentPath(cachedRecycled) != null)
                throw new InvalidOperationException("A stale Recycle Bin record was allowed to reopen.");
            Directory.CreateDirectory(former);
            File.Copy(recycledProject, finalized);
            File.Copy(Path.Combine(recycled, Path.GetFileName(source)), Path.Combine(former, Path.GetFileName(source)));
            if (ResolveRecentPath(entry) != finalized)
                throw new InvalidOperationException("The valid copy was not recovered after ignoring the recycled original.");
            Console.WriteLine("Recycled original and stale entry refused; valid replacement restored.");
            Console.WriteLine("Recent move up, move down, sibling move, rename, atomic save, ambiguous UUID, and registered DGA passed.");
            Console.WriteLine("OpenFileById recovered {0}/{2} file paths and {1}/{2} directory paths in this environment.",
                byFile, byFolder, placed.Length);
        }

        private void SmokeNoteSurfaces(string imageFile)
        {
            var before = Current;
            string oldPath = projectPath, oldRevision = projectRevision;
            var sample = Sheet.New("备注测试");
            sample.Note = "重要制作备注";
            sample.Layers[0].Set(0, true, "1");
            sample.Layers[0].DrawingAtFrame(0).Complete = true;
            LoadSheet(sample, null, "");
            if (!shotNote.Visible || shotNote.BorderStyle != BorderStyle.None || shotNote.MiniatureVisible)
                throw new InvalidOperationException("Short notes did not open in the borderless sidebar.");
            ShowPage(false, false);
            grid.CurrentCell = grid[1, 0];
            grid.ClearSelection();
            grid.CurrentCell.Selected = true;
            int savedTheme = preferenceTheme;
            preferenceTheme = 1;
            ApplyTheme();
            if (!string.IsNullOrEmpty(imageFile))
                CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "dark-complete-highlight.png"));
            preferenceTheme = savedTheme;
            ApplyTheme();
            notesButton.PerformClick();
            RefreshData();
            ShowPage(true, false);
            if (shotNote.Visible) throw new InvalidOperationException("A refresh reopened a manually closed note.");
            LoadSheet(Sheet.New("无备注"), null, "");
            if (shotNote.Visible) throw new InvalidOperationException("An empty project opened the sidebar note.");
            var ordinary = CompletionInk(AquaTheme.Dark.Paper, false);
            var highlight = CompletionInk(AquaTheme.Dark.Selection, true);
            if (ordinary != Color.MediumAquamarine || highlight == ordinary || highlight.GetBrightness() > .4)
                throw new InvalidOperationException("Selected drawings did not get a dark green completion mark.");
            LoadSheet(before, oldPath, "", oldRevision);
            ShowPage(false, false);
            ShowRecent();
            try
            {
                var initial = DialogControls(recentSurface).FirstOrDefault(view => Equals(view.Tag, "recent-card"));
                if (initial != null)
                {
                    int cardLeft = initial.Left;
                    string recoveryFile = Path.Combine(projectState, "recovery", "memo-qa.json");
                    WriteLocal(recoveryFile, new RecoveryProject { Sheet = Sheet.New("恢复测试"), ProcessId = int.MaxValue });
                    ShowRecent();
                    var row = DialogControls(recentSurface).Single(view => Equals(view.Tag, "recent-recovery"));
                    var card = DialogControls(recentSurface).First(view => Equals(view.Tag, "recent-card"));
                    if (card.Left != cardLeft || card.Top < row.Bottom || row.Controls[0].Left > 4)
                        throw new InvalidOperationException("Recovery shifted or overlapped the Recent cards.");
                    if (!string.IsNullOrEmpty(imageFile))
                        CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "recent-recovery-row.png"));
                    File.Delete(recoveryFile);
                    ShowRecent();
                    if (DialogControls(recentSurface).Any(view => Equals(view.Tag, "recent-recovery")))
                        throw new InvalidOperationException("An empty Recovery row still took up space.");
                }
                var memo = DialogControls(recentSurface).OfType<ScrollableNote>().Single();
                memo.Text = "";
                if (memo.LastLine != 0) throw new InvalidOperationException("An empty memo appeared to overflow.");
                memo.Focus();
                memo.Text = "一行\r\n两行";
                if (memo.MiniatureVisible || memo.LastLine != 0)
                    throw new InvalidOperationException("A short memo had a scrollbar or faded content.");
                memo.Text = string.Join("\r\n", Enumerable.Range(1, 9).Select(i => "便签第 " + i + " 行"));
                memo.SelectionStart = memo.TextLength;
                memo.ScrollToCaret();
                memo.ScrollToLine(0);
                if (memo.FirstLine != 0 || memo.LastLine < 3 || memo.MiniatureVisible || memo.ScrollBars != ScrollBars.None)
                    throw new InvalidOperationException("The memo did not expose capped text using an internal viewport.");
                int last = memo.LastLine;
                memo.ScrollToLine(last / 2);
                if (memo.FirstLine <= 0 || memo.FirstLine >= last)
                    throw new InvalidOperationException("The memo could not scroll to its middle.");
                var outside = Message.Create(recentSurface.Handle, 0x0201, new IntPtr(1), new IntPtr(2 | (2 << 16)));
                Application.FilterMessage(ref outside);
                Application.DoEvents();
                if (memo.Focused) throw new InvalidOperationException("An overflowing memo retained editing focus.");
                if (!string.IsNullOrEmpty(imageFile))
                    CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "recent-memo-scroll-middle.png"));
                memo.ScrollToLine(last);
                if (memo.FirstLine != last)
                    throw new InvalidOperationException("The memo could not scroll to its end.");
                if (!string.IsNullOrEmpty(imageFile))
                    CaptureEditor(Path.Combine(Path.GetDirectoryName(imageFile), "recent-memo-scroll-end.png"));
            }
            finally { DismissRecent(); }
            Console.WriteLine("Note open, manual close, completion contrast, and memo overflow passed.");
        }
    }
}
