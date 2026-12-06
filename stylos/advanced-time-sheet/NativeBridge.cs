using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;

namespace AdvancedTimeSheet
{
    public sealed class NativeSnapshot
    {
        public string Target;
        public string Fingerprint;
        public string SourceFileHash;
        public string[][] Rows;
        public int Fps;
    }

    public sealed class NativeEdit
    {
        public string Layer;
        public int Frame;
        public int Column;
        public string Before;
        public string After;
        public bool Genga;
    }

    public sealed class NativePlan
    {
        public int Version = 1;
        public NativeSnapshot Baseline;
        public int Fps;
        public int Frames;
        public List<NativeEdit> Edits = new List<NativeEdit>();
    }

    public static class NativeBridge
    {
        private static readonly string[] Genga = { "原画", "原畫", "Genga", "Key Animation" };
        private static readonly string[] Douga = { "動画", "动画", "動畫", "Douga", "Inbetween", "In-between" };
        private static readonly Encoding NativeText = Encoding.GetEncoding(936, EncoderFallback.ExceptionFallback, DecoderFallback.ExceptionFallback);
        private static readonly Regex Numeric = new Regex(@"\A[1-9][0-9]*\z", RegexOptions.CultureInvariant);

        public static NativeSnapshot Read(string path, string target, int legacyCodePage)
        {
            byte[] bytes = File.ReadAllBytes(path);
            string contents;
            using (var stream = new MemoryStream(bytes))
            using (var reader = new StreamReader(stream, new UTF8Encoding(false, true), true))
            {
                try { contents = reader.ReadToEnd(); }
                catch (DecoderFallbackException) when (legacyCodePage != 0)
                {
                    contents = Encoding.GetEncoding(legacyCodePage, EncoderFallback.ExceptionFallback,
                                                    DecoderFallback.ExceptionFallback).GetString(bytes);
                }
            }
            return Snapshot(contents, target, FileHash(target), 0);
        }

        public static NativeSnapshot ReadSxf(string path)
        {
            string before = FileHash(path);
            if (before == null) throw new FileNotFoundException("找不到 STYLOS 摄影表。", path);
            string helper = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "AdvancedTimeSheetSxf.exe");
            if (!File.Exists(helper)) throw new FileNotFoundException("请将 AdvancedTimeSheetSxf.exe 放在编辑器旁。", helper);
            var start = new ProcessStartInfo(helper, "\"" + Path.GetFullPath(path) + "\"") {
                UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true,
                CreateNoWindow = true, StandardOutputEncoding = Encoding.GetEncoding(936,
                    EncoderFallback.ExceptionFallback, DecoderFallback.ExceptionFallback)
            };
            using (Process process = Process.Start(start))
            {
                var error = process.StandardError.ReadToEndAsync();
                string header = process.StandardOutput.ReadLine();
                string csv = process.StandardOutput.ReadToEnd();
                process.WaitForExit();
                if (process.ExitCode != 0)
                    throw new InvalidDataException("SXF 读取失败。\n" + error.GetAwaiter().GetResult().Trim());
                int fps;
                if (!int.TryParse(header, NumberStyles.None, CultureInfo.InvariantCulture, out fps) || fps < 1 || fps > 120)
                    throw new InvalidDataException("SXF 帧率超出支持范围。");
                if (FileHash(path) != before)
                    throw new InvalidDataException("读取时 SXF 已发生变化。请保存目标工程后重试。");
                return Snapshot(csv, path, before, fps);
            }
        }

        private static string FileHash(string target)
        {
            if (!File.Exists(target)) return null;
            using (var sha = SHA256.Create())
            using (var stream = File.OpenRead(target))
                return Convert.ToBase64String(sha.ComputeHash(stream));
        }

        private static NativeSnapshot Snapshot(string contents, string target, string sourceHash, int fps)
        {
            var rows = Tabular.Parse(contents, ',').ToArray();
            // In the single-layer native export the first header line ends in an extra comma.
            if (rows.Length >= 3 && rows[0].Length == 5 && rows[1].Length == 4 &&
                rows[0][4].Length == 0 && rows.Skip(1).All(r => r.Length == 4))
                rows[0] = rows[0].Take(4).ToArray();
            var snapshot = new NativeSnapshot {
                Target = target, Rows = rows, Fingerprint = Fingerprint(rows), SourceFileHash = sourceHash, Fps = fps
            };
            ValidateSnapshot(snapshot);
            return snapshot;
        }

