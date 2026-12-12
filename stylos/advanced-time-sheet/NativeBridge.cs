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
        private sealed class SxfHelper : IDisposable
        {
            private const string ResourceName = "AdvancedTimeSheet.Native.AdvancedTimeSheetSxf.exe";
            private readonly string folder;
            internal readonly string Executable;

            internal SxfHelper()
            {
                using (var resource = typeof(NativeBridge).Assembly.GetManifestResourceStream(ResourceName))
                {
                    if (resource == null) throw new InvalidDataException("程序缺少内置 SXF 工具，请重新安装高级摄影表。");
                    folder = Path.Combine(Path.GetTempPath(), "ATS-SXF-" + Guid.NewGuid().ToString("N"));
                    Executable = Path.Combine(folder, "AdvancedTimeSheetSxf.exe");
                    Directory.CreateDirectory(folder);
                    try
                    {
                        using (var file = new FileStream(Executable, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                            resource.CopyTo(file);
                    }
                    catch
                    {
                        Dispose();
                        throw;
                    }
                }
            }

            public void Dispose()
            {
                try
                {
                    File.Delete(Executable);
                    Directory.Delete(folder);
                }
                catch (IOException) { }
                catch (UnauthorizedAccessException) { }
            }
        }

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
            using (var helper = new SxfHelper())
                return ReadSxf(path, helper.Executable);
        }

        private static NativeSnapshot ReadSxf(string path, string helper)
        {
            string before = FileHash(path);
            if (before == null) throw new FileNotFoundException("找不到 STYLOS 摄影表。", path);
            var start = new ProcessStartInfo(helper, "\"" + Path.GetFullPath(path) + "\"") {
                UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(helper),
                RedirectStandardOutput = true, RedirectStandardError = true,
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

        internal static bool IsBoundFile(NativeSnapshot baseline, string path)
        {
            return baseline != null && baseline.Fps > 0 && !string.IsNullOrEmpty(baseline.SourceFileHash) &&
                baseline.SourceFileHash == FileHash(path);
        }

        internal static bool MatchesSavedProject(NativeSnapshot saved, NativeSnapshot fresh)
        {
            return saved != null && fresh != null && saved.Fps > 0 && saved.Fps == fresh.Fps &&
                !string.IsNullOrEmpty(saved.SourceFileHash) && saved.SourceFileHash == fresh.SourceFileHash &&
                !string.IsNullOrEmpty(saved.Fingerprint) && saved.Fingerprint == fresh.Fingerprint;
        }

        private static readonly string[][] NativeBanks = {
            new[] { "Key Animation", "原画", "原畫", "原" },
            new[] { "Inbetween", "動画", "动画", "動畫", "動画作業" }
        };

        private static string NativeBank(string target, bool animation)
        {
            string root = Path.GetDirectoryName(Path.GetFullPath(target));
            var folders = NativeBanks[animation ? 1 : 0].Select(name => Path.Combine(root, name))
                .Where(Directory.Exists).ToArray();
            if (folders.Length != 1) throw new InvalidDataException("无法唯一确认镜头的" + (animation ? "动画" : "原画") + "目录。");
            return folders[0];
        }

        internal static void AddRelativeBanks(string directory, string score, Dictionary<string, string> paths)
        {
            for (int i = 0; i < NativeBanks.Length; i++)
            {
                var banks = NativeBanks[i].Select(name => Path.Combine(Path.GetDirectoryName(score), name))
                    .Where(Directory.Exists).Take(2).ToArray();
                if (banks.Length != 1) continue;
                string relative = ProjectFiles.Relative(directory, banks[0]);
                if (relative != null) paths[i == 0 ? "Keys" : "DGA"] = relative;
            }
        }

        private static bool SinglePathComponent(string value)
        {
            return !string.IsNullOrWhiteSpace(value) && value != "." && value != ".." &&
                value.IndexOfAny(Path.GetInvalidFileNameChars()) < 0 && !value.EndsWith(".") && !value.EndsWith(" ");
        }

        internal static string ResolveDrawingFile(Sheet sheet, Layer layer, bool animation, string label, string projectFile = null)
        {
            if (!Symbols.IsDrawing(label)) throw new InvalidDataException("请选择有效的画张。");
            string reference;
            if (!animation && (layer.References.TryGetValue(label, out reference) ||
                layer.References.TryGetValue(Symbols.ReferenceSource(label), out reference)) && File.Exists(reference))
                return Path.GetFullPath(reference);
            string project = sheet.Native?.Target ?? projectFile;
            if (project == null || !SinglePathComponent(layer.Name))
                throw new InvalidDataException("缺少画张所属的工程或图层目录。");
            string directory = Path.Combine(NativeBank(project, animation), layer.Name);
            string index = Path.Combine(directory, "cfinfo.cf6");
            if (!File.Exists(index)) throw new FileNotFoundException("找不到图层的 STYLOS 画张登记表。", index);
            var matches = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (var record in ReadCatalog(index))
            {
                string file = record.Item1;
                if (Symbols.Normalize(record.Item2) != Symbols.Normalize(label) || !SinglePathComponent(file)) continue;
                string path = Path.Combine(directory, file);
                string extension = Path.GetExtension(path).ToLowerInvariant();
                if ((animation ? extension == ".dga" : new[] { ".dga", ".jpg", ".jpeg", ".png", ".tif",
                    ".tiff", ".bmp", ".tga", ".cpg" }.Contains(extension)) && File.Exists(path)) matches.Add(path);
            }
            if (matches.Count != 1)
                throw new InvalidDataException("无法唯一确认 " + layer.Name + " 层 " + label + " 对应的画张文件。");
            return matches.First();
        }

        internal static HashSet<string> LightTableLabels(string score, string layer, bool animation,
            HashSet<string> paths)
        {
            var labels = new HashSet<string>(StringComparer.Ordinal);
            if (!SinglePathComponent(layer) || paths.Count == 0) return labels;
            string directory = Path.Combine(NativeBank(score, animation), layer);
            if (!paths.Any(path => string.Equals(Path.GetDirectoryName(path), directory, StringComparison.OrdinalIgnoreCase)))
                return labels;
            var matches = new Dictionary<string, string>(StringComparer.Ordinal);
            foreach (var record in ReadCatalog(Path.Combine(directory, "cfinfo.cf6")))
            {
                if (!SinglePathComponent(record.Item1)) continue;
                string path = Path.Combine(directory, record.Item1);
                string label = Symbols.Normalize(record.Item2);
                if (matches.TryGetValue(label, out var prior) &&
                    !string.Equals(prior, path, StringComparison.OrdinalIgnoreCase))
                    matches[label] = null;
                else matches[label] = path;
            }
            foreach (var match in matches)
                if (match.Value != null && paths.Contains(match.Value)) labels.Add(match.Key);
            return labels;
        }

        private static IEnumerable<Tuple<string, string>> ReadCatalog(string path)
        {
            if (!File.Exists(path)) yield break;
            using (var stream = File.OpenRead(path))
            using (var reader = new BinaryReader(stream))
            {
                if (stream.Length > 64 * 1024 * 1024 || Encoding.ASCII.GetString(reader.ReadBytes(4)) != "CF06" ||
                    ReadBigEndian(reader, 2) > 0x1ff) throw new InvalidDataException("STYLOS 画张登记表格式不受支持。");
                long body = SectionEnd(reader, stream.Length);
                ReadBigEndian(reader, 4);
                uint count = ReadBigEndian(reader, 4);
                ReadBigEndian(reader, 4);
                if (count > 100000 || count > (body - stream.Position) / 12)
                    throw new InvalidDataException("STYLOS 画张登记表超出范围。");
                for (int i = 0; i < count; i++)
                {
                    long end = SectionEnd(reader, body);
                    string file = ReadCatalogString(reader, end);
                    string number = ReadCatalogString(reader, end);
                    if (end - stream.Position < 4) throw new InvalidDataException("STYLOS 画张登记记录不完整。");
                    stream.Position = end;
                    yield return Tuple.Create(file, number);
                }
            }
        }

        private static uint ReadBigEndian(BinaryReader reader, int bytes)
        {
            uint value = 0;
            for (int i = 0; i < bytes; i++) value = (value << 8) | reader.ReadByte();
            return value;
        }

        private static long SectionEnd(BinaryReader reader, long bound)
        {
            uint size = ReadBigEndian(reader, 4);
            long end = reader.BaseStream.Position + size;
            if (end > bound) throw new InvalidDataException("STYLOS 画张登记表不完整。");
            return end;
        }

        private static string ReadCatalogString(BinaryReader reader, long bound)
        {
            int size = (int)ReadBigEndian(reader, 2);
            if (size > bound - reader.BaseStream.Position) throw new InvalidDataException("STYLOS 画张登记记录不完整。");
            byte[] value = reader.ReadBytes(size);
            int end = Array.IndexOf(value, (byte)0);
            return Encoding.GetEncoding((int)GetACP()).GetString(value, 0, end < 0 ? value.Length : end);
        }

        [DllImport("kernel32.dll")]
        private static extern uint GetACP();

        internal static NativeSnapshot Snapshot(string contents, string target, string sourceHash, int fps)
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
            var sheet = new Sheet { ProjectId = Guid.NewGuid().ToString("N"),
                                    Name = Path.GetFileNameWithoutExtension(snapshot.Target),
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
            if (sheet.PendingNativeImport) throw new InvalidDataException("请先从关联的原生律表刷新。");
            if (sheet.Native == null || sheet.Native.Fps <= 0)
                throw new InvalidDataException("请先读取已保存的 SXF。");
            using (var helper = new SxfHelper())
                return Write(sheet, helper.Executable, out backup);
        }

        internal static void CheckNewLayerName(string name)
        {
            if (!SinglePathComponent(name) || NativeText.GetByteCount(name) > 8 ||
                Regex.IsMatch(name.Split('.')[0], @"\A(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\z", RegexOptions.IgnoreCase))
                throw new InvalidDataException("图层名称须为 1 至 8 个 STYLOS 编码字节，且可作为文件夹名称。");
        }

        internal static int CountLayerInsertions(Sheet sheet)
        {
            var existing = Columns(sheet.Native, Genga);
            return sheet.Layers.Count(layer => !existing.ContainsKey(layer.Name));
        }

        private static NativeSnapshot PrepareLayerStage(Sheet sheet, NativeSnapshot fresh, string helper, string structure,
            List<string> folders)
        {
            if (CountLayerInsertions(sheet) == 0) return fresh;
            RequireSameTarget(sheet.Native, fresh);
            if (!MatchesSavedProject(sheet.Native, fresh))
                throw new InvalidDataException("原生摄影表已变化。请重新核对后再插入图层。");
            var originals = Columns(fresh, Genga).OrderBy(p => p.Value).Select(p => p.Key).ToArray();
            var known = new HashSet<string>(originals, StringComparer.OrdinalIgnoreCase);
            if (!sheet.Layers.Where(layer => known.Contains(layer.Name)).Select(layer => layer.Name).SequenceEqual(originals))
                throw new InvalidDataException("现有图层的名称和顺序必须与原生摄影表一致。");
            var inserts = sheet.Layers.Select((layer, index) => new { layer, index })
                .Where(item => !known.Contains(item.layer.Name)).ToArray();
            foreach (var item in inserts)
            {
                CheckNewLayerName(item.layer.Name);
                if (item.layer.CreateNativeFolders || !item.layer.PendingNativeInsert)
                    foreach (bool animation in new[] { false, true })
                    {
                        string path = Path.Combine(NativeBank(fresh.Target, animation), item.layer.Name);
                        if (File.Exists(path) || Directory.Exists(path))
                            throw new IOException("同名素材路径已存在，未写入摄影表：" + path);
                        folders.Add(path);
                    }
            }
            string args = "--layers \"" + Path.GetFullPath(fresh.Target) + "\" \"" + Path.GetFullPath(structure) + "\"";
            using (var process = Process.Start(new ProcessStartInfo(helper, args) {
                UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = Path.GetDirectoryName(helper),
                RedirectStandardInput = true, RedirectStandardError = true
            }))
            {
                var error = process.StandardError.ReadToEndAsync();
                foreach (var item in inserts)
                    process.StandardInput.WriteLine("{0} {1}", item.index,
                        BitConverter.ToString(NativeText.GetBytes(item.layer.Name)).Replace("-", ""));
                process.StandardInput.Close();
                process.WaitForExit();
                if (process.ExitCode != 0)
                    throw new InvalidDataException("原生插层预检失败。 " + error.GetAwaiter().GetResult().Trim());
            }
            var expanded = ReadSxf(structure, helper);
            var originalKeys = Columns(fresh, Genga);
            var originalAnimation = Columns(fresh, Douga);
            var expandedKeys = Columns(expanded, Genga);
            var expandedAnimation = Columns(expanded, Douga);
            if (expanded.Fps != fresh.Fps || expanded.Rows.Length != fresh.Rows.Length ||
                !expandedKeys.OrderBy(pair => pair.Value).Select(pair => pair.Key).SequenceEqual(sheet.Layers.Select(l => l.Name)) ||
                !expandedAnimation.OrderBy(pair => pair.Value).Select(pair => pair.Key).SequenceEqual(sheet.Layers.Select(l => l.Name)))
                throw new InvalidDataException("原生插层回读的时长或图层顺序与预期不符。");
            foreach (string name in originals)
                for (int frame = 2; frame < fresh.Rows.Length; frame++)
                    if (fresh.Rows[frame][originalKeys[name]] != expanded.Rows[frame][expandedKeys[name]] ||
                        fresh.Rows[frame][originalAnimation[name]] != expanded.Rows[frame][expandedAnimation[name]])
                        throw new InvalidDataException("插层预检发现原有图层的数据发生变化。");
            expanded.Target = fresh.Target;
            return expanded;
        }

        private static NativeSnapshot Write(Sheet sheet, string helper, out string backup)
        {
            string target = sheet.Native.Target;
            var fresh = ReadSxf(target, helper);
            backup = null;
            string staged = target + "." + Guid.NewGuid().ToString("N") + ".ats-stage";
            string structure = staged + ".layers";
            string savedBackup = target + "." + Guid.NewGuid().ToString("N") + ".ats-backup";
            var folders = new List<string>();
            var created = new List<string>();
            string digest = null;
            bool replaced = false;
            bool committed = false;
            try
            {
                var expanded = PrepareLayerStage(sheet, fresh, helper, structure, folders);
                bool insert = expanded != fresh;
                if (insert) { sheet = sheet.Copy(); sheet.Native = expanded; }
                var plan = Plan(sheet, expanded, null);
                bool hasEdits = plan.Edits.Count != 0 || plan.Fps != 0 || plan.Frames != 0;
                if (!hasEdits && !insert) return fresh;
                RequireClosed(target);
                var ordered = Columns(expanded, Douga).OrderBy(p => p.Value).Select(p => p.Key).ToList();
                string args = "--stage \"" + Path.GetFullPath(insert ? structure : target) + "\" \"" + Path.GetFullPath(staged) + "\" " + Symbols.Number(plan.Fps) + " " + Symbols.Number(plan.Frames);
                if (!hasEdits) File.Move(structure, staged);
                else
                using (var process = Process.Start(new ProcessStartInfo(helper, args) {
                    UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = Path.GetDirectoryName(helper),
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
                var candidate = ReadSxf(staged, helper);
                digest = candidate.SourceFileHash;
                candidate.Target = target;
                if (Verify(plan, candidate, false).Count != 0)
                    throw new InvalidDataException("暂存摄影表与预期不符。");
                RequireClosed(target);
                if (FileHash(target) != fresh.SourceFileHash)
                    throw new IOException("原生摄影表已变化。请重新读取后再写入。");
                foreach (string folder in folders)
                {
                    if (Directory.Exists(folder) || File.Exists(folder)) throw new IOException("素材文件夹已被其他操作创建：" + folder);
                    Directory.CreateDirectory(folder);
                    created.Add(folder);
                }
                if (FileHash(target) != fresh.SourceFileHash)
                    throw new IOException("创建文件夹时原生摄影表已变化。请重新读取后再写入。");
                File.Replace(staged, target, savedBackup);
                replaced = true;
                if (!File.Exists(savedBackup) || FileHash(savedBackup) != fresh.SourceFileHash)
                    throw new IOException("写入前备份未通过原文件校验。请检查 " + savedBackup);
                var observed = ReadSxf(target, helper);
                if (observed.SourceFileHash != digest || Verify(plan, observed, false).Count != 0)
                    throw new IOException("写入后的摄影表与预期不符。");
                backup = savedBackup;
                committed = true;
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
            finally
            {
                if (File.Exists(staged)) File.Delete(staged);
                if (File.Exists(structure)) File.Delete(structure);
                if (!committed)
                    foreach (string folder in created)
                        try { Directory.Delete(folder); }
                        catch (IOException) { }
                        catch (UnauthorizedAccessException) { }
            }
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

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct DrawingRequest
        {
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Score;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string Drawing;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct CopyData
        {
            public UIntPtr Kind;
            public int Length;
            public IntPtr Data;
        }

        [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr sender,
            ref CopyData data, uint flags, uint timeout, out UIntPtr result);

        [DllImport("user32.dll")]
        private static extern bool SetForegroundWindow(IntPtr window);

        internal const uint CanvasQuery = 0x41545351, CanvasToggle = 0x41545354, CanvasFollow = 0x41545346;

        internal static bool DecodeCanvasRequest(IntPtr sender, IntPtr payload, out uint kind, out string score, out string drawing)
        {
            kind = 0;
            score = drawing = null;
            if (!IsStylosFrame(sender) || payload == IntPtr.Zero) return false;
            var packet = (CopyData)Marshal.PtrToStructure(payload, typeof(CopyData));
            kind = packet.Kind.ToUInt32();
            if (kind != CanvasQuery && kind != CanvasToggle && kind != CanvasFollow) return false;
            if (packet.Data == IntPtr.Zero || packet.Length != Marshal.SizeOf(typeof(DrawingRequest))) return false;
            var request = (DrawingRequest)Marshal.PtrToStructure(packet.Data, typeof(DrawingRequest));
            score = request.Score;
            drawing = request.Drawing;
            return true;
        }

        internal static Drawing FindCanvasDrawing(Sheet sheet, string file, out int layerIndex)
        {
            layerIndex = -1;
            if (sheet.Native == null || !File.Exists(file)) return null;
            string bank = NativeBank(sheet.Native.Target, true);
            string folder = Path.GetDirectoryName(file);
            if (!string.Equals(Path.GetDirectoryName(folder), bank, StringComparison.OrdinalIgnoreCase)) return null;
            layerIndex = sheet.Layers.FindIndex(layer => string.Equals(layer.Name, Path.GetFileName(folder), StringComparison.OrdinalIgnoreCase));
            if (layerIndex < 0) return null;
            var index = Path.Combine(folder, "cfinfo.cf6");
            var labels = ReadCatalog(index).Where(record => string.Equals(record.Item1, Path.GetFileName(file), StringComparison.OrdinalIgnoreCase))
                .Select(record => Symbols.Normalize(record.Item2)).Distinct().ToArray();
            if (labels.Length != 1) return null;
            var matches = sheet.Layers[layerIndex].ActiveDrawings()
                .Where(drawing => string.Equals(drawing.NativeLabel ?? drawing.Label, labels[0], StringComparison.Ordinal)).ToArray();
            return matches.Length == 1 ? matches[0] : null;
        }

        internal static bool IsStylosFrame(IntPtr window)
        {
            var name = new StringBuilder(40);
            return GetClassName(window, name, name.Capacity) != 0 && name.ToString() == "DrawFrameWnd";
        }

        [DllImport("user32.dll", CharSet = CharSet.Unicode)]
        private static extern IntPtr GetProp(IntPtr window, string key);

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);

        private static string AdjacentStylos()
        {
            var path = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "Stylos.exe");
            return File.Exists(path) ? path : null;
        }

        private static string StylosImage(IntPtr frame)
        {
            if (GetWindowThreadProcessId(frame, out uint pid) == 0) return null;
            try
            {
                using (var process = Process.GetProcessById((int)pid)) return ReadImage(process);
            }
            catch (ArgumentException) { return null; }
        }

        private static string ReadImage(Process process)
        {
            try { return process.MainModule?.FileName; }
            catch (Exception error) when (error is InvalidOperationException ||
                error is System.ComponentModel.Win32Exception || error is NotSupportedException) { return null; }
        }

        private static Process StartOrReuseStylos(string installed)
        {
            var processes = Process.GetProcessesByName(Path.GetFileNameWithoutExtension(installed));
            Process selected = null;
            try
            {
                var known = processes.Where(process => string.Equals(ReadImage(process), installed,
                    StringComparison.OrdinalIgnoreCase)).ToArray();
                if (known.Length > 1)
                    throw new InvalidOperationException("此安装目录有多个 STYLOS 进程正在启动。请从指定实例呼出高级摄影表。");
                if (known.Length == 1) selected = known[0];
                return selected ?? Process.Start(new ProcessStartInfo(installed) {
                    WorkingDirectory = Path.GetDirectoryName(installed), UseShellExecute = false });
            }
            finally
            {
                foreach (var process in processes)
                    if (process != selected) process.Dispose();
            }
        }

        internal static bool MatchesInstalledStylos(IntPtr frame)
        {
            var installed = AdjacentStylos();
            return installed == null || string.Equals(StylosImage(frame), installed, StringComparison.OrdinalIgnoreCase);
        }

        private static IntPtr[] StylosFrames()
        {
            var frames = new List<IntPtr>();
            EnumWindows((window, _) => {
                if (IsStylosFrame(window)) frames.Add(window);
                return true;
            }, IntPtr.Zero);
            return frames.ToArray();
        }

        private static ulong SendDrawingRequest(IntPtr frame, IntPtr sender, string score, string drawing, bool project = false, bool original = false, uint command = 0)
        {
            var request = new DrawingRequest { Score = score, Drawing = drawing };
            var data = new CopyData { Kind = new UIntPtr(command != 0 ? command : project ? 0x4154534au : original ? 0x4154534bu : 0x41545344u), Length = Marshal.SizeOf(typeof(DrawingRequest)) };
            data.Data = Marshal.AllocHGlobal(data.Length);
            try
            {
                Marshal.StructureToPtr(request, data.Data, false);
                UIntPtr result;
                uint timeout = drawing.Length == 0 ? 750u : 10000u;
                bool sent = SendMessageTimeout(frame, 0x004a, sender, ref data, 0x22, timeout, out result) != IntPtr.Zero;
                return sent ? result.ToUInt64() : 0;
            }
            finally { Marshal.FreeHGlobal(data.Data); }
        }

        internal static bool DecodeLightSnapshot(IntPtr sender, IntPtr payload, out string snapshot)
        {
            snapshot = null;
            if (payload == IntPtr.Zero || !IsStylosFrame(sender)) return false;
            var packet = (CopyData)Marshal.PtrToStructure(payload, typeof(CopyData));
            if (packet.Kind.ToUInt64() != 0x41545353u || packet.Data == IntPtr.Zero ||
                packet.Length <= 0 || packet.Length > 2200000 || packet.Length % 2 != 0) return false;
            snapshot = Marshal.PtrToStringUni(packet.Data, packet.Length / 2);
            return true;
        }

        internal static void QueryLightTable(string score, IntPtr owner, IntPtr sender)
        {
            if (owner != IntPtr.Zero && score.Length < 260)
                SendDrawingRequest(owner, sender, score, "", command: 0x4154534du);
        }

        internal static IntPtr UpdateLightTable(string file, string score, IntPtr owner, IntPtr sender,
            bool tracking, bool initialize, Func<bool> cancelled, int opacity = 0, bool remove = false)
        {
            if (string.IsNullOrEmpty(score) || !File.Exists(score) || file.Length >= 260 || score.Length >= 260)
                throw new InvalidOperationException("请先确认原生 SXF 与画张的路径。");
            if (owner == IntPtr.Zero)
            {
                var matches = StylosFrames().Where(frame => MatchesInstalledStylos(frame) &&
                    SendDrawingRequest(frame, sender, score, "") == 1).Take(2).ToArray();
                if (matches.Length == 1) owner = matches[0];
            }
            if (cancelled()) return IntPtr.Zero;
            if (!IsStylosFrame(owner)) throw new InvalidOperationException("请先在对应 STYLOS 实例打开本镜头的作画窗口。");
            uint command = 0x4154534cu;
            if (remove) command = 0x41545358u;
            else if (tracking) command = initialize ? 0x41545342u : 0x41545352u;
            else if (opacity == 30) command = 0x41545333u;
            else if (opacity == 50) command = 0x41545335u;
            ulong result = SendDrawingRequest(owner, sender, score, file, command: command);
            if (result == 1) return owner;
            if (result == 3) throw new InvalidOperationException("请确认参考画张位于本镜头目录，并可在 STYLOS 中打开。");
            if (result == 4) throw new InvalidOperationException("透光台的跟踪位置已变动。请切回原先的透光台组。");
            throw new InvalidOperationException("请在对应 STYLOS 实例打开本镜头的作画窗口和透光台。");
        }

        internal static IntPtr OpenDrawingFile(string drawing, string score, IntPtr owner, IntPtr sender, Func<bool> cancelled, bool original = false)
        {
            if (string.IsNullOrEmpty(score) || !File.Exists(score))
                throw new InvalidOperationException("未找到这个工程关联的原生 SXF。请先打开或重新定位对应镜头。");
            score = Path.GetFullPath(score);
            drawing = Path.GetFullPath(drawing);
            if (score.Length >= 260 || drawing.Length >= 260)
                throw new InvalidOperationException("画张或镜头路径超出此版本 STYLOS 的长度限制。");

            string installed = AdjacentStylos();
            var frames = StylosFrames();
            bool bound = owner != IntPtr.Zero && frames.Contains(owner);
            if (bound)
            {
                installed = StylosImage(owner) ?? installed;
                frames = new[] { owner };
            }
            else if (installed != null)
                frames = frames.Where(frame => string.Equals(StylosImage(frame), installed, StringComparison.OrdinalIgnoreCase)).ToArray();

            if (cancelled()) return IntPtr.Zero;
            var matches = frames.Where(frame => SendDrawingRequest(frame, sender, score, "") == 1).ToArray();
            if (matches.Length > 1)
                throw new InvalidOperationException("多个 STYLOS 实例打开了同一镜头。请从要作画的实例呼出高级摄影表。");
            IntPtr target = matches.FirstOrDefault();
            if (target == IntPtr.Zero)
            {
                if (installed == null)
                    throw new InvalidOperationException("无法确认此独立版对应的 STYLOS 安装。请从插件管理器安装后的目录运行，或先在 STYLOS 打开对应镜头。");
                if (frames.Length > 1)
                    throw new InvalidOperationException("此安装目录有多个 STYLOS 实例。请从指定实例的摄影表打开高级摄影表。");
                target = frames.FirstOrDefault();
                if (target == IntPtr.Zero)
                {
                    if (cancelled()) return IntPtr.Zero;
                    using (var process = StartOrReuseStylos(installed))
                    {
                        if (process == null) throw new InvalidOperationException("无法启动对应目录的 STYLOS。");
                        var wait = Stopwatch.StartNew();
                        while (!cancelled() && !process.HasExited && wait.ElapsedMilliseconds < 12000)
                        {
                            target = StylosFrames().FirstOrDefault(frame =>
                                GetWindowThreadProcessId(frame, out uint pid) != 0 && pid == process.Id &&
                                GetProp(frame, "Retas.ATS.Route.v2") != IntPtr.Zero);
                            if (target != IntPtr.Zero) break;
                            System.Threading.Thread.Sleep(125);
                        }
                    }
                }
                if (cancelled()) return IntPtr.Zero;
                if (target == IntPtr.Zero || GetProp(target, "Retas.ATS.Route.v2") == IntPtr.Zero)
                    throw new InvalidOperationException("指定 STYLOS 的高级摄影表桥接未就绪。请核对安装及原生弹窗。");

                ulong submitted = SendDrawingRequest(target, sender, score, drawing, project: true);
                if (submitted == 0)
                    throw new InvalidOperationException("STYLOS 未接受打开镜头请求。请检查原生窗口或保存提示。");
                var load = Stopwatch.StartNew();
                while (!cancelled() && load.ElapsedMilliseconds < 5000 &&
                    IsStylosFrame(target) && SendDrawingRequest(target, sender, score, "") != 1)
                    System.Threading.Thread.Sleep(125);
                if (cancelled()) return IntPtr.Zero;
                if (!IsStylosFrame(target) || SendDrawingRequest(target, sender, score, "") != 1)
                    throw new InvalidOperationException("未确认目标镜头已加载。请检查 STYLOS 中的提示。");
            }
            if (cancelled()) return IntPtr.Zero;
            ulong result = SendDrawingRequest(target, sender, score, drawing, original: original);
            if (result == 3)
                throw new InvalidOperationException("未切换画张。可能已取消原生保存确认，或当前作画窗口无法切换。");
            if (result == 2)
                throw new InvalidOperationException("打开请求已交给 STYLOS，但未能确认作画窗口。请查看当前 STYLOS 界面。");
            if (result != 1)
                throw new InvalidOperationException("无法打开这张画。请确认文件仍在镜头目录内，并且没有原生对话框阻塞。");
            SetForegroundWindow(target);
            return target;
        }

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
