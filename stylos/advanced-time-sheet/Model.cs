using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text.RegularExpressions;

namespace AdvancedTimeSheet
{
    public sealed class Person
    {
        public string Id = Guid.NewGuid().ToString("N");
        public string Name;
        public string Color;
    }

    public sealed class Drawing
    {
        public string Id = Guid.NewGuid().ToString("N");
        public string Label;
        public string Origin;
        public string NativeLabel;
        public string Reference;
        public string Assignee;
        public bool Complete;
        public bool Locked;
        public bool Managed { get { return Assignee != null || Complete; } }
        public Drawing Copy() { return (Drawing)MemberwiseClone(); }
    }

    public enum ExposureKind { Empty, Drawing, Unknown }

    public struct Exposure
    {
        public readonly int Start;
        public readonly ExposureKind Kind;
        public readonly string DrawingId;
        public Exposure(int start, ExposureKind kind, string drawingId = null)
        {
            Start = start;
            Kind = kind;
            DrawingId = drawingId;
        }
    }

    public sealed class Layer
    {
        public string Name;
        public bool PendingNativeInsert;
        public bool CreateNativeFolders;
        public SortedDictionary<int, string> Genga = new SortedDictionary<int, string>();
        public SortedDictionary<int, string> Douga = new SortedDictionary<int, string>();
        public Dictionary<int, string> DrawingAt = new Dictionary<int, string>();
        public Dictionary<string, Drawing> Drawings = new Dictionary<string, Drawing>();
        public HashSet<string> SplitSegments = new HashSet<string>();
        public Dictionary<string, string> References = new Dictionary<string, string>();
        public HashSet<int> ManualFrames = new HashSet<int>();
        public int? ManualTail;
        private Exposure[] exposures;
        private SortedSet<int> keyCues;
        private SortedSet<int> KeyCues
        {
            get
            {
                if (keyCues == null) keyCues = new SortedSet<int>(Genga.Keys);
                return keyCues;
            }
        }

        internal IEnumerable<int> PreviousKeyCues(int frame)
        {
            return frame < 0 ? Enumerable.Empty<int>() : KeyCues.GetViewBetween(0, frame).Reverse();
        }

        public string Cell(int frame, bool douga)
        {
            string text;
            return (douga ? Douga : Genga).TryGetValue(frame, out text)
                ? (douga ? Symbols.ClearText(text) : Symbols.GengaText(text)) : "";
        }

        public Drawing DrawingAtFrame(int frame)
        {
            string id;
            return DrawingAt.TryGetValue(frame, out id) ? Drawings[id] : null;
        }

        public Exposure ExposureAtFrame(int frame)
        {
            if (exposures == null)
            {
                var points = new List<Exposure> { new Exposure(0, ExposureKind.Empty) };
                foreach (var cue in Douga)
                {
                    string id;
                    string symbol = Symbols.Normalize(cue.Value);
                    if (Symbols.IsHold(symbol)) continue;
                    Exposure point = DrawingAt.TryGetValue(cue.Key, out id)
                        ? new Exposure(cue.Key, ExposureKind.Drawing, id)
                        : new Exposure(cue.Key, Symbols.IsClear(symbol) ? ExposureKind.Empty : ExposureKind.Unknown);
                    if (cue.Key == 0) points[0] = point;
                    else points.Add(point);
                }
                exposures = points.ToArray();
            }
            int left = 0, right = exposures.Length;
            while (left + 1 < right)
            {
                int middle = (left + right) / 2;
                if (exposures[middle].Start <= frame) left = middle;
                else right = middle;
            }
            return exposures[left];
        }

        internal int PreviousAnimationBeats(int frame)
        {
            ExposureAtFrame(frame);
            int left = 0, right = exposures.Length;
            while (left + 1 < right)
            {
                int middle = (left + right) / 2;
                if (exposures[middle].Start <= frame) left = middle;
                else right = middle;
            }
            for (int i = left - 1; i >= 0; i--)
                if (exposures[i].Kind == ExposureKind.Drawing) return exposures[i + 1].Start - exposures[i].Start;
            return 2;
        }

        internal void ClearDouga()
        {
            Douga.Clear();
            DrawingAt.Clear();
            exposures = null;
        }