        private static string Fingerprint(string[][] rows)
        {
            using (var sha = SHA256.Create())
                return Convert.ToBase64String(sha.ComputeHash(Encoding.UTF8.GetBytes(Tabular.Write(rows, ','))));
        }

        private static Dictionary<string, int> Columns(NativeSnapshot snapshot, string[] names)
        {
            var matches = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
            bool active = false;
            for (int col = 1; col < snapshot.Rows[0].Length; col++)
            {
                string header = snapshot.Rows[0][col].Trim();
                if (header.Length != 0) active = names.Contains(header, StringComparer.OrdinalIgnoreCase);
                if (!active) continue;
                string layer = snapshot.Rows[1][col].Trim();
                if (layer.Length == 0 || matches.ContainsKey(layer))
                    throw new InvalidDataException("STYLOS CSV 的图层为空或重名。");
                matches.Add(layer, col);
            }
            return matches;
        }

        public static void ValidateSnapshot(NativeSnapshot snapshot)
        {
            if (snapshot == null || string.IsNullOrWhiteSpace(snapshot.Target) || snapshot.Rows == null ||
                snapshot.Rows.Length < 3 || snapshot.Rows.Length > Sheet.MaxFrames + 2 ||
                snapshot.Rows[0] == null || snapshot.Rows[0].Length < 3 ||
                !new[] { "Frame", "帧", "フレーム" }.Contains(snapshot.Rows[0][0], StringComparer.OrdinalIgnoreCase) ||
                snapshot.Rows.Any(r => r == null || r.Length != snapshot.Rows[0].Length || r.Any(c => c == null)) ||
                snapshot.Fingerprint != Fingerprint(snapshot.Rows))
                throw new InvalidDataException("无法识别 STYLOS 的帧表头或 CSV 结构。");
            for (int row = 2; row < snapshot.Rows.Length; row++)
            {
                int frame;
                if (!int.TryParse(snapshot.Rows[row][0], NumberStyles.None, CultureInfo.InvariantCulture, out frame) ||
                    frame != row - 1)
                    throw new InvalidDataException("STYLOS CSV 帧号必须从 1 开始且连续。");
            }
            var key = Columns(snapshot, Genga);
            var animation = Columns(snapshot, Douga);
            if (key.Count == 0 || key.Count > Sheet.MaxLayers || !key.Keys.All(animation.ContainsKey) ||
                key.Count != animation.Count)
                throw new InvalidDataException("CSV 需要一一对应的原画和动画图层。");
        }

        public static Sheet Import(NativeSnapshot snapshot)
        {
            ValidateSnapshot(snapshot);
            var key = Columns(snapshot, Genga);
            var animation = Columns(snapshot, Douga);
            var sheet = new Sheet { Name = Path.GetFileNameWithoutExtension(snapshot.Target),
                                    Frames = snapshot.Rows.Length - 2, Native = snapshot,
                                    Fps = snapshot.Fps > 0 ? snapshot.Fps : 24 };
            foreach (var entry in key.OrderBy(column => column.Value))
            {
                var layer = new Layer { Name = entry.Key };
                sheet.Layers.Add(layer);
                var drawings = new Dictionary<string, Drawing>();
                for (int frame = 0; frame < sheet.Frames; frame++)
                {
                    string[] row = snapshot.Rows[frame + 2];
                    layer.Set(frame, false, row[entry.Value]);
                    string text = row[animation[entry.Key]];
                    Drawing drawing = null;
                    if (Symbols.IsDrawing(text))
                    {
                        string label = Symbols.Normalize(text);
                        if (!drawings.TryGetValue(label, out drawing))
                            drawings.Add(label, drawing = new Drawing { Label = label, NativeLabel = snapshot.Fps > 0 ? label : null });
                    }
                    layer.Set(frame, true, text, drawing);
                }
            }
            return sheet;
        }

        internal static void RecoverBindings(Sheet sheet)
        {
            var baseline = sheet.Native;
            if (baseline.Fps <= 0) return;
            var banks = Columns(baseline, Douga);
            foreach (var layer in sheet.Layers)
            {
                int column;
                if (!banks.TryGetValue(layer.Name, out column)) continue;
                foreach (var cue in layer.DrawingAt)
                {
                    var drawing = layer.Drawings[cue.Value];
                    if (drawing.NativeLabel == null && cue.Key < baseline.Rows.Length - 2 &&
                        Symbols.Normalize(baseline.Rows[cue.Key + 2][column]) == drawing.Label)
                        drawing.NativeLabel = drawing.Label;
                }
            }
        }

