using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Threading;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private void SmokeRevision15(string image)
        {
            var date = new DateTime(2026, 12, 16);
            var first = MemoCopy.Choose(date, false, false, null, new Random(17));
            if (first.Lock != "avengers" || !first.Expired(date.AddDays(1)) ||
                MemoCopy.Choose(date, false, false, first.Id).Id != first.Id ||
                MemoCopy.Choose(date, true, false, first.Id).Id == first.Id ||
                MemoCopy.Choose(date.AddDays(1), false, false, null).Id == first.Id ||
                MemoCopy.Festival("eve", 2025) != new DateTime(2025, 1, 28) ||
                MemoCopy.Festival("lunar:1:1", 2026) != new DateTime(2026, 2, 17) ||
                MemoCopy.Festival("lunar:5:5", 2025) != new DateTime(2025, 5, 31) ||
                MemoCopy.Festival("lunar:8:15", 2025) != new DateTime(2025, 10, 6) ||
                MemoCopy.Festival("qingming", 2026) != new DateTime(2026, 4, 5))
                throw new InvalidOperationException("The offline memo schedule or unlock rules changed.");
            var random = new Random(17);
            string previous = null;
            var leap = new DateTime(2024, 2, 29);
            bool endOfMonth = false, dayOfYear = false, special = false;
            for (int i = 0; i < 1500; i++)
            {
                var memo = MemoCopy.Choose(leap, true, false, previous, random);
                if (memo.Id == previous || memo.Id == "last-drawing" || memo.Text.Contains("{") || memo.Text.Contains("月结束还有 0"))
                    throw new InvalidOperationException("The memo chose an invalid, repeated, or unexpanded entry.");
                endOfMonth |= memo.Text == "今天是本月最后一天。";
                dayOfYear |= memo.Text == "今天是今年的第 60 天。";
                special |= MemoCopy.Choose(leap, true, true, null, random).Id == "last-drawing";
                previous = memo.Id;
            }
            if (!endOfMonth || !dayOfYear || !special)
                throw new InvalidOperationException("The memo failed to reach valid leap-day and last-drawing candidates.");
            var work = Sheet.New("最后一张测试");
            work.Layers[0].Set(1, true, "1");
            if (!ConfirmLastDrawing(work)) throw new InvalidOperationException("An exact one-drawing schedule was not recognized.");
            work.Layers[0].Set(8, false, "2");
            if (ConfirmLastDrawing(work)) throw new InvalidOperationException("An unfinished timing section was guessed as the last drawing.");

            if (!GlassSettings.Default(AquaTheme.Dark).Values.SequenceEqual(new[] { 43, 9, 41, 100, 36, 15, 53, 4 }) ||
                !GlassSettings.Default(AquaTheme.Light).Values.SequenceEqual(new[] { 43, 9, 41, 100, 36, 15, 53, 4 }))
                throw new InvalidOperationException("The authoritative glass defaults changed.");
            if (image != null)
            {
                var dimensions = new[] { MinimumSize, new Size(1150, 740) };
                foreach (int theme in new[] { 0, 1 })
                foreach (var size in dimensions)
                {
                    Size = size;
                    preferenceTheme = theme;
                    ApplyTheme();
                    LoadSheet(Sheet.New("标题栏测试"), null, "");
                    ShowRecent();
                    DismissRecent();
                    Application.DoEvents();
                    var caption = Controls.Cast<Control>().Single(c => Equals(c.Tag, "caption"));
                    if (caption.Top != 0 || caption.Width != ClientSize.Width || PointToScreen(Point.Empty).Y - Bounds.Top > 1)
                        throw new InvalidOperationException("The caption did not cover the top after switching views.");
                    CaptureEditor(Path.Combine(Path.GetDirectoryName(image), $"caption-{theme}-{size.Width}.png"));
                }
            }
            SmokeAutosaveLifecycle();
            Console.WriteLine("Glass defaults, caption, offline memo and autosave lifecycle passed.");
        }

        private void SmokeAutosaveLifecycle()
        {
            ConfigureAutosave();
            var a = Path.Combine(projectState, "auto-a.ats.json");
            var b = Path.Combine(projectState, "auto-b.ats.json");
            var sheet = Sheet.New("自动保存 A");
            Storage.SaveProject(a, sheet, null);
            Storage.SaveProject(b, Sheet.New("自动保存 B"), null);
            OpenProject(a);
            history.Edit(next => next.Note = "后台防抖");
            RefreshNote();
            UpdateHeader(false);
            var watch = Stopwatch.StartNew();
            while (history.Dirty && watch.ElapsedMilliseconds < 5500)
            {
                Application.DoEvents();
                Thread.Sleep(10);
            }
            if (history.Dirty || Storage.Load(a).Note != "后台防抖" || watch.ElapsedMilliseconds < 1200)
                throw new InvalidOperationException("The background debounced write did not save a named file.");
            Console.WriteLine("Debounced background write committed in " + watch.ElapsedMilliseconds + " ms.");
            history.Edit(next => next.Note = "旧快照");
            RefreshNote();
            StartAutosave();
            history.Edit(next => next.Note = "最新版本");
            RefreshNote();
            if (!ResolveUnsaved()) throw new InvalidOperationException("An immediate project transition was blocked.");
            ShowRecent();
            OpenProject(b);
            if (Storage.Load(a).Note != "最新版本" || !string.IsNullOrEmpty(Storage.Load(b).Note))
                throw new InvalidOperationException("Transition wrote a stale snapshot or crossed project paths.");

            var external = Storage.Load(b);
            external.Note = "其他窗口";
            Storage.SaveProject(b, external, projectRevision);
            history.Edit(next => next.Note = "窗口冲突中的本地编辑");
            RefreshNote();
            if (FlushAutosave(false) || Storage.Load(b).Note != "其他窗口" ||
                ReadLocalRecord<RecoveryProject>(RecoveryPath)?.Sheet.Note != "窗口冲突中的本地编辑")
                throw new InvalidOperationException("A conflict overwrote the destination or lost the recovery snapshot.");
            history.MarkSaved();
            LoadSheet(Sheet.New("未命名工程"), null, "");
            history.Edit(next => next.Note = "仅本地恢复");
            RefreshNote();
            if (!FlushAutosave(false) || ReadLocalRecord<RecoveryProject>(RecoveryPath)?.Sheet.Note != "仅本地恢复")
                throw new InvalidOperationException("An unnamed project did not keep its recovery snapshot.");
            history.MarkSaved();
            OpenProject(a);
        }
    }
}
