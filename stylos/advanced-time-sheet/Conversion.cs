using System;
using System.Collections.Generic;
using System.Linq;
using System.Security.Cryptography;
using System.Text;

namespace AdvancedTimeSheet
{
    public sealed class Segment
    {
        public int Start;
        public int End;
        public string Pattern;
        internal string LegacyPattern;
        public List<int> Inbetweens;
        public string Occurrence { get { return Start + ":" + Pattern; } }
    }

    public sealed class Conversion
    {
        public readonly List<int> Unsupported = new List<int>();
        public readonly List<Drawing> Detached = new List<Drawing>();

        public static List<Segment> FindSegments(Layer layer, bool includeEmpty = false)
        {
            var result = new List<Segment>();
            var structure = new StringBuilder();
            var middle = new List<int>();
            int start = -1;
            string endpoint = "";
            foreach (var entry in layer.Genga)
            {
                int frame = entry.Key;
                string text = Symbols.Normalize(entry.Value);
                if (Symbols.IsDrawing(text))
                {
                    if (start >= 0 && (includeEmpty || middle.Count > 0))
                        result.Add(new Segment {
                            Start = start, End = frame, Inbetweens = new List<int>(middle),
                            Pattern = endpoint + ">" + text + "#" + middle.Count,
                            LegacyPattern = endpoint + ">" + text + "@" + (frame - start) + structure
                        });
                    start = frame;
                    endpoint = text;
                    middle.Clear();
                    structure.Clear();
                }
                else if (start >= 0 && (Symbols.IsInbetween(text) || Symbols.IsHold(text)))
                {
                    structure.Append(Symbols.IsHold(text) ? "|h" : "|i").Append(frame - start);
                    if (Symbols.IsInbetween(text)) middle.Add(frame);
                }
                else
                {
                    start = -1;
                    middle.Clear();
                    structure.Clear();
                }
            }
            return result;
        }

        private static IEnumerable<int> NumberingOrder(Layer layer, List<Segment> segments, List<int> events,
            Dictionary<int, string> origins)
        {
            if (events.Count == 0 || origins[events[0]] == "genga:1") return events;
            int anchor = events.FindIndex(frame => origins[frame] == "genga:1");
            if (anchor <= 0) return events;
            int firstKey = events.FindIndex(frame => origins[frame].StartsWith("genga:", StringComparison.Ordinal));
            bool leading = firstKey > 0;
            if (leading && layer.Genga.TakeWhile(c => c.Key < events[firstKey])
                .Any(c => Symbols.IsClear(Symbols.Normalize(c.Value)))) return events;
            int head = events[firstKey], one = events[anchor];
            var edges = segments.ToDictionary(s => s.Start);
            var visited = new HashSet<string> { origins[head] };
            Segment edge, closing = null;
            int position = head;
            while (edges.TryGetValue(position, out edge) && origins.ContainsKey(edge.End))
            {
                position = edge.End;
                if (origins[position] == origins[head]) { closing = edge; break; }
                if (!visited.Add(origins[position])) break;
            }
            bool closed = closing != null && closing.End > one && visited.Count > 1;
            bool partial = false;
            if (!closed && !leading && position > one)
            {
                int upBefore = 0, upAfter = 0;
                partial = true;
                for (int current = head; current != position; current = edges[current].End)
                {
                    int from, to;
                    int end = edges[current].End;
                    if (!int.TryParse(origins[current].Substring(6), out from) ||
                        !int.TryParse(origins[end].Substring(6), out to) ||
                        (end == one ? from <= 1 : (long)from + 1 != to))
                    { partial = false; break; }
                    if (end < one) upBefore++;
                    if (end > one) upAfter++;
                }
                partial &= upBefore >= 1 && upAfter >= 2;
            }
            if (leading)
            {
                // A head with only inbetweens can also end at the explicit anchor
                // without a repeated key. Do not rotate across a clear cue.
                if (!closed && (position != one || anchor != events.Count - 1))
                    return events;
                if (closed && !layer.SplitSegments.Contains(closing.Occurrence) &&
                    closing.Inbetweens.Count >= firstKey)
                {
                    int offset = closing.Inbetweens.Count - firstKey;
                    for (int i = 0; i < firstKey; i++)
                    {
                        string origin;
                        if (origins.TryGetValue(closing.Inbetweens[offset + i], out origin))
                            origins[events[i]] = origin;
                    }
                }
            }
            else if (!closed && !partial) return events;

            return closed
                ? events.Skip(anchor).TakeWhile(frame => frame < closing.End)
                    .Concat(events.Take(anchor)).Concat(events.SkipWhile(frame => frame < closing.End))
                : events.Skip(anchor).Concat(events.Take(anchor));
        }

        public static Conversion Apply(Layer layer, HashSet<int> scope = null, int frameCount = int.MaxValue)
        {
            if (scope != null) return ApplySelection(layer, scope, frameCount);
            return ConvertLayer(layer, null);
        }