        // Review a bounded set of edits for manual entry using the native UI.
        // A CSV hit establishes a label, never the identity of an on-disk drawing.
        public static NativePlan Plan(Sheet sheet, NativeSnapshot fresh, string selectedLayer)
        {
            var baseline = sheet.Native;
            ValidateSnapshot(baseline);
            ValidateSnapshot(fresh);
            RequireSameTarget(baseline, fresh);
            if (baseline.Fingerprint != fresh.Fingerprint)
                throw new InvalidDataException("STYLOS 摄影表自导入后已变化。请重新导出并复核。");
            if (baseline.SourceFileHash != fresh.SourceFileHash)
                throw new InvalidDataException("磁盘上的 SXF 自导入后已变化。请重新导出并复核。");
            int oldFrames = baseline.Rows.Length - 2;
            if (sheet.Frames != oldFrames && (selectedLayer != null || fresh.Fps == 0))
                throw new InvalidDataException("独立表与 STYLOS 的帧数不同。");
            if (sheet.Frames != oldFrames && (sheet.Frames < 4 || sheet.Frames > 6000))
                throw new InvalidDataException("原生摄影表支持 4 至 6000 帧。");
            if (selectedLayer != null && baseline.Fps > 0 && sheet.Fps != baseline.Fps)
                throw new InvalidDataException("独立表与 STYLOS 的帧率不同。");
            var key = Columns(baseline, Genga);
            var animation = Columns(baseline, Douga);
            bool write = selectedLayer == null;
            var plan = new NativePlan { Baseline = baseline, Fps = write && sheet.Fps != baseline.Fps ? sheet.Fps : 0,
                Frames = write && sheet.Frames != oldFrames ? sheet.Frames : 0 };
            var targets = sheet.Layers.Where(l => write || l.Name == selectedLayer).ToArray();
            if (targets.Length == 0 || targets.Any(l => !key.ContainsKey(l.Name)) ||
                (write && (targets.Length != key.Count || !targets.Select(l => l.Name).SequenceEqual(key.OrderBy(p => p.Value).Select(p => p.Key)))))
                throw new InvalidDataException("摄影表图层名称与顺序必须和原工程一致。");
            foreach (var layer in targets)
            {
                var renamed = write ? layer.ActiveDrawings().FirstOrDefault(d =>
                    d.Locked && d.NativeLabel != null && d.NativeLabel != d.Label) : null;
                if (renamed != null)
                    throw new InvalidDataException(layer.Name + " 层原生画张 " + renamed.NativeLabel +
                        " 的文件按原编号绑定。请保留该编号，或在 STYLOS 中完成素材重命名后重新导入。");
                int keyColumn = key[layer.Name], column = animation[layer.Name];
                var known = new HashSet<string>(baseline.Rows.Skip(2).Select(row => row[column]).Where(value => Numeric.IsMatch(value)));
                for (int frame = 0; frame < sheet.Frames; frame++)
                {
                    string[] row = BaselineRow(baseline.Rows, frame + 2);
                    string original = layer.Cell(frame, false);
                    if (original != row[keyColumn] && original != Symbols.GengaText(row[keyColumn]))
                    {
                        if (!write) throw new InvalidDataException("原画栏已修改。人工交接单限动画栏。");
                        if (original == "|") original = "";
                        CheckReplacement(layer.Name + " 原画", frame, row[keyColumn], original, true);
                        if (original != row[keyColumn])
                            plan.Edits.Add(new NativeEdit { Frame = frame + 1, Layer = layer.Name,
                                Column = keyColumn, Before = row[keyColumn], After = original, Genga = true });
                    }
                    string next = layer.Cell(frame, true);
                    if (write && next == "|") next = "";
                    if (next == row[column]) continue;
                    if (write) CheckReplacement(layer.Name + " 动画", frame, row[column], next, false);
                    else if (!known.Contains(next) || !Numeric.IsMatch(row[column]))
                        throw new InvalidDataException(layer.Name + " 层第 " + (frame + 1) + " 帧涉及新画张或不支持的符号。");
                    plan.Edits.Add(new NativeEdit { Frame = frame + 1, Layer = layer.Name,
                                                   Column = column, Before = row[column], After = next });
                }
            }
            return plan;
        }

        private static string[] BaselineRow(string[][] baseline, int row)
        {
            if (row < baseline.Length) return baseline[row];
            var empty = Enumerable.Repeat("", baseline[0].Length).ToArray();
            empty[0] = Symbols.Number(row - 1);
            return empty;
        }

