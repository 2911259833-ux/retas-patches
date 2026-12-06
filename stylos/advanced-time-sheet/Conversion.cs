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

        public static Conversion Apply(Layer layer)
        {
            var result = new Conversion();
            foreach (var entry in layer.Genga)
            {
                string text = Symbols.Normalize(entry.Value);
                if (!Symbols.IsDrawing(text) && !Symbols.IsInbetween(text) &&
                    !Symbols.IsClear(text) && !Symbols.IsHold(text))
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
                if (Symbols.IsHold(text) || Symbols.IsClear(text)) continue;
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
                        drawing = new Drawing();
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
    }
}
