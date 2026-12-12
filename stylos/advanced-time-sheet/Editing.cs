using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace AdvancedTimeSheet
{
    public sealed class History
    {
        private readonly List<Sheet> undo = new List<Sheet>();
        private readonly Stack<Sheet> redo = new Stack<Sheet>();
        public Sheet Current { get; private set; }
        public Sheet Saved { get; private set; }
        public bool Dirty { get { return Current != Saved; } }
        public bool CanUndo { get { return undo.Count > 0; } }
        public bool CanRedo { get { return redo.Count > 0; } }

        public History(Sheet sheet) { Reset(sheet); }
        public void Reset(Sheet sheet)
        {
            undo.Clear();
            redo.Clear();
            Current = Saved = sheet;
        }
        public void MarkSaved() { Saved = Current; }
        internal void MarkSaved(Sheet snapshot) { Saved = snapshot; }
        public void MarkUnsaved() { Saved = null; }
        public void Commit(Sheet next)
        {
            if (undo.Count == 40) undo.RemoveAt(0);
            undo.Add(Current);
            redo.Clear();
            Current = next;
        }
        public void Edit(Action<Sheet> change)
        {
            Sheet next = Current.Copy();
            change(next);
            Commit(next);
        }
        internal Sheet Peek(bool forward)
        {
            return forward ? (CanRedo ? redo.Peek() : null) : (CanUndo ? undo[undo.Count - 1] : null);
        }

        public void Undo()
        {
            if (!CanUndo) return;
            redo.Push(Current);
            Current = RestoreMergeReceipts(undo[undo.Count - 1], Current);
            undo.RemoveAt(undo.Count - 1);
        }
        public void Redo()
        {
            if (!CanRedo) return;
            undo.Add(Current);
            Current = RestoreMergeReceipts(redo.Pop(), Current);
        }

        private static Sheet RestoreMergeReceipts(Sheet target, Sheet previous)
        {
            var ids = new HashSet<string>(target.MergeReceipts.Select(receipt => receipt.Id));
            var undone = previous.MergeReceipts.Where(receipt => !ids.Contains(receipt.Id)).ToArray();
            if (undone.Length == 0) return target;
            var copy = target.Copy();
            foreach (var receipt in undone) copy.MergeReceipts.Add(receipt.WithUndone(true));
            return copy;
        }
    }

    public static class Editing
    {
        public static void Fill(Sheet sheet, int frame, int column, IList<string[]> data, bool sameBank = false)
        {
            int width = data.Max(row => row.Length);
            int layers = sheet.Layers.Count;
            int end = sameBank && column < layers ? layers : layers * 2;
            if (frame < 0 || column < 0 || frame > Sheet.MaxFrames - data.Count ||
                column >= end || width > end - column)
                throw new InvalidDataException("粘贴区域超出图层或帧数上限。");
            sheet.Frames = Math.Max(sheet.Frames, frame + data.Count);
            for (int c = 0; c < width; c++)
            {
                int target = column + c;
                var layer = sheet.Layers[target % layers];
                bool douga = target >= layers;
                var labels = douga ? layer.ActiveDrawings().ToDictionary(d => d.Label) : null;
                for (int r = 0; r < data.Count; r++)
                {
                    if (c >= data[r].Length) continue;
                    string value = data[r][c];
                    Drawing assigned = null;
                    if (douga && Symbols.IsDrawing(value))
                    {
                        string label = Symbols.Normalize(value);
                        if (!labels.TryGetValue(label, out assigned))
                        {
                            assigned = new Drawing { Label = label };
                            labels.Add(label, assigned);
                        }
                    }
                    layer.Set(frame + r, douga, value, assigned);
                }
            }
        }

        public static void SetAnimation(Layer layer, int frame, int number, bool reuse)
        {
            if (number < 1 || number > 99999999) throw new InvalidDataException("动画编号需为 1 至 99999999。");
            string label = Symbols.Number(number);
            Drawing current = layer.DrawingAtFrame(frame);
            Drawing existing = layer.ActiveDrawings().FirstOrDefault(d => d.Label == label);
            if (reuse)
            {
                if (existing == null) throw new InvalidDataException("本层没有编号 " + label + "。");
                layer.Set(frame, true, label, existing);
                layer.ManualFrames.Add(frame);
                return;
            }
            if (existing != null && existing != current)
                throw new InvalidDataException("编号 " + label + " 已存在。用「指定复用…」引用已有画张，或选择空闲编号。");
            if (current == null)
            {
                layer.Set(frame, true, label, new Drawing { Label = label, Locked = true });
                layer.ManualFrames.Add(frame);
                return;
            }
            current.Label = label;
            current.Locked = true;
            foreach (var cue in layer.DrawingAt.Where(c => c.Value == current.Id).ToArray())
            {
                layer.Set(cue.Key, true, label, current);
                layer.ManualFrames.Add(cue.Key);
            }
        }

        public static int InsertAnimation(Sheet sheet, int index, int frame, int count, int beats, int first)
        {
            long length = (long)count * beats;
            if (frame < 0 || frame >= sheet.Frames || count < 1 || beats < 1 ||
                length > Sheet.MaxFrames - frame || first < 1 || (long)first + count - 1 > 99999999)
                throw new InvalidDataException("插入位置、编号或曝光范围超出上限。");
            var layer = sheet.Layers[index];
            int number;
            if (layer.ActiveDrawings().Any(d => int.TryParse(d.Label, out number) &&
                number >= first && (long)number < (long)first + count))
                throw new InvalidDataException("插入编号已由本层其他画张使用。请选择空闲编号。");
            int span = (int)length;
            var tail = layer.Douga.Where(c => c.Key >= frame)
                .Select(c => Tuple.Create(c.Key, c.Value, layer.DrawingAtFrame(c.Key))).ToArray();
            var resume = layer.ExposureAtFrame(frame);
            int required = frame + span;
            if (tail.Length != 0) required = Math.Max(required, tail.Last().Item1 + span + 1);
            if (layer.ExposureAtFrame(sheet.Frames - 1).Kind != ExposureKind.Empty) required = sheet.Frames + span;
            if (required > Sheet.MaxFrames) throw new InvalidDataException("插入会使镜头超出帧数上限。");
            if (required > sheet.Frames && sheet.Native != null)
                throw new InvalidDataException("后续曝光没有足够的原生帧数用于顺延。请先用「本卡时长」预留帧数，再执行插入。");
            if (resume.Kind == ExposureKind.Unknown && (layer.Cell(frame, true) == "" ||
                Symbols.IsHold(Symbols.Normalize(layer.Cell(frame, true)))))
                throw new InvalidDataException("此处是未知曝光的中间位置，请在实际曝光首帧插入。");

            foreach (var cue in tail) layer.Set(cue.Item1, true, "");
            foreach (var cue in tail) layer.Set(cue.Item1 + span, true, cue.Item2, cue.Item3);
            if (frame + span < Math.Max(required, sheet.Frames) && (tail.Length == 0 ||
                tail[0].Item1 > frame || Symbols.IsHold(Symbols.Normalize(tail[0].Item2))))
            {
                var prior = resume.DrawingId == null ? null : layer.Drawings[resume.DrawingId];
                layer.Set(frame + span, true, prior == null ? "×" : prior.Label, prior);
            }
            for (int i = 0; i < count; i++)
            {
                var drawing = new Drawing { Label = Symbols.Number(first + i), Locked = true };
                layer.Set(frame + i * beats, true, drawing.Label, drawing);
            }
            layer.ManualFrames.RemoveWhere(f => f >= frame);
            layer.ManualFrames.UnionWith(layer.Douga.Keys.TakeWhile(f => f < frame));
            layer.ManualTail = Math.Min(frame, layer.ManualTail ?? frame);
            sheet.Frames = Math.Max(sheet.Frames, required);
            return span;
        }

        private static bool HasKeyExposure(Layer layer, int frame)
        {
            string value = layer.Genga.LastOrDefault(c => c.Key <= frame &&
                !Symbols.IsHold(Symbols.Normalize(c.Value))).Value;
            return value != null && !Symbols.IsClear(Symbols.Normalize(value));
        }

        public static bool TrimsData(Sheet sheet, int frames)
        {
            return frames < sheet.Frames && sheet.Layers.Any(layer =>
                layer.Genga.Keys.Any(frame => frame >= frames) || layer.Douga.Keys.Any(frame => frame >= frames) ||
                layer.ExposureAtFrame(frames).Kind != ExposureKind.Empty || HasKeyExposure(layer, frames));
        }

        public static void Resize(Sheet sheet, int frames)
        {
            if (frames < 1 || frames > Sheet.MaxFrames) throw new InvalidDataException("镜头时长超出帧数上限。");
            foreach (var layer in sheet.Layers)
            {
                if (frames < sheet.Frames)
                {
                    foreach (int frame in layer.Genga.Keys.Where(f => f >= frames).ToArray()) layer.Set(frame, false, "");
                    foreach (int frame in layer.Douga.Keys.Where(f => f >= frames).ToArray()) layer.Set(frame, true, "");
                    layer.ManualFrames.RemoveWhere(f => f >= frames);
                    if (layer.ManualTail >= frames) layer.ManualTail = null;
                }
                if (frames > sheet.Frames)
                {
                    if (HasKeyExposure(layer, sheet.Frames - 1)) layer.Set(sheet.Frames, false, "×");
                    if (layer.ExposureAtFrame(sheet.Frames - 1).Kind != ExposureKind.Empty) layer.Set(sheet.Frames, true, "×");
                }
            }
            sheet.Frames = frames;
        }

        public static string ExportFrames(Sheet sheet)
        {
            return Tabular.Write(FrameRows(sheet), ',');
        }

        internal static IEnumerable<string[]> FrameRows(Sheet sheet)
        {
            yield return new[] { "帧" }.Concat(sheet.Layers.Select(l => "原画 " + l.Name))
                .Concat(sheet.Layers.Select(l => "动画 " + l.Name))
                .Concat(sheet.Layers.SelectMany(l => new[] { l.Name + " 画张 ID", l.Name + " 曝光状态" })).ToArray();
            foreach (int frame in Enumerable.Range(0, sheet.Frames))
                yield return new[] { Symbols.Number(frame + 1) }.Concat(sheet.Layers.Select(l => l.Cell(frame, false)))
                    .Concat(sheet.Layers.Select(l => l.Cell(frame, true))).Concat(sheet.Layers.SelectMany(l => {
                        Exposure exposure = l.ExposureAtFrame(frame);
                        return new[] { exposure.DrawingId, exposure.Kind.ToString() };
                    })).ToArray();
        }

        public static string ExportDrawings(Sheet sheet)
        {
            return Tabular.Write(Reports.Production(sheet), ',');
        }
    }
}
