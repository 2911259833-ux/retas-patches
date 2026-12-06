using System;
using System.Collections.Generic;
using System.Linq;

namespace AdvancedTimeSheet
{
    internal enum DrawingRole { Unclassified, Key, Inbetween }

    internal sealed class DrawingEntry
    {
        public readonly string Id;
        public readonly List<int> Starts = new List<int>();
        public readonly SortedSet<string> Sources = new SortedSet<string>(StringComparer.Ordinal);
        public DrawingRole Role;
        public DrawingEntry(string id) { Id = id; }
        public string RoleText { get { return Role == DrawingRole.Key ? "原画对应" : Role == DrawingRole.Inbetween ? "中割" : "未分类"; } }
    }

    internal sealed class LayerDrawingList
    {
        public readonly DrawingEntry[] Entries;
        public readonly Dictionary<string, int> RowById = new Dictionary<string, int>();
        public LayerDrawingList(Layer layer)
        {
            var index = new Dictionary<string, DrawingEntry>();
            string held = null;
            foreach (var cue in layer.Douga)
            {
                if (Symbols.IsHold(Symbols.Normalize(cue.Value))) continue;
                string id;
                if (!layer.DrawingAt.TryGetValue(cue.Key, out id))
                {
                    held = null;
                    continue;
                }
                if (id == held) continue;
                DrawingEntry entry;
                if (!index.TryGetValue(id, out entry))
                    index.Add(id, entry = new DrawingEntry(id));
                entry.Starts.Add(cue.Key);
                held = id;
            }

            foreach (DrawingEntry entry in index.Values)
            {
                string origin = layer.Drawings[entry.Id].Origin ?? "";
                if (origin.StartsWith("genga:", StringComparison.Ordinal))
                {
                    entry.Sources.Add(origin.Substring(6));
                    entry.Role = DrawingRole.Key;
                }
                else if (origin.StartsWith("segment:", StringComparison.Ordinal) ||
                         origin.StartsWith("split:", StringComparison.Ordinal) ||
                         origin.StartsWith("inbetween:", StringComparison.Ordinal))
                    entry.Role = DrawingRole.Inbetween;
            }
            foreach (var cue in layer.Genga)
            {
                string id;
                DrawingEntry entry;
                if (!layer.DrawingAt.TryGetValue(cue.Key, out id) || !index.TryGetValue(id, out entry)) continue;
                string text = Symbols.Normalize(cue.Value);
                if (Symbols.IsDrawing(text))
                {
                    entry.Role = DrawingRole.Key;
                    entry.Sources.Add(text);
                }
                else if (entry.Role == DrawingRole.Unclassified && Symbols.IsInbetween(text))
                    entry.Role = DrawingRole.Inbetween;
            }

            Entries = index.Values.OrderBy(entry => layer.Drawings[entry.Id].Label,
                Comparer<string>.Create(CompareLabels)).ToArray();
            for (int i = 0; i < Entries.Length; i++) RowById.Add(Entries[i].Id, i);
        }

        private static int CompareLabels(string a, string b)
        {
            int endA = DigitEnd(a), endB = DigitEnd(b);
            if (endA > 0 && endB > 0)
            {
                string numberA = a.Substring(0, endA).TrimStart(new[] { '0' });
                string numberB = b.Substring(0, endB).TrimStart(new[] { '0' });
                int result = numberA.Length.CompareTo(numberB.Length);
                if (result != 0) return result;
                result = string.CompareOrdinal(numberA, numberB);
                if (result != 0) return result;
                result = string.CompareOrdinal(a.Substring(endA), b.Substring(endB));
                if (result != 0) return result;
            }
            return string.CompareOrdinal(a, b);
        }

        private static int DigitEnd(string value)
        {
            int i = 0;
            while (i < value.Length && value[i] >= '0' && value[i] <= '9') i++;
            return i;
        }
    }

    internal sealed class DrawingCounts
    {
        public static readonly string[] Headings = {
            "图层", "原画对应", "中割", "未分类", "总张数", "已完成", "未完成", "未分配"
        };

        public int Keys, Inbetweens, Unknown, Complete, Unassigned;
        public int Total { get { return Keys + Inbetweens + Unknown; } }

        public DrawingCounts() {}
        public DrawingCounts(Layer layer, LayerDrawingList list)
        {
            foreach (DrawingEntry entry in list.Entries)
            {
                if (entry.Role == DrawingRole.Key) Keys++;
                else if (entry.Role == DrawingRole.Inbetween) Inbetweens++;
                else Unknown++;
                Drawing drawing = layer.Drawings[entry.Id];
                if (drawing.Complete) Complete++;
                if (drawing.Assignee == null) Unassigned++;
            }
        }

        public void Add(DrawingCounts other)
        {
            Keys += other.Keys;
            Inbetweens += other.Inbetweens;
            Unknown += other.Unknown;
            Complete += other.Complete;
            Unassigned += other.Unassigned;
        }

        public string[] Row(string layer)
        {
            return new[] { layer, Symbols.Number(Keys), Symbols.Number(Inbetweens),
                Symbols.Number(Unknown), Symbols.Number(Total), Symbols.Number(Complete),
                Symbols.Number(Total - Complete), Symbols.Number(Unassigned) };
        }
    }

    internal sealed class DrawingCatalog
    {
        public readonly LayerDrawingList[] Layers;
        public DrawingCatalog(Sheet sheet) { Layers = sheet.Layers.Select(layer => new LayerDrawingList(layer)).ToArray(); }

        public IEnumerable<string[]> CountRows(Sheet sheet)
        {
            yield return DrawingCounts.Headings;
            var total = new DrawingCounts();
            for (int i = 0; i < Layers.Length; i++)
            {
                var count = new DrawingCounts(sheet.Layers[i], Layers[i]);
                total.Add(count);
                yield return count.Row(sheet.Layers[i].Name);
            }
            yield return total.Row("合计");
        }
    }
}