        private static bool Supported(string text) =>
            Symbols.IsDrawing(text) || Symbols.IsInbetween(text) || Symbols.IsClear(text) || Symbols.IsHold(text);

        private static Conversion ConvertLayer(Layer layer, HashSet<int> scope)
        {
            var result = new Conversion();
            foreach (var entry in layer.Genga)
            {
                string text = Symbols.Normalize(entry.Value);
                if (!Supported(text) && (scope == null || scope.Contains(entry.Key)))
                    result.Unsupported.Add(entry.Key);
            }
            if (result.Unsupported.Count != 0) return result;

            var origins = new Dictionary<int, string>();
            var previousOrigins = new Dictionary<int, string>();
            var segments = FindSegments(layer, true);
            foreach (var segment in segments)
            {
                string legacyOccurrence = segment.Start + ":" + segment.LegacyPattern;
                bool split = layer.SplitSegments.Contains(segment.Occurrence) || layer.SplitSegments.Remove(legacyOccurrence);
                if (split) layer.SplitSegments.Add(segment.Occurrence);
                string pattern = split
                    ? "split:" + segment.Occurrence : "segment:" + segment.Pattern;
                string legacy = split ? "split:" + legacyOccurrence : "segment:" + segment.LegacyPattern;
                for (int i = 0; i < segment.Inbetweens.Count; i++)
                {
                    int frame = segment.Inbetweens[i];
                    origins.Add(frame, pattern + ":" + i);
                    previousOrigins.Add(frame, legacy + ":" + (frame - segment.Start));
                }
            }
            string looseContext = null;
            var previouslyActive = layer.ActiveDrawings().ToArray();
            var existing = layer.Drawings.Values.Where(d => d.Origin != null).ToDictionary(d => d.Origin);
            var manual = layer.Douga.Where(cue => layer.ManualFrames.Contains(cue.Key) ||
                (layer.ManualTail.HasValue && cue.Key >= layer.ManualTail.Value))
                .ToDictionary(cue => cue.Key, cue => Tuple.Create(cue.Value, layer.DrawingAtFrame(cue.Key)));
            var reserved = new HashSet<string>(previouslyActive.Where(d => d.Locked).Select(d => d.Label));
            var manualIds = new HashSet<string>(manual.Values.Where(c => c.Item2 != null).Select(c => c.Item2.Id));
            reserved.UnionWith(manual.Values.Where(c => c.Item2 != null).Select(c => c.Item2.Label));
            var allocated = new Dictionary<string, Drawing>();
            var claimed = new HashSet<string>();
            var events = new List<int>();
            foreach (var entry in layer.Genga)
            {
                int frame = entry.Key;
                if (layer.ManualFrames.Contains(frame) ||
                    (layer.ManualTail.HasValue && frame >= layer.ManualTail.Value)) continue;
                string text = Symbols.Normalize(entry.Value);
                if (Symbols.IsHold(text) || Symbols.IsClear(text) || !Supported(text)) continue;
                events.Add(frame);
                if (Symbols.IsDrawing(text)) origins[frame] = "genga:" + text;
                else if (!origins.ContainsKey(frame))
                {
                    if (looseContext == null)
                    {
                        string context = string.Join("\n", layer.Genga.Select(c => c.Key + ":" + Symbols.Normalize(c.Value)));
                        using (var sha = SHA256.Create())
                            looseContext = Convert.ToBase64String(sha.ComputeHash(Encoding.UTF8.GetBytes(context)));
                    }
                    origins[frame] = "inbetween:" + looseContext + ":" + frame;
                }
            }
            var previousUses = layer.DrawingAt.Values.ToLookup(id => id);
            var inferredOrigins = events.Where(frame => layer.DrawingAt.ContainsKey(frame))
                .GroupBy(frame => layer.DrawingAt[frame])
                .Where(group => layer.Drawings[group.Key].Origin == null && layer.Drawings[group.Key].NativeLabel != null &&
                    group.Count() == previousUses[group.Key].Count())
                .Select(group => new { id = group.Key, origins = group.Select(frame => origins[frame]).Distinct().ToArray() })
                .Where(item => item.origins.Length == 1)
                .GroupBy(item => item.origins[0])
                .Where(group => group.Count() == 1)
                .ToDictionary(group => group.Key, group => layer.Drawings[group.Single().id]);
            int number = 0;
            foreach (int frame in NumberingOrder(layer, segments, events, origins))
            {
                string origin = origins[frame];
                if (allocated.ContainsKey(origin)) continue;
                Drawing drawing;
                if (!existing.TryGetValue(origin, out drawing))
                {
                    string legacy;
                    if (!previousOrigins.TryGetValue(frame, out legacy) ||
                        !existing.TryGetValue(legacy, out drawing) || claimed.Contains(drawing.Id))
                    {
                        if (!inferredOrigins.TryGetValue(origin, out drawing) || claimed.Contains(drawing.Id) ||
                            manualIds.Contains(drawing.Id)) drawing = new Drawing();
                    }
                }
                claimed.Add(drawing.Id);
                drawing.Origin = origin;
                if (!drawing.Locked && !manualIds.Contains(drawing.Id))
                {
                    do { drawing.Label = Symbols.Number(++number); } while (reserved.Contains(drawing.Label));
                }
                if (origin.StartsWith("genga:", StringComparison.Ordinal))
                {
                    string text = origin.Substring(6);
                    string path;
                    if (layer.References.TryGetValue(text, out path) ||
                        layer.References.TryGetValue(Symbols.ReferenceSource(text), out path))
                        drawing.Reference = path;
                }
                allocated.Add(origin, drawing);
            }
            layer.ClearDouga();
            foreach (var entry in layer.Genga)
            {
                int frame = entry.Key;
                if (layer.ManualFrames.Contains(frame) ||
                    (layer.ManualTail.HasValue && frame >= layer.ManualTail.Value)) continue;
                string origin;
                if (origins.TryGetValue(frame, out origin))
                {
                    Drawing drawing = allocated[origin];
                    layer.Set(frame, true, drawing.Label, drawing);
                }
                else layer.Set(frame, true, entry.Value);
            }
            foreach (var cue in manual)
                layer.Set(cue.Key, true, cue.Value.Item2?.Label ?? cue.Value.Item1, cue.Value.Item2);
            var activeIds = new HashSet<string>(layer.DrawingAt.Values);
            result.Detached.AddRange(previouslyActive.Where(d => d.Managed && !activeIds.Contains(d.Id)));
            foreach (string id in layer.Drawings.Keys.ToArray())
                if (!activeIds.Contains(id) && !layer.Drawings[id].Managed && !layer.Drawings[id].Locked)
                    layer.Drawings.Remove(id);
            return result;
        }

