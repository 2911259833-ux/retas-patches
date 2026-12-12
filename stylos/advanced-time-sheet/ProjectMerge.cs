using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace AdvancedTimeSheet
{
    public sealed class MergeReceipt
    {
        public string Id = Guid.NewGuid().ToString("N");
        public string When;
        public string Source;
        public string Contributor;
        public bool Undone;
        public List<string> Layers = new List<string>();
        public List<MergeReceiptRow> Rows = new List<MergeReceiptRow>();
        internal MergeReceipt WithUndone(bool value)
        {
            var copy = (MergeReceipt)MemberwiseClone();
            copy.Undone = value;
            return copy;
        }
    }

    public sealed class MergeReceiptRow
    {
        public string Person, PersonId, Layer;
        public List<string> Assigned = new List<string>();
        public List<string> Complete = new List<string>();
        public int NewlyComplete;
    }

    internal sealed class ProjectMerge
    {
        internal readonly List<string> Conflicts = new List<string>();
        internal readonly List<MergeReceiptRow> Imported = new List<MergeReceiptRow>();
        private readonly bool preferIncoming;
        private readonly HashSet<string> selectedLayers, selectedPeople;

        internal ProjectMerge(bool preferIncoming, IEnumerable<string> layers = null, IEnumerable<string> people = null)
        {
            this.preferIncoming = preferIncoming;
            if (layers != null) selectedLayers = new HashSet<string>(layers, StringComparer.OrdinalIgnoreCase);
            if (people != null) selectedPeople = new HashSet<string>(people);
        }

        private T Pick<T>(T current, T incoming, string description)
        {
            if (EqualityComparer<T>.Default.Equals(current, incoming)) return current;
            Conflicts.Add(description);
            return preferIncoming ? incoming : current;
        }

        internal Sheet Apply(Sheet current, Sheet incoming)
        {
            var next = current.Copy();
            if (selectedLayers == null)
            {
                next.Fps = Pick(current.Fps, incoming.Fps, "帧率");
                if (!string.IsNullOrEmpty(incoming.Note))
                    next.Note = current.Note == null ? incoming.Note : Pick(current.Note, incoming.Note, "镜头备注");
                if (!string.IsNullOrEmpty(incoming.Author))
                    next.Author = current.Author == null ? incoming.Author : Pick(current.Author, incoming.Author, "制表人");
            }
            foreach (var person in incoming.People.Where(item => selectedPeople == null || selectedPeople.Contains(item.Id)))
            {
                if (!next.People.Any(item => item.Id == person.Id))
                    next.People.Add(new Person { Id = person.Id, Name = person.Name, Color = person.Color });
            }

            bool sameNative = NativeBridge.MatchesSavedProject(current.Native, incoming.Native);
            bool sameProject = !string.IsNullOrEmpty(current.ProjectId) && current.ProjectId == incoming.ProjectId;
            var allIds = new HashSet<string>(next.Layers.SelectMany(l => l.Drawings.Keys));
            foreach (var other in incoming.Layers)
            {
                bool timing = selectedLayers == null || selectedLayers.Contains(other.Name);
                var layer = next.Layers.FirstOrDefault(item => string.Equals(item.Name, other.Name, StringComparison.OrdinalIgnoreCase));
                var oldActive = layer == null ? new HashSet<string>() : new HashSet<string>(layer.DrawingAt.Values);
                if (layer == null && timing)
                {
                    layer = new Layer { Name = other.Name };
                    next.Layers.Add(layer);
                }
                if (timing)
                {
                    next.Frames = Math.Max(next.Frames, incoming.Frames);
                    foreach (var cue in other.Genga)
                    {
                        string existing;
                        layer.Set(cue.Key, false, layer.Genga.TryGetValue(cue.Key, out existing)
                            ? Pick(existing, cue.Value, layer.Name + " 原画 · 第 " + (cue.Key + 1) + " 帧") : cue.Value);
                    }
                }

                var counterparts = new Dictionary<string, Drawing>();
                var activeIds = new HashSet<string>(other.DrawingAt.Values);
                var receiptDrawings = new List<Tuple<Drawing, Drawing, bool>>();
                foreach (var drawing in other.Drawings.Values)
                {
                    bool production = selectedPeople == null ||
                        drawing.Assignee != null && selectedPeople.Contains(drawing.Assignee);
                    if (!timing && (!production || !drawing.Managed)) continue;
                    Drawing local = null;
                    layer?.Drawings.TryGetValue(drawing.Id, out local);
                    if (local == null && layer != null && drawing.Origin != null)
                    {
                        var matching = layer.Drawings.Values.Where(item => item.Origin == drawing.Origin).Take(2).ToArray();
                        if (matching.Length == 1 && (sameProject || sameNative || other.DrawingAt.Any(cue =>
                            cue.Value == drawing.Id && layer.DrawingAtFrame(cue.Key)?.Id == matching[0].Id &&
                            other.Cell(cue.Key, false) == layer.Cell(cue.Key, false))))
                            local = matching[0];
                    }
                    if (local == null && layer != null && sameNative && drawing.NativeLabel != null)
                    {
                        var matching = layer.ActiveDrawings().Where(item => item.NativeLabel == drawing.NativeLabel).Take(2).ToArray();
                        if (matching.Length == 1) local = matching[0];
                    }
                    if (local == null && timing)
                    {
                        if (!layer.Drawings.Values.Any(item => item.Label == drawing.Label ||
                            drawing.Origin != null && item.Origin == drawing.Origin) && allIds.Add(drawing.Id))
                        {
                            var archived = next.RetiredDrawings.FirstOrDefault(record =>
                                record.Drawing.Id == drawing.Id && string.Equals(record.Layer, layer.Name, StringComparison.OrdinalIgnoreCase));
                            local = drawing.Copy();
                            local.Assignee = archived?.Drawing.Assignee;
                            local.Complete = archived?.Drawing.Complete ?? false;
                            if (!sameNative) local.NativeLabel = null;
                            layer.Drawings[local.Id] = local;
                        }
                        else Conflicts.Add(other.Name + "-" + drawing.Label + " · 画张身份不一致");
                    }
                    if (local == null)
                    {
                        if (production && drawing.Managed && !allIds.Contains(drawing.Id) &&
                            !next.RetiredDrawings.Any(item => item.Drawing.Id == drawing.Id))
                        {
                            next.RetiredDrawings.Add(new RetiredDrawing { Layer = other.Name, Drawing = drawing.Copy() });
                            Conflicts.Add(other.Name + "-" + drawing.Label + " · 制作记录待确认");
                        }
                        continue;
                    }
                    if (production && (timing || oldActive.Contains(local.Id)))
                    {
                        bool wasComplete = local.Complete;
                        if (local.Assignee == null) local.Assignee = drawing.Assignee;
                        else if (drawing.Assignee != null)
                            local.Assignee = Pick(local.Assignee, drawing.Assignee, layer.Name + "-" + local.Label + " · 人员");
                        if (local.Complete && !drawing.Complete)
                            Conflicts.Add(layer.Name + "-" + local.Label + " · 已完成记录保留");
                        local.Complete |= drawing.Complete;
                        if (activeIds.Contains(drawing.Id) && drawing.Assignee != null)
                            receiptDrawings.Add(Tuple.Create(drawing, local, drawing.Complete && !wasComplete));
                    }
                    counterparts[drawing.Id] = local;
                }

                if (timing)
                {
                    foreach (var cue in other.Douga)
                    {
                        Drawing mapped = null;
                        if (other.DrawingAt.TryGetValue(cue.Key, out string id) && !counterparts.TryGetValue(id, out mapped)) continue;
                        string label = mapped?.Label ?? cue.Value;
                        if (layer.Douga.TryGetValue(cue.Key, out string existing))
                        {
                            var oldDraw = layer.DrawingAtFrame(cue.Key);
                            if (existing == label && oldDraw != null && mapped != null && oldDraw.Id != mapped.Id)
                            {
                                Conflicts.Add(layer.Name + " 动画 · 第 " + (cue.Key + 1) + " 帧的画张身份不一致");
                                continue;
                            }
                            if (Pick(existing, label, layer.Name + " 动画 · 第 " + (cue.Key + 1) + " 帧") != label) continue;
                        }
                        layer.Set(cue.Key, true, label, mapped);
                        if (other.ManualFrames.Contains(cue.Key)) layer.ManualFrames.Add(cue.Key);
                    }

                    foreach (var reference in other.References)
                        layer.References[reference.Key] = layer.References.TryGetValue(reference.Key, out string existing)
                            ? Pick(existing, reference.Value, layer.Name + "-" + reference.Key + " · 参考文件") : reference.Value;
                }

                if (layer == null) continue;
                var finalExposures = new HashSet<string>(layer.DrawingAt.Values);
                next.RetiredDrawings.RemoveAll(item => finalExposures.Contains(item.Drawing.Id));
                foreach (var item in receiptDrawings)
                {
                    if (!finalExposures.Contains(item.Item2.Id) || item.Item2.Assignee != item.Item1.Assignee) continue;
                    Record(incoming.People.Single(person => person.Id == item.Item1.Assignee), layer.Name,
                        item.Item2.Label, item.Item1.Complete, item.Item3);
                }
            }
            Storage.Validate(next);
            return next;
        }

        private void Record(Person person, string layer, string label, bool complete, bool newlyComplete)
        {
            var row = Imported.FirstOrDefault(item => item.PersonId == person.Id && item.Layer == layer);
            if (row == null)
            {
                row = new MergeReceiptRow { Person = person.Name, PersonId = person.Id, Layer = layer };
                Imported.Add(row);
            }
            if (!row.Assigned.Contains(label)) row.Assigned.Add(label);
            if (complete && !row.Complete.Contains(label))
            {
                row.Complete.Add(label);
                if (newlyComplete) row.NewlyComplete++;
            }
        }
    }
}
