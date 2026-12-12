using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.Serialization.Json;
using System.Text;
using System.Security.Cryptography;
using System.Threading;

namespace AdvancedTimeSheet
{
    public static class Tabular
    {
        public static List<string[]> Parse(string text, char delimiter)
        {
            var rows = new List<string[]>();
            var row = new List<string>();
            var field = new StringBuilder();
            bool quoted = false;
            bool closed = false;
            bool endedRow = false;
            for (int i = 0; i < text.Length; i++)
            {
                char ch = text[i];
                endedRow = false;
                if (quoted)
                {
                    if (ch != '"') field.Append(ch);
                    else if (i + 1 < text.Length && text[i + 1] == '"') { field.Append(ch); i++; }
                    else { quoted = false; closed = true; }
                    continue;
                }
                if (ch == delimiter || ch == '\r' || ch == '\n')
                {
                    row.Add(field.ToString());
                    field.Clear();
                    closed = false;
                    if (ch == delimiter) continue;
                    if (ch == '\r' && i + 1 < text.Length && text[i + 1] == '\n') i++;
                    rows.Add(row.ToArray());
                    row.Clear();
                    endedRow = true;
                    if (rows.Count > Sheet.MaxFrames + 2) throw new InvalidDataException("表格超过帧数上限。");
                }
                else if (closed) throw new InvalidDataException("引号后需要分隔符或换行。");
                else if (ch == '"' && field.Length == 0) quoted = true;
                else field.Append(ch);
            }
            if (quoted) throw new InvalidDataException("表格存在未闭合的引号。");
            if (!endedRow || row.Count > 0)
            {
                row.Add(field.ToString());
                rows.Add(row.ToArray());
            }
            return rows;
        }

        public static string Write(IEnumerable<IEnumerable<string>> rows, char delimiter)
        {
            return string.Join("\r\n", rows.Select(row => string.Join(delimiter.ToString(), row.Select(value => {
                string text = value ?? "";
                return text.IndexOfAny(new[] { delimiter, '\r', '\n', '"' }) < 0
                    ? text : "\"" + text.Replace("\"", "\"\"") + "\"";
            }))));
        }
    }

    public static class Storage
    {
        public static byte[] Encode<T>(T value)
        {
            using (var stream = new MemoryStream())
            {
                new DataContractJsonSerializer(typeof(T)).WriteObject(stream, value);
                return stream.ToArray();
            }
        }

        public static T Decode<T>(byte[] bytes)
        {
            using (var stream = new MemoryStream(bytes))
                return (T)new DataContractJsonSerializer(typeof(T)).ReadObject(stream);
        }

        public static Sheet Load(string path)
        {
            string revision;
            return LoadProject(path, out revision);
        }

        public static Sheet LoadProject(string path, out string revision)
        {
            var bytes = File.ReadAllBytes(path);
            var sheet = Decode<Sheet>(bytes);
            Validate(sheet);
            revision = Fingerprint(bytes);
            if (string.IsNullOrEmpty(sheet.ProjectId))
            {
                sheet.LegacyIdentity = true;
                sheet.ProjectId = revision.Substring(0, 32).ToLowerInvariant();
            }
            return sheet;
        }

        private static string Fingerprint(byte[] bytes)
        {
            using (var hash = SHA256.Create())
                return BitConverter.ToString(hash.ComputeHash(bytes)).Replace("-", "");
        }

        public static string ProjectRevision(string path)
        {
            try { return Fingerprint(File.ReadAllBytes(path)); }
            catch (FileNotFoundException) { return null; }
            catch (DirectoryNotFoundException) { return null; }
        }

        public static string SaveProject(string path, Sheet sheet, string expected)
        {
            Validate(sheet);
            path = Path.GetFullPath(path);
            string key = Fingerprint(Encoding.UTF8.GetBytes(path.ToUpperInvariant()));
            using (var mutex = new Mutex(false, "Local\\RETAS.ATS." + key))
            {
                bool held = false;
                try
                {
                    try { held = mutex.WaitOne(3000); }
                    catch (AbandonedMutexException) { held = true; }
                    if (!held || ProjectRevision(path) != expected)
                        throw new IOException("工程已由其他窗口保存、移动或删除。请另存为，或重新打开后再编辑。");
                    byte[] bytes = Encode(sheet);
                    string revision = Fingerprint(bytes);
                    if (revision != expected) Save(path, bytes);
                    return revision;
                }
                finally { if (held) mutex.ReleaseMutex(); }
            }
        }