        private static Conversion ApplySelection(Layer layer, HashSet<int> scope, int frameCount)
        {
            var entire = layer.Copy();
            var result = ConvertLayer(entire, scope);
            if (result.Unsupported.Count != 0) return result;
            var outsideIds = new HashSet<string>(layer.DrawingAt.Where(entry => !scope.Contains(entry.Key)).Select(entry => entry.Value));
            foreach (int frame in scope)
            {
                if (frame >= frameCount - 1 || scope.Contains(frame + 1)) continue;
                var exposure = layer.ExposureAtFrame(frame + 1);
                if (exposure.DrawingId != null) outsideIds.Add(exposure.DrawingId);
            }
            var outsideLabels = outsideIds.ToDictionary(id => layer.Drawings[id].Label, id => id);
            var cues = layer.Douga.Keys.Concat(entire.Douga.Keys).Where(scope.Contains).Distinct().OrderBy(frame => frame).ToArray();
            foreach (int frame in cues)
            {
                var draw = entire.DrawingAtFrame(frame);
                if (draw == null) continue;
                if (outsideIds.Contains(draw.Id) && layer.Drawings[draw.Id].Label != draw.Label ||
                    outsideLabels.TryGetValue(draw.Label, out string id) && id != draw.Id)
                    throw new InvalidOperationException("图层 " + layer.Name + " 的转记编号与选区外的画张冲突。请扩大选区后重试。");
                if (draw.Origin != null && layer.Drawings.Values.Any(item => item.Id != draw.Id && item.Origin == draw.Origin))
                    throw new InvalidOperationException("图层 " + layer.Name + " 的画张身份跨出选区。请扩大选区后重试。");
            }
            var before = layer.ActiveDrawings().Where(draw => draw.Managed).ToArray();
            var edges = scope.Where(frame => frame < frameCount - 1 && !scope.Contains(frame + 1))
                .OrderBy(frame => frame).Select(frame => {
                    var exposure = layer.ExposureAtFrame(frame + 1);
                    string text = exposure.Kind == ExposureKind.Empty ? "×" : layer.Cell(exposure.Start, true);
                    var drawing = exposure.DrawingId == null ? null : layer.Drawings[exposure.DrawingId];
                    return new { Frame = frame + 1, Exposure = exposure, Text = text, Drawing = drawing };
                }).ToArray();
            foreach (int frame in cues)
            {
                var draw = entire.DrawingAtFrame(frame);
                if (draw != null && outsideIds.Contains(draw.Id)) draw = layer.Drawings[draw.Id];
                layer.Set(frame, true, entire.Cell(frame, true), draw);
            }
            foreach (var edge in edges)
            {
                var after = layer.ExposureAtFrame(edge.Frame);
                string text = after.Kind == ExposureKind.Empty ? "×" : layer.Cell(after.Start, true);
                if (after.Kind != edge.Exposure.Kind || after.DrawingId != edge.Exposure.DrawingId || text != edge.Text)
                    layer.Set(edge.Frame, true, edge.Text, edge.Drawing);
            }
            var active = new HashSet<string>(layer.DrawingAt.Values);
            result.Detached.Clear();
            result.Detached.AddRange(before.Where(draw => !active.Contains(draw.Id)));
            return result;
        }
    }
}
