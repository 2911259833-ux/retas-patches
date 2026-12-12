using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace AdvancedTimeSheet
{
    public sealed class RetiredDrawing
    {
        public string Layer;
        public Drawing Drawing;
    }

    internal sealed class NativeRefresh
    {
        internal readonly List<string> Conflicts = new List<string>();
        private readonly bool useNative;

        internal NativeRefresh(bool useNative) { this.useNative = useNative; }

        private T Pick<T>(T before, T local, T remote, string description)
        {
            var equals = EqualityComparer<T>.Default;
            if (equals.Equals(local, before) || equals.Equals(local, remote)) return remote;
            if (equals.Equals(remote, before)) return local;
            Conflicts.Add(description);
            return useNative ? remote : local;
        }

        private static Layer Find(Sheet sheet, string name) => sheet?.Layers.FirstOrDefault(
            layer => string.Equals(layer.Name, name, StringComparison.OrdinalIgnoreCase));

        internal Sheet Apply(Sheet current, NativeSnapshot fresh)
        {
            var old = current.Native;
            if (old == null || old.Fps <= 0 || !string.Equals(old.Target, fresh.Target, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("请先关联与当前律表对应的 SXF。");
            var baseline = current.PendingNativeImport ? null : NativeBridge.Import(old);
            var remote = NativeBridge.Import(fresh);
            var next = current.Copy();
            next.Native = fresh;
            next.PendingNativeImport = false;
            next.Fps = Pick(baseline?.Fps ?? 0, current.Fps, remote.Fps, "帧率");
            next.Frames = Pick(baseline?.Frames ?? 0, current.Frames, remote.Frames, "律表长度");
            if (next.Frames < current.Frames && current.Layers.Any(layer => new[] { false, true }.Any(animation =>
                Cells(layer, animation).Any(cell => cell.Key >= next.Frames &&
                    cell.Value != (Find(baseline, layer.Name)?.Cell(cell.Key, animation) ?? "")))))
            {
                Conflicts.Add("原生律表缩短，超出范围的格子有本地修改");
                if (!useNative) next.Frames = current.Frames;
            }
            next.Layers.Clear();
            foreach (var name in remote.Layers.Select(l => l.Name).Concat(current.Layers.Select(l => l.Name))
                .Distinct(StringComparer.OrdinalIgnoreCase))
            {
                var before = Find(baseline, name);
                var local = Find(current, name);
                var incoming = Find(remote, name);
                if (incoming == null)
                {
                    bool modified = before != null && !SameCells(before, local);
                    if (modified) Conflicts.Add(name + " · 原生图层已删除但本地有修改");
                    if (before == null || modified && !useNative)
                        next.Layers.Add(local.Copy());
                    else
                        foreach (var drawing in local.Drawings.Values.Where(d => d.Managed))
                            next.RetiredDrawings.Add(new RetiredDrawing { Layer = name, Drawing = drawing.Copy() });
                    continue;
                }
                if (local == null) { next.Layers.Add(incoming.Copy()); continue; }
                var layer = local.Copy();
                var bound = local.ActiveDrawings().Where(d => d.NativeLabel != null)
                    .ToLookup(d => d.NativeLabel, StringComparer.Ordinal);
                var remoteDrawings = new Dictionary<string, Drawing>();
                foreach (var item in incoming.ActiveDrawings())
                {
                    var matching = bound[item.NativeLabel].ToArray();
                    var draw = matching.Length == 1 ? layer.Drawings[matching[0].Id] : item.Copy();
                    remoteDrawings[item.Id] = draw;
                }
                foreach (bool animation in new[] { false, true })
                {
                    var frames = Cells(local, animation).Keys.Concat(Cells(incoming, animation).Keys);
                    if (before != null) frames = frames.Concat(Cells(before, animation).Keys);
                    foreach (int frame in frames.Distinct().OrderBy(f => f))
                    {
                        string a = before?.Cell(frame, animation) ?? "", b = local.Cell(frame, animation), c = incoming.Cell(frame, animation);
                        string value = Pick(a, b, c, name + (animation ? " · 动画 " : " · 原画 ") + (frame + 1) +
                            "帧（本地 " + b + " / 原生 " + c + "）");
                        if (frame >= next.Frames) value = "";
                        if (value == b) continue;
                        var source = animation && value.Length > 0 ? incoming.DrawingAtFrame(frame) : null;
                        Drawing drawing = source == null ? null : remoteDrawings[source.Id];
                        layer.Set(frame, animation, drawing?.Label ?? value, drawing);
                        if (animation) layer.ManualFrames.Remove(frame);
                    }
                }
                next.Layers.Add(layer);
            }
            foreach (var layer in next.Layers)
            {
                foreach (int frame in layer.Genga.Keys.Where(f => f >= next.Frames).ToArray()) layer.Set(frame, false, "");
                foreach (int frame in layer.Douga.Keys.Where(f => f >= next.Frames).ToArray()) layer.Set(frame, true, "");
                layer.ManualFrames.RemoveWhere(f => f >= next.Frames);
                if (layer.ManualTail >= next.Frames) layer.ManualTail = null;
            }
            if (Conflicts.Count == 0 || useNative) Storage.Validate(next);
            return next;
        }

        private static SortedDictionary<int, string> Cells(Layer layer, bool animation) => animation ? layer.Douga : layer.Genga;
        private static bool SameCells(Layer a, Layer b) => a.Genga.SequenceEqual(b.Genga) && a.Douga.SequenceEqual(b.Douga);
    }
}