        public void RenumberDrawings(int first, int last, int number)
        {
            Drawing selected = DrawingAtFrame(first);
            int old;
            if (selected == null || !int.TryParse(selected.Label, NumberStyles.None, CultureInfo.InvariantCulture, out old) ||
                number < 1 || last < first)
                throw new InvalidOperationException("请选择动画整数编号及有效的结束帧。");
            var changes = new Dictionary<string, string>();
            foreach (var cue in DrawingAt.Where(cue => cue.Key >= first && cue.Key <= last))
            {
                int existing;
                Drawing drawing = Drawings[cue.Value];
                if (!int.TryParse(drawing.Label, NumberStyles.None, CultureInfo.InvariantCulture, out existing))
                    throw new InvalidOperationException("所选范围包含非整数编号。");
                long next = (long)existing + number - old;
                if (next < 1 || next > 99999999)
                    throw new InvalidOperationException("调整后的编号超出范围。");
                changes[drawing.Id] = Symbols.Number((int)next);
            }
            if (DrawingAt.Any(cue => (cue.Key < first || cue.Key > last) && changes.ContainsKey(cue.Value)))
                throw new InvalidOperationException("有复用画张跨出所选范围。请扩大范围以包含它的所有位置。");
            var unchanged = new HashSet<string>(ActiveDrawings().Where(d => !changes.ContainsKey(d.Id)).Select(d => d.Label));
            string conflict = changes.Values.FirstOrDefault(unchanged.Contains);
            if (conflict != null)
                throw new InvalidOperationException("编号 " + conflict + " 已由范围外的画张使用。请选择空闲编号；若要引用已有画张，请用「指定复用」。");
            foreach (var change in changes)
            {
                Drawings[change.Key].Label = change.Value;
                Drawings[change.Key].Locked = true;
            }
            foreach (var cue in DrawingAt)
                if (changes.ContainsKey(cue.Value))
                {
                    Douga[cue.Key] = changes[cue.Value];
                    ManualFrames.Add(cue.Key);
                }
        }

        public void Set(int frame, bool douga, string text, Drawing known = null)
        {
            text = douga ? Symbols.ClearText(text) : Symbols.GengaText(text);
            var column = douga ? Douga : Genga;
            if (known == null && Cell(frame, douga) == text) return;
            if (text.Length == 0) column.Remove(frame);
            else column[frame] = text;
            if (!douga)
            {
                if (keyCues != null)
                {
                    if (text.Length == 0) keyCues.Remove(frame);
                    else keyCues.Add(frame);
                }
                return;
            }
            exposures = null;
            Drawing prior = DrawingAtFrame(frame);
            DrawingAt.Remove(frame);
            if (known == null && Symbols.IsDrawing(text))
            {
                string label = Symbols.Normalize(text);
                known = prior != null && prior.Label == label ? prior :
                    Drawings.Values.FirstOrDefault(d => d.Label == label && DrawingAt.ContainsValue(d.Id));
                if (known == null) known = new Drawing { Label = label };
            }
            if (known == null) return;
            Drawings[known.Id] = known;
            DrawingAt[frame] = known.Id;
        }

        public Layer Copy()
        {
            return new Layer {
                Name = Name, PendingNativeInsert = PendingNativeInsert, CreateNativeFolders = CreateNativeFolders,
                Genga = new SortedDictionary<int, string>(Genga),
                Douga = new SortedDictionary<int, string>(Douga),
                DrawingAt = new Dictionary<int, string>(DrawingAt),
                Drawings = Drawings.ToDictionary(x => x.Key, x => x.Value.Copy()),
                SplitSegments = new HashSet<string>(SplitSegments),
                References = new Dictionary<string, string>(References),
                ManualFrames = new HashSet<int>(ManualFrames), ManualTail = ManualTail,
                exposures = exposures
            };
        }

        public IEnumerable<Drawing> ActiveDrawings()
        {
            return DrawingAt.Values.Distinct().Select(id => Drawings[id]);
        }
    }