        public static void Validate(Sheet sheet)
        {
            if (sheet == null || sheet.Version != 1 || string.IsNullOrWhiteSpace(sheet.Name) ||
                sheet.Frames < 1 || sheet.Frames > Sheet.MaxFrames || sheet.Fps < 1 || sheet.Fps > 120 ||
                sheet.Layers == null || sheet.Layers.Count < 1 || sheet.Layers.Count > Sheet.MaxLayers ||
                sheet.People == null)
                throw new InvalidDataException("项目版本或镜头设置无效。");
            var people = new HashSet<string>();
            if (sheet.RetiredDrawings == null) sheet.RetiredDrawings = new List<RetiredDrawing>();
            if (sheet.MergeReceipts == null) sheet.MergeReceipts = new List<MergeReceipt>();
            foreach (var person in sheet.People)
                if (person == null || string.IsNullOrWhiteSpace(person.Id) || !people.Add(person.Id) ||
                    string.IsNullOrWhiteSpace(person.Name) || person.Color == null ||
                    !System.Text.RegularExpressions.Regex.IsMatch(person.Color, @"\A#[0-9a-fA-F]{6}\z"))
                    throw new InvalidDataException("人员编号、姓名或颜色无效。");
            var layerNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var allIds = new HashSet<string>();
            foreach (var layer in sheet.Layers)
            {
                if (layer == null || string.IsNullOrWhiteSpace(layer.Name) || !layerNames.Add(layer.Name) ||
                    layer.Genga == null || layer.Douga == null || layer.DrawingAt == null ||
                    layer.Drawings == null || layer.SplitSegments == null || layer.References == null)
                    throw new InvalidDataException("图层数据无效或存在重名。");
                if (layer.ManualFrames == null) layer.ManualFrames = new HashSet<int>();
                if (layer.ManualFrames.Any(f => f < 0 || f >= sheet.Frames) ||
                    layer.ManualTail < 0 || layer.ManualTail >= sheet.Frames)
                    throw new InvalidDataException("手动动画位置超出镜头长度。");
                var origins = new HashSet<string>();
                var activeLabels = new Dictionary<string, string>();
                foreach (var item in layer.Drawings)
                {
                    var drawing = item.Value;
                    if (drawing == null || item.Key != drawing.Id || string.IsNullOrEmpty(drawing.Id) ||
                        !allIds.Add(drawing.Id) || drawing.Label == null || !Symbols.IsDrawing(drawing.Label) ||
                        (drawing.Origin != null && !origins.Add(drawing.Origin)) ||
                        (drawing.Assignee != null && !people.Contains(drawing.Assignee)))
                        throw new InvalidDataException("画张身份或人员分配无效。");
                }
                foreach (var cell in layer.Genga.Concat(layer.Douga))
                    if (cell.Key < 0 || cell.Key >= sheet.Frames || string.IsNullOrEmpty(cell.Value))
                        throw new InvalidDataException("单元格超出镜头长度或为空。");
                foreach (var cell in layer.DrawingAt)
                {
                    Drawing drawing;
                    string label, prior;
                    if (!layer.Drawings.TryGetValue(cell.Value, out drawing) ||
                        !layer.Douga.TryGetValue(cell.Key, out label) || Symbols.Normalize(label) != drawing.Label ||
                        (activeLabels.TryGetValue(drawing.Label, out prior) && prior != drawing.Id))
                        throw new InvalidDataException("动画摄影表引用无效。");
                    activeLabels[drawing.Label] = drawing.Id;
                }
                foreach (var cell in layer.Douga)
                    if (Symbols.IsDrawing(cell.Value) && !layer.DrawingAt.ContainsKey(cell.Key))
                        throw new InvalidDataException("动画编号缺少画张引用。");
            }
            var archivedIds = new HashSet<string>();
            foreach (var item in sheet.RetiredDrawings)
            {
                var draw = item?.Drawing;
                if (string.IsNullOrWhiteSpace(item?.Layer) || draw == null || string.IsNullOrEmpty(draw.Id) ||
                    !archivedIds.Add(draw.Id) || draw.Label == null || !Symbols.IsDrawing(draw.Label) ||
                    draw.Assignee != null && !people.Contains(draw.Assignee))
                    throw new InvalidDataException("待确认的制作记录无效。");
            }
            var receiptIds = new HashSet<string>();
            foreach (var receipt in sheet.MergeReceipts)
                if (receipt == null || string.IsNullOrEmpty(receipt.Id) || !receiptIds.Add(receipt.Id) ||
                    receipt.Layers == null || receipt.Rows == null ||
                    receipt.Rows.Any(row => row == null || row.Assigned == null || row.Complete == null ||
                        row.NewlyComplete < 0 || row.NewlyComplete > row.Complete.Count))
                    throw new InvalidDataException("合并记录无效。");
            if (sheet.Native != null)
            {
                NativeBridge.ValidateSnapshot(sheet.Native);
                NativeBridge.RecoverBindings(sheet);
            }
        }

        public static void Save(string path, byte[] bytes)
        {
            string temp = Path.Combine(Path.GetDirectoryName(Path.GetFullPath(path)), Guid.NewGuid() + ".tmp");
            try
            {
                using (var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write))
                {
                    stream.Write(bytes, 0, bytes.Length);
                    stream.Flush(true);
                }
                if (File.Exists(path)) File.Replace(temp, path, null);
                else File.Move(temp, path);
            }
            finally { if (File.Exists(temp)) File.Delete(temp); }
        }

        public static void SaveText(string path, string text)
        {
            var utf8 = new UTF8Encoding(true);
            Save(path, utf8.GetPreamble().Concat(utf8.GetBytes(text)).ToArray());
        }
    }
}
