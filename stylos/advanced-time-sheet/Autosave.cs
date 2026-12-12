using System;
using System.Diagnostics;
using System.IO;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal sealed partial class Editor
    {
        private readonly Stopwatch autosaveClock = Stopwatch.StartNew();
        private Timer autosaveTimer;
        private Task<AutosaveResult> autosaveTask;
        private Sheet observedEdit, failedEdit;
        private string observedNote;
        private long firstEdit = -1, latestEdit;
        private bool autosavePaused, startingAutosave;
        private string autosaveError;

        private sealed class AutosaveResult
        {
            internal Sheet Version;
            internal string Path, Revision, Error;
            internal int Epoch;
            internal bool RecoveryWritten;
        }

        private void ConfigureAutosave()
        {
            autosaveTimer = new Timer();
            autosaveTimer.Tick += (_, __) => StartAutosave();
            FormClosed += (_, __) => {
                autosaveTimer.Dispose();
                autosaveTimer = null;
                DrainAutosave();
                ClearRecovery();
            };
        }

        private void ScheduleAutosave()
        {
            if (autosaveTimer == null || autosavePaused || startingAutosave || IsDisposed || Disposing) return;
            string note = shotNote.Text;
            bool pending = history.Dirty || note != (Current.Note ?? "");
            if (!pending || (projectPath == null && recoveryRevision == Current && note == (Current.Note ?? "")))
            {
                autosaveTimer.Stop();
                firstEdit = -1;
                return;
            }
            long now = autosaveClock.ElapsedMilliseconds;
            if (observedEdit != Current || observedNote != note || firstEdit < 0)
            {
                if (firstEdit < 0) firstEdit = now;
                latestEdit = now;
                observedEdit = Current;
                observedNote = note;
            }
            if (autosaveTask != null || failedEdit == Current && note == (Current.Note ?? "")) return;
            autosaveTimer.Stop();
            autosaveTimer.Interval = (int)Math.Max(1, Math.Min(latestEdit + 1500, firstEdit + 8000) - now);
            autosaveTimer.Start();
        }

        private void StartAutosave()
        {
            if (autosaveTimer == null || autosavePaused || autosaveTask != null) return;
            autosaveTimer.Stop();
            startingAutosave = true;
            try { CommitNote(); }
            finally { startingAutosave = false; }
            if (!history.Dirty || projectPath == null && recoveryRevision == Current) return;
            firstEdit = -1;
            var request = new AutosaveResult { Version = Current, Path = projectPath, Epoch = projectEpoch,
                Revision = projectRevision };
            var recovery = new RecoveryProject { Sheet = Current.Copy(), Path = request.Path, Revision = request.Revision };
            using (var process = Process.GetCurrentProcess())
            {
                recovery.ProcessId = process.Id;
                recovery.Started = process.StartTime.ToUniversalTime().Ticks;
            }
            string checkpoint = RecoveryPath;
            var work = autosaveTask = Task.Run(() => SaveSnapshot(request, recovery, checkpoint));
            work.ContinueWith(_ => {
                if (!IsHandleCreated || IsDisposed || Disposing) return;
                try { BeginInvoke(new Action(() => FinishAutosave(work))); }
                catch (InvalidOperationException) { /* The form closed before UI notification. */ }
            }, TaskScheduler.Default);
        }

        private static AutosaveResult SaveSnapshot(AutosaveResult request, RecoveryProject recovery, string checkpoint)
        {
            try
            {
                WriteLocal(checkpoint, recovery);
                request.RecoveryWritten = true;
            }
            catch (Exception error) when (IsLocalStateFailure(error)) { request.Error = error.Message; }
            if (request.Path == null) return request;
            try
            {
                string target = RequireProjectLocation(request.Path);
                if (!string.Equals(target, request.Path, StringComparison.OrdinalIgnoreCase))
                    throw new IOException("工程路径已改变。请重新打开或另存为。");
                recovery.Sheet.NativeRelativePath = ProjectFiles.Relative(Path.GetDirectoryName(target), recovery.Sheet.Native?.Target);
                recovery.Sheet.UseExternalNativePath = recovery.Sheet.Native != null && recovery.Sheet.NativeRelativePath == null;
                request.Revision = Storage.SaveProject(target, recovery.Sheet, request.Revision);
                request.Error = null;
            }
            catch (Exception error) when (IsLocalStateFailure(error) || error is InvalidDataException || error is ArgumentException)
            {
                request.Error = error.Message;
            }
            return request;
        }

        private void FinishAutosave(Task<AutosaveResult> work)
        {
            if (autosaveTask != work) return;
            autosaveTask = null;
            AutosaveResult result;
            try { result = work.GetAwaiter().GetResult(); }
            catch (Exception error)
            {
                autosaveError = error.Message;
                failedEdit = Current;
                hint.Text = "自动保存未完成。请保存或另存为。";
                UpdateStatusText();
                return;
            }
            if (result.Epoch != projectEpoch || !string.Equals(result.Path, projectPath, StringComparison.OrdinalIgnoreCase)) return;
            if (result.RecoveryWritten) recoveryRevision = result.Version;
            autosaveError = result.Error;
            failedEdit = result.Error == null ? null : result.Version;
            if (result.Error != null)
            {
                hint.Text = "自动保存未完成。请检查文件位置或另存为。";
                toolTips.SetToolTip(hint, result.Error);
            }
            else if (result.Path != null)
            {
                projectRevision = result.Revision;
                history.MarkSaved(result.Version);
                if (!history.Dirty && shotNote.Text == (Current.Note ?? "")) ClearRecovery();
                toolTips.SetToolTip(hint, null);
                QueueRecentProject(result.Path, result.Version);
            }
            UpdateHeader(false);
        }

        private void DrainAutosave()
        {
            var work = autosaveTask;
            if (work != null) FinishAutosave(work);
            autosaveTimer?.Stop();
        }

        private bool FlushAutosave(bool reportFailure)
        {
            grid.EndEdit();
            CommitNote();
            DrainAutosave();
            if (autosaveTimer == null || !history.Dirty) return true;
            StartAutosave();
            DrainAutosave();
            if (autosaveError == null) return true;
            if (reportFailure)
                Prompt(this, "自动保存失败。修改仍保留在此窗口，请使用「另存为」，或检查原路径后再试。\n\n" +
                    autosaveError, "高级摄影表", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return false;
        }

        private void ResetAutosaveState()
        {
            autosaveTimer?.Stop();
            firstEdit = -1;
            observedEdit = failedEdit = null;
            observedNote = autosaveError = null;
        }
    }
}
