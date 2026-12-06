using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;

namespace AdvancedTimeSheet
{
    internal sealed class QuickFill
    {
        private readonly int firstNumber;
        private readonly int count;
        private string[] pattern;
        private readonly string followingKey;
        public readonly int Start;
        public readonly int Beats;
        public readonly int Length;
        public readonly bool Animation;
        public int Next { get { return Start + Length; } }

        public bool ContinuesKey { get { return followingKey != null; } }
        public int Required { get { return Next + (ContinuesKey ? 1 : 0); } }

        private QuickFill(int start, int beats, int count, int loops, int firstNumber, bool animation, string followingKey = null)
        {
            if (start < 0 || beats < 1 || count < (followingKey == null ? 1 : 0) || loops < 1 ||
                beats > Sheet.MaxFrames || count > Sheet.MaxFrames || loops > Sheet.MaxFrames)
                throw new InvalidDataException("填充范围超出可用帧数。");
            long length = (long)beats * count * loops;
            if (length + (followingKey == null ? 0 : 1) > Sheet.MaxFrames - start)
                throw new InvalidDataException("填充范围超出可用帧数。");
            Start = start;
            Beats = beats;
            Length = (int)length;
            Animation = animation;
            this.count = count;
            this.followingKey = followingKey;
            this.firstNumber = firstNumber;
        }

        public static QuickFill Inbetweens(int start, int drawings, int beats)
        {
            return new QuickFill(start, beats, drawings, 1, 0, false);
        }

        public static QuickFill ContinueKey(int start, int drawings, int beats, string label, int increment)
        {
            int current;
            if (increment < 1 || !int.TryParse(label, System.Globalization.NumberStyles.None,
                System.Globalization.CultureInfo.InvariantCulture, out current) || current < 1 ||
                (long)current + increment > 99999999)
                throw new InvalidDataException("自动续填需要一张整数编号的原画，以及有效的编号增量。");
            return new QuickFill(start, beats, drawings, 1, 0, false, Symbols.Number(current + increment));
        }

        public static int AutomaticBeats(Layer layer, int frame, bool animation)
        {
            if (animation) return layer.PreviousAnimationBeats(frame);
            int end = -1;
            foreach (int cue in layer.PreviousKeyCues(frame))
            {
                string value = Symbols.Normalize(layer.Cell(cue, false));
                if (Symbols.IsHold(value)) continue;
                if (end >= 0 && (Symbols.IsDrawing(value) || Symbols.IsInbetween(value))) return end - cue;
                end = cue;
            }
            return 2;
        }

        public static QuickFill Numbers(int start, int first, int last, int beats, int loops, bool animation = true)
        {
            if (first < 1 || last < first || last > 99999999)
                throw new InvalidDataException("动画编号需要是从小到大的正整数。");
            return new QuickFill(start, beats, last - first + 1, loops, first, animation);
        }

        public static QuickFill Repeat(Layer layer, bool animation, int first, int last, int loops)
        {
            var plan = new QuickFill(last + 1, 1, last-first+1, loops, 0, animation);
            plan.pattern = Enumerable.Range(first, plan.count).Select(f => layer.Cell(f, animation)).ToArray();
            if (Symbols.IsHold(Symbols.Normalize(plan.pattern[0])) || plan.pattern[0] == "")
                throw new InvalidDataException("请从一张画或明确的曝光起点开始框选循环。");
            return plan;
        }

        private string Cell(int frame)
        {
            int offset = frame - Start;
            if (pattern != null) return pattern[offset % count];
            if (offset % Beats != 0) return "";
            return firstNumber > 0 ? Symbols.Number(firstNumber + offset / Beats % count) : "○";
        }

        public int[] Conflicts(Layer layer)
        {
            var conflicts = (Animation ? layer.Douga : layer.Genga)
                .Where(cue => cue.Key >= Start && cue.Key < Next &&
                       layer.Cell(cue.Key, Animation) != Cell(cue.Key)).Select(cue => cue.Key);
            if (ContinuesKey && layer.Cell(Next, false) != "" && layer.Cell(Next, false) != followingKey)
                conflicts = conflicts.Concat(new[] { Next });
            if (Animation && Symbols.IsHold(Symbols.Normalize(layer.Cell(Next, true))))
                conflicts = conflicts.Concat(new[] { Next });
            if (Animation && Start > 0 && layer.Cell(Start, true) == "")
            {
                var exposure = layer.ExposureAtFrame(Start);
                if ((exposure.Kind == ExposureKind.Drawing && layer.Drawings[exposure.DrawingId].Label != Cell(Start)) ||
                    exposure.Kind == ExposureKind.Unknown)
                    conflicts = conflicts.Concat(new[] { Start });
            }
            return conflicts.ToArray();
        }

        public void Apply(Sheet sheet, int layerIndex, bool allowOverwrite)
        {
            if (Required > sheet.Frames && sheet.Native != null)
                throw new InvalidDataException("这里会超出原生摄影表的总帧数，请调整填充位置或张数。");
            Layer layer = sheet.Layers[layerIndex];
            var conflicts = Conflicts(layer);
            if (!allowOverwrite && conflicts.Length != 0)
                throw new InvalidDataException("填充范围含已有摄影表数据。");

            var labels = Animation ? layer.ActiveDrawings().ToDictionary(d => d.Label) : null;
            foreach (int frame in conflicts) layer.Set(frame, Animation, "");
            for (int frame = Start; frame < Next; frame += Beats)
            {
                string value = Cell(frame);
                Drawing drawing = null;
                if (Animation && Symbols.IsDrawing(value) && !labels.TryGetValue(value, out drawing))
                {
                    drawing = new Drawing { Label = value };
                    labels.Add(value, drawing);
                }
                layer.Set(frame, Animation, value, drawing);
            }
            if (ContinuesKey) layer.Set(Next, false, followingKey);
            // A blank native animation frame carries the last drawing forward.
            // Close the filled exposure at the boundary unless an existing cue ends it.
            if (Animation && Next < sheet.Frames && layer.Cell(Next, true) == "")
                layer.Set(Next, true, "×");
            sheet.Frames = Math.Max(sheet.Frames, Required);
        }
    }
}