    public sealed class Sheet
    {
        public const int MaxFrames = 100000;
        public const int MaxLayers = 32;
        public int Version = 1;
        public string Name = "未命名镜头";
        internal bool LegacyIdentity;
        public string ProjectId;
        public string Author;
        public string NativeRelativePath;
        public bool UseExternalNativePath;
        public bool PendingNativeImport;
        public string Note;
        public int Frames = 144;
        public int Fps = 24;
        public List<Layer> Layers = new List<Layer>();
        public List<Person> People = new List<Person>();
        public NativeSnapshot Native;
        public NativeSnapshot DetachedNative;
        public List<RetiredDrawing> RetiredDrawings = new List<RetiredDrawing>();
        public List<MergeReceipt> MergeReceipts = new List<MergeReceipt>();
        public static Sheet New(string name = "未命名镜头", int frames = 144, int fps = 24, int layers = 1, string author = null)
        {
            var sheet = new Sheet { ProjectId = Guid.NewGuid().ToString("N"), Name = name, Frames = frames, Fps = fps, Author = author };
            for (int i = 0; i < layers; i++)
                sheet.Layers.Add(new Layer { Name = i < 26 ? ((char)('A' + i)).ToString() : "A" + (char)('A' + i - 26) });
            Storage.Validate(sheet);
            return sheet;
        }
        public Sheet Copy()
        {
            var copy = (Sheet)MemberwiseClone();
            copy.Layers = Layers.Select(layer => layer.Copy()).ToList();
            copy.People = People.Select(p => new Person { Id = p.Id, Name = p.Name, Color = p.Color }).ToList();
            copy.RetiredDrawings = RetiredDrawings.Select(item =>
                new RetiredDrawing { Layer = item.Layer, Drawing = item.Drawing.Copy() }).ToList();
            copy.MergeReceipts = new List<MergeReceipt>(MergeReceipts);
            return copy;
        }
        internal Sheet CopyLayer(int index)
        {
            var copy = (Sheet)MemberwiseClone();
            copy.Layers = new List<Layer>(Layers);
            copy.Layers[index] = Layers[index].Copy();
            return copy;
        }
        public void RemovePerson(string id)
        {
            People.RemoveAll(person => person.Id == id);
            foreach (var drawing in Layers.SelectMany(layer => layer.Drawings.Values))
                if (drawing.Assignee == id) drawing.Assignee = null;
            foreach (var item in RetiredDrawings)
                if (item.Drawing.Assignee == id) item.Drawing.Assignee = null;
        }
    }

    public static class Symbols
    {
        private static readonly Regex Label = new Regex(
            @"\A[0-9A-Za-zぁ-ゖァ-ヺ]+(?:\.[0-9]+[A-Za-z]*)?'*\z",
            RegexOptions.CultureInvariant);
        public static string Normalize(string text)
        {
            text = text.Trim().Trim('\ufeff', '\u200b').Trim().Replace('’', '\'').Replace('‘', '\'').Replace('′', '\'').Replace('＇', '\'');
            char[] normalized = null;
            for (int i = 0; i < text.Length; i++)
            {
                char c = text[i];
                if (!(c >= '０' && c <= '９') && !(c >= 'Ａ' && c <= 'Ｚ') &&
                    !(c >= 'ａ' && c <= 'ｚ') && c != '．' && c != '／' && c != '＼' && c != '｜') continue;
                if (normalized == null) normalized = text.ToCharArray();
                normalized[i] = (char)(c - 0xfee0);
            }
            return normalized == null ? text : new string(normalized);
        }
        private static readonly char[] RedrawSuffix = { '\'' };
        public static string ReferenceSource(string name) { return Normalize(name).TrimEnd(RedrawSuffix); }
        public static bool IsDrawing(string text) { return Label.IsMatch(Normalize(text)); }
        public static bool IsInbetween(string text) { return text == "●" || text == "-" || text == "○" || text == "/" || text == "\\"; }
        public static string ClearText(string text) { return text.Trim() == "*" ? "×" : text; }
        public static string GengaText(string text)
        {
            string symbol = Normalize(text);
            if (symbol == "-" || symbol == "●") return "●";
            return IsInbetween(symbol) ? "○" : ClearText(text);
        }
        public static bool IsHold(string text) { return text == "|"; }
        public static bool IsClear(string text) { return text == "×" || text == "*"; }
        public static string Number(int number) { return number.ToString(CultureInfo.InvariantCulture); }
    }

    public sealed class Statistics
    {
        public int Total;
        public int Complete;
        public int Unassigned;
        public int Pending { get { return Total - Complete; } }
        public double Ratio { get { return Total == 0 ? 0 : (double)Complete / Total; } }
        public static Statistics Count(IEnumerable<Drawing> drawings)
        {
            var result = new Statistics();
            foreach (var drawing in drawings)
            {
                result.Total++;
                if (drawing.Complete) result.Complete++;
                if (drawing.Assignee == null) result.Unassigned++;
            }
            return result;
        }
    }
}