        private static void CheckReplacement(string bank, int frame, string before, string after, bool genga)
        {
            string position = bank + "第 " + (frame + 1) + " 帧";
            try { WireLabel(before, genga); }
            catch (ArgumentException) { throw new InvalidDataException(position + "的原值无法安全替换。"); }
            if (!Writable(after, genga))
                throw new InvalidDataException(position + "的新值超出 STYLOS 的编号、编码或符号范围。");
        }

        private static bool Writable(string text, bool genga)
        {
            if (text == null) return false;
            if (text == "" || text == "×" || (genga && (text == "○" || text == "●"))) return true;
            if (genga ? !Symbols.IsDrawing(text) : !Numeric.IsMatch(text)) return false;
            try { WireLabel(text, genga); return true; }
            catch (ArgumentException) { return false; }
        }

        private static string WireLabel(string text, bool genga)
        {
            if (text == "") return "-";
            if (text == "×") return "x";
            if (genga && text == "○") return "o";
            if (genga && text == "●") return "b";
            byte[] bytes = NativeText.GetBytes(text);
            if (bytes.Length > 8 || bytes.Contains((byte)0))
                throw new ArgumentException("Label exceeds native slot.");
            return "t" + BitConverter.ToString(bytes).Replace("-", "");
        }

        public static NativeSnapshot Write(Sheet sheet, out string backup)
        {
            if (sheet.Native == null || sheet.Native.Fps <= 0)
                throw new InvalidDataException("请先读取已保存的 SXF。");
            string target = sheet.Native.Target;
            var fresh = ReadSxf(target);
            var plan = Plan(sheet, fresh, null);
            backup = null;
            if (plan.Edits.Count == 0 && plan.Fps == 0 && plan.Frames == 0) return fresh;
            RequireClosed(target);
            string staged = target + "." + Guid.NewGuid().ToString("N") + ".ats-stage";
            string savedBackup = target + "." + Guid.NewGuid().ToString("N") + ".ats-backup";
            string digest = null;
            bool replaced = false;
            try
            {
                var ordered = Columns(fresh, Douga).OrderBy(p => p.Value).Select(p => p.Key).ToList();
                string helper = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "AdvancedTimeSheetSxf.exe");
                string args = "--stage \"" + Path.GetFullPath(target) + "\" \"" + Path.GetFullPath(staged) + "\" " + Symbols.Number(plan.Fps) + " " + Symbols.Number(plan.Frames);
                using (var process = Process.Start(new ProcessStartInfo(helper, args) {
                    UseShellExecute = false, CreateNoWindow = true,
                    RedirectStandardInput = true, RedirectStandardError = true
                }))
                {
                    var error = process.StandardError.ReadToEndAsync();
                    foreach (var edit in plan.Edits)
                        process.StandardInput.WriteLine("{0} {1} {2} {3} {4}", edit.Genga ? 0 : 1, ordered.IndexOf(edit.Layer),
                            edit.Frame - 1, WireLabel(edit.Before, edit.Genga), WireLabel(edit.After, edit.Genga));
                    process.StandardInput.Close();
                    process.WaitForExit();
                    if (process.ExitCode != 0)
                    {
                        string reason = error.GetAwaiter().GetResult().Trim();
                        if (reason.Contains("page objects") || reason.Contains("dialogue"))
                            throw new InvalidDataException("缩短会影响原生台词、摄影指示或画笔记录。请在 STYLOS 中处理这些记录后再缩短。\n" + reason);
                        throw new InvalidDataException("SXF 写入预检失败。 " + reason);
                    }
                }
                var candidate = ReadSxf(staged);
                digest = candidate.SourceFileHash;
                candidate.Target = target;
                if (Verify(plan, candidate, false).Count != 0)
                    throw new InvalidDataException("暂存摄影表与预期不符。");
                RequireClosed(target);
                if (FileHash(target) != fresh.SourceFileHash)
                    throw new IOException("原生摄影表已变化。请重新读取后再写入。");
                File.Replace(staged, target, savedBackup);
                replaced = true;
                if (!File.Exists(savedBackup) || FileHash(savedBackup) != fresh.SourceFileHash)
                    throw new IOException("写入前备份未通过原文件校验。请检查 " + savedBackup);
                var observed = ReadSxf(target);
                if (observed.SourceFileHash != digest || Verify(plan, observed, false).Count != 0)
                    throw new IOException("写入后的摄影表与预期不符。");
                backup = savedBackup;
                return observed;
            }
            catch
            {
                if (replaced)
                {
                    if (!File.Exists(savedBackup) || FileHash(savedBackup) != fresh.SourceFileHash)
                        throw new IOException("备份未通过校验，无法自动回滚。预期备份路径为 " + savedBackup);
                    if (!File.Exists(target) || FileHash(target) != digest)
                        throw new IOException("写入后检测到外部修改。写入前备份位于 " + savedBackup);
                    File.Copy(savedBackup, staged);
                    File.Replace(staged, target, null);
                }
                throw;
            }
            finally { if (File.Exists(staged)) File.Delete(staged); }
        }

        private delegate bool WindowVisitor(IntPtr window, IntPtr data);

        [DllImport("user32.dll")]
        private static extern bool EnumWindows(WindowVisitor visitor, IntPtr data);

        [DllImport("user32.dll")]
        private static extern bool EnumChildWindows(IntPtr root, WindowVisitor visitor, IntPtr data);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetClassName(IntPtr window, StringBuilder name, int capacity);

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern int GetWindowText(IntPtr window, StringBuilder name, int capacity);

        private static void RequireClosed(string target)
        {
            string name = Path.GetFileName(target);
            bool open = false;
            WindowVisitor inspect = (window, data) => {
                var buffer = new StringBuilder(1024);
                GetClassName(window, buffer, buffer.Capacity);
                if (buffer.ToString() != "CScoreWindow") return true;
                buffer.Clear();
                GetWindowText(window, buffer, buffer.Capacity);
                if (buffer.ToString().IndexOf(name, StringComparison.OrdinalIgnoreCase) < 0) return true;
                open = true;
                return false;
            };
            EnumWindows((window, data) => {
                if (!inspect(window, data)) return false;
                EnumChildWindows(window, inspect, data);
                return !open;
            }, IntPtr.Zero);
            if (open)
                throw new IOException("请先在 STYLOS 保存并关闭这个原生摄影表，再写入并重新打开。");
        }

        private static void RequireSameTarget(NativeSnapshot expected, NativeSnapshot observed)
        {
            if (!string.Equals(expected.Target, observed.Target, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("STYLOS 目标工程路径不一致。");
        }

        public static List<int> Verify(NativePlan plan, NativeSnapshot observed, bool rollback)
        {
            if (plan == null || plan.Version != 1 || plan.Edits == null)
                throw new InvalidDataException("交接单版本无效。");
            ValidateSnapshot(plan.Baseline);
            ValidateSnapshot(observed);
            RequireSameTarget(plan.Baseline, observed);
            if (rollback && plan.Baseline.SourceFileHash != observed.SourceFileHash)
                throw new InvalidDataException("恢复后的 SXF 与原始快照的文件摘要不同。");
            var actual = observed.Rows;
            var baseline = plan.Baseline.Rows;
            int plannedLength = plan.Frames == 0 ? baseline.Length : plan.Frames + 2;
            if (plan.Frames != 0 && (plan.Frames < 4 || plan.Frames > 6000))
                throw new InvalidDataException("交接单中的帧数无效。");
            if (actual.Length != (rollback ? baseline.Length : plannedLength) || actual[0].Length != baseline[0].Length)
                throw new InvalidDataException("STYLOS 回读的帧数或图层数量已变化。");
            var animation = Columns(plan.Baseline, Douga);
            var keys = Columns(plan.Baseline, Genga);
            var expected = new Dictionary<Tuple<int, int>, string>();
            foreach (var edit in plan.Edits)
            {
                int column;
                if (edit == null || edit.Layer == null || !(edit.Genga ? keys : animation).TryGetValue(edit.Layer, out column) ||
                    column != edit.Column || edit.Frame < 1 || edit.Frame > plannedLength - 2 ||
                    edit.Before != BaselineRow(baseline, edit.Frame + 1)[column] || edit.After == null ||
                    !Writable(edit.After, edit.Genga))
                    throw new InvalidDataException("交接单中的帧、图层或编号无效。");
                expected.Add(Tuple.Create(edit.Frame + 1, column), rollback ? edit.Before : edit.After);
            }
            var differences = new List<int>();
            int expectedFps = !rollback && plan.Fps != 0 ? plan.Fps : plan.Baseline.Fps;
            if (expectedFps != 0 && observed.Fps != expectedFps) differences.Add(0);
            for (int r = 0; r < actual.Length; r++)
            {
                var row = BaselineRow(baseline, r);
                for (int c = 0; c < row.Length; c++)
                {
                    string value;
                    if (!expected.TryGetValue(Tuple.Create(r, c), out value)) value = row[c];
                    if (actual[r][c] != value) { differences.Add(r - 1); break; }
                }
            }
            return differences;
        }
    }
}
