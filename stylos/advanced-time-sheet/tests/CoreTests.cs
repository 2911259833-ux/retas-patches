using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;

namespace AdvancedTimeSheet
{
    internal static class CoreTests
    {
        private static int passed;

        private static void Check(bool condition)
        {
            if (!condition) throw new InvalidOperationException("Assertion failed.");
        }

        private static void Run(string name, Action test)
        {
            try { test(); }
            catch (Exception ex) { throw new InvalidOperationException(name, ex); }
            passed++;
            Console.WriteLine("PASS " + name);
        }

        private static void Reject(Action operation)
        {
            try { operation(); }
            catch (InvalidDataException) { return; }
            throw new InvalidOperationException("Expected validation failure.");
        }

        private static Layer Genga(string text)
        {
            var layer = new Layer { Name = "A" };
            var cells = text.Split(' ');
            for (int i = 0; i < cells.Length; i++) layer.Set(i, false, cells[i]);
            return layer;
        }

        private static string Douga(Layer layer, int frames)
        {
            return string.Join(" ", Enumerable.Range(0, frames).Select(f => layer.Cell(f, true)));
        }

        private static void Example(string name, string genga, string expected)
        {
            Run(name, () => {
                Layer layer = Genga(genga);
                Check(Conversion.Apply(layer).Unsupported.Count == 0);
                Check(Douga(layer, genga.Split(' ').Length) == expected);
            });
        }

        private static void LegacyMerge(string directory)
        {
            string path = Path.Combine(Path.GetTempPath(), "ats-legacy-" + Guid.NewGuid() + ".ats.json");
            string original = Path.Combine(directory, "legacy-base.ats.json");
            string firstPath = Path.Combine(directory, "legacy-worker-0.ats.json");
            string secondPath = Path.Combine(directory, "legacy-worker-1.ats.json");
            byte[] unchanged = File.ReadAllBytes(firstPath);
            var timer = Stopwatch.StartNew();
            try
            {
                var project = Storage.Load(original);
                var first = Storage.Load(firstPath);
                var second = Storage.Load(secondPath);
                Check(project.LegacyIdentity && first.LegacyIdentity && first.ProjectId != second.ProjectId);
                project.Author = "新版制表人";
                Storage.SaveProject(path, project, null);
                project = Storage.Load(path);
                Check(!project.LegacyIdentity);
                var merged = new ProjectMerge(false).Apply(project, first);
                var next = new ProjectMerge(true);
                merged = next.Apply(merged, second);
                Check(next.Conflicts.Any(value => value.Contains("已完成记录保留")));
                byte[] once = Storage.Encode(merged);
                merged = new ProjectMerge(true).Apply(merged, second);
                Check(Storage.Encode(merged).SequenceEqual(once));
                Check(merged.People.Count == 2 && merged.People.Select(p => p.Name).Distinct().Count() == 1);
                var entries = merged.Layers[0].ActiveDrawings().ToArray();
                Check(entries.Length == 3 && entries.Count(d => d.Complete) == 2 &&
                    entries.Count(d => d.Assignee != null) == 2 && merged.Author == "新版制表人");
                Storage.SaveProject(path, merged, Storage.ProjectRevision(path));
                Check(Storage.Encode(Storage.Load(path)).SequenceEqual(once));
                Check(File.ReadAllBytes(firstPath).SequenceEqual(unchanged));
                var different = Sheet.New(project.Name);
                different.Layers[0].Set(0, true, "1");
                different.LegacyIdentity = true;
                Check(new ProjectMerge(true).Apply(project, different).ProjectId == project.ProjectId);
                File.WriteAllText(path, "{");
                try { Storage.Load(path); throw new InvalidOperationException("Invalid JSON was accepted."); }
                catch (System.Runtime.Serialization.SerializationException) { }
                Console.WriteLine(Path.GetFileName(directory) + " files: open, sequential merge, repeated merge and reopen passed in " + timer.ElapsedMilliseconds + " ms.");
            }
            finally { File.Delete(path); }
        }

        private static void Main(string[] args)
        {
            if (args.Length == 2 && args[0] == "--legacy-merge")
            {
                LegacyMerge(args[1]);
                return;
            }
            if (args.Length == 2 && args[0] == "--workbook-fixture")
            {
                File.WriteAllBytes(args[1], Workbook.Create(ReportFixture()));
                return;
            }
            if (args.Length == 3 && args[0] == "--real-workbook")
            {
                var sheet = NativeBridge.Import(NativeBridge.ReadSxf(args[1]));
                sheet.People.AddRange(new[] {
                    new Person { Name = "陈 小岚", Color = "#328BA2" },
                    new Person { Name = "山田 あおい", Color = "#6D86CB" },
                    new Person { Name = "Alex Rivera", Color = "#547A55" }
                });
                var layer = sheet.Layers[0];
                for (int i = 0; i < sheet.People.Count; i++)
                    layer.ActiveDrawings().ElementAt(i).Assignee = sheet.People[i].Id;
                int number = layer.ActiveDrawings().Select(d => int.TryParse(d.Label, out int n) ? n : 0).Max() + 1;
                Editing.Resize(sheet, sheet.Frames + 4);
                Editing.InsertAnimation(sheet, 0, 5, 1, 2, number);
                File.WriteAllBytes(args[2], Workbook.Create(sheet));
                Console.WriteLine("Real workbook written. Inserted drawing " + number);
                return;
            }
            Example("basic", "1 ○ ○ 2", "1 2 3 4");
            Example("non-one start", "3 ○ ○ 4", "1 2 3 4");
            Example("inbetween start", "○ ○ 2 ○ 3", "1 2 3 4 5");
            Example("repeat key", "1 ○ 2 ○ 1 ○ 3", "1 2 3 4 1 5 6");
            Example("key labels in descending order", "3 ○ 2 ○ 1", "1 2 3 4 5");
            Example("decimal", "1 ○ 1.5 ○ 2", "1 2 3 4 5");
            Example("alphabetic suffix", "1 ○ 1A ○ 2", "1 2 3 4 5");
            Example("repeat supplemental key", "1 1A ○ 1A 2", "1 2 3 2 4");
            Example("redraw prime normalization", "1 1’ 1 1′ 1' 1''", "1 2 1 2 2 3");
            Example("direction independence", "1 ○ 2 ○ 1", "1 2 3 4 1");
            Example("cycle", "1 ○ 2 ○ 1 ○ 2 ○ 1", "1 2 3 4 1 2 3 4 1");
            Example("different inbetween counts", "1 ○ 2 ○ 1 ○ ○ 2", "1 2 3 4 1 5 6 3");
            Example("same drawings at different exposure spacing", "1  ○ 2 ○ 1 ○  2", "1  2 3 4 1 2  3");
            Example("blank, explicit hold and clear", "1 |  ○ ×  2", "1 |  2 ×  3");
            Example("clear until next key", "1 *  2", "1 ×  2");
            Example("clear until next hollow or solid inbetween", "1 *  / *  - 2", "1 ×  2 ×  3 4");
            Example("mixed identifiers", "1 1.1 ○ 1.5 1A 1B 1' 1.1 01 1a", "1 2 3 4 5 6 7 2 8 9");
            Example("literal backslash", "7 \\ 9", "1 2 3");
            Example("native slash", "7 / 9", "1 2 3");
            Example("three-inbetween directed cycle", "1 ○ ○ ○ 2 ○ ○ ○ 1 ○ ○ ○ 2 ○ ○ ○ 1",
                    "1 2 3 4 5 6 7 8 1 2 3 4 5 6 7 8 1");
            Example("cycle begins at third key", "3 ○ ○ 1 ○ ○ 2 ○ ○ 3", "7 8 9 1 2 3 4 5 6 7");
            Example("lead inbetweens and terminal one", "○ ○ ○ 2 ○ ○ 1", "2 3 4 5 6 7 1");
            Example("cycle begins on a mid drawing", "○ ○ 3 ○ ○ 1 ○ ○ 2 ○ ○ 3", "5 6 7 8 9 1 2 3 4 5 6 7");
            Example("forward wrap confirmed by adjacent keys", "7 8 1 2 3", "4 5 1 2 3");
            Example("one numeric drop alone is not a cycle", "7 1 3 4", "1 2 3 4");
            Example("clear prevents joining a loop across exposures", "3 ○ 1 × 2 ○ 3", "1 2 3 × 4 5 1");
            Run("directed rotation keeps reusable identities and is undoable", () =>
            {
                var layer = Genga("3 ○ ○ 1 ○ ○ 2 ○ ○ 3");
                Conversion.Apply(layer);
                var prior = layer.DrawingAtFrame(1);
                prior.Complete = true;
                Conversion.Apply(layer);
                Check(layer.DrawingAtFrame(1).Id == prior.Id && layer.DrawingAtFrame(1).Complete &&
                    layer.DrawingAtFrame(1).Label == "8");
            });
            Run("automatic beats use the last completed valid exposure", () => {
                var layer = Genga("1   2 | ○");
                Check(QuickFill.AutomaticBeats(layer, 0, false) == 2);
                Check(QuickFill.AutomaticBeats(layer, 3, false) == 3);
                Check(QuickFill.AutomaticBeats(layer, 5, false) == 2);
                layer.Set(0, true, "1");
                layer.Set(2, true, "2");
                layer.Set(5, true, "×");
                Check(QuickFill.AutomaticBeats(layer, 2, true) == 2);
                Check(QuickFill.AutomaticBeats(layer, 8, true) == 3);
            });
            Run("assisted Genga +2, zero inbetweens, override and undo", () => {
                Sheet sheet = Sheet.New();
                sheet.Layers[0].Set(0, false, "1");
                var history = new History(sheet);
                var fill = QuickFill.ContinueKey(2, 3, 2, "1", 2);
                history.Edit(next => fill.Apply(next, 0, false));
                var layer = history.Current.Layers[0];
                Check(fill.Required == 9 && layer.Cell(8, false) == "3");
                Check(layer.Genga.Keys.SequenceEqual(new[] { 0, 2, 4, 6, 8 }));
                var zero = QuickFill.ContinueKey(10, 0, 2, "3", 2);
                history.Edit(next => zero.Apply(next, 0, false));
                Check(history.Current.Layers[0].Cell(10, false) == "5");
                var clash = QuickFill.ContinueKey(8, 0, 2, "3", 2);
                Reject(() => history.Edit(next => clash.Apply(next, 0, false)));
                Check(history.Current.Layers[0].Cell(8, false) == "3");
                history.Undo();
                Check(history.Current.Layers[0].Cell(10, false) == "");
            });
            Run("repair inserts a new identity without renumbering, moving other layers or losing exposure", () => {
                var sheet = Sheet.New();
                sheet.Layers.Add(Genga("1"));
                var layer = sheet.Layers[0];
                layer.Set(0, true, "6");
                layer.Set(2, true, "7");
                layer.Set(4, true, "8");
                layer.Set(7, true, "9");
                layer.Set(9, true, "×");
                string id = layer.DrawingAtFrame(4).Id;
                layer.Drawings[id].Complete = true;
                var history = new History(sheet);
                Reject(() => history.Edit(next => Editing.InsertAnimation(next, 0, 4, 1, 2, 8)));
                history.Edit(next => Editing.InsertAnimation(next, 0, 4, 1, 2, 16));
                var updated = history.Current.Layers[0];
                Check(updated.Douga.Values.SequenceEqual(new[] { "6", "7", "16", "8", "9", "×" }));
                Check(updated.DrawingAtFrame(6).Id == id && updated.DrawingAtFrame(6).Complete &&
                    updated.ExposureAtFrame(8).DrawingId == id && !updated.DrawingAtFrame(4).Complete);
                Check(history.Current.Layers[1].Cell(0, false) == "1");
                Conversion.Apply(updated);
                Check(updated.DrawingAtFrame(6).Id == id && updated.Cell(4, true) == "16");
                history.Undo();
                Check(history.Current.Layers[0].Cell(4, true) == "8");
            });
            Run("explicit reuse and locked labels survive conversion and JSON", () => {
                var sheet = Sheet.New();
                var layer = Genga("1 ○ 2 ○ 1");
                sheet.Layers[0] = layer;
                Conversion.Apply(layer);
                string id = layer.DrawingAtFrame(2).Id;
                layer.Drawings[id].Complete = true;
                Reject(() => Editing.SetAnimation(layer, 1, 3, false));
                Editing.SetAnimation(layer, 2, 16, false);
                Editing.SetAnimation(layer, 3, 16, true);
                Conversion.Apply(layer);
                Check(layer.DrawingAtFrame(2).Id == id && layer.DrawingAtFrame(3).Id == id &&
                    layer.DrawingAtFrame(3).Complete && layer.Cell(2, true) == "16");
                var loaded = Storage.Decode<Sheet>(Storage.Encode(sheet));
                Storage.Validate(loaded);
                Check(loaded.Layers[0].Drawings[id].Locked && loaded.Layers[0].ManualFrames.Contains(3));
            });
            Run("duration extension appends blank frames and shrinking retains drawing identity", () => {
                var sheet = Sheet.New();
                sheet.Frames = 8;
                var layer = sheet.Layers[0];
                layer.Set(3, false, "1");
                layer.Set(4, true, "7");
                var id = layer.DrawingAtFrame(4).Id;
                layer.Drawings[id].Complete = true;
                var history = new History(sheet);
                history.Edit(next => Editing.Resize(next, 12));
                Check(history.Current.Layers[0].ExposureAtFrame(8).Kind == ExposureKind.Empty);
                Check(Editing.TrimsData(history.Current, 6));
                history.Edit(next => Editing.Resize(next, 3));
                Check(history.Current.Layers[0].Drawings[id].Complete && history.Current.Layers[0].Douga.Count == 0);
                history.Undo();
                Check(history.Current.Layers[0].DrawingAtFrame(4).Id == id);
            });
            Run("quick inbetweens, occupied holds, and whole-operation undo", () => {
                Sheet sheet = Sheet.New();
                sheet.Layers[0].Set(0, false, "1");
                sheet.Layers[0].Set(3, false, "8");
                var history = new History(sheet);
                var fill = QuickFill.Inbetweens(2, 3, 2);
                Check(fill.Length == 6 && fill.Next == 8 && fill.Conflicts(sheet.Layers[0]).SequenceEqual(new[] { 3 }));
                Reject(() => history.Edit(next => fill.Apply(next, 0, false)));
                Check(!history.CanUndo);
                history.Edit(next => fill.Apply(next, 0, true));
                var layer = history.Current.Layers[0];
                Check(layer.Genga.Keys.SequenceEqual(new[] { 0, 2, 4, 6 }));
                Check(new[] { 2, 4, 6 }.All(frame => layer.Cell(frame, false) == "○"));
                Check(layer.Cell(8, false) == "");
                history.Undo();
                Check(history.Current.Layers[0].Cell(3, false) == "8");
                history.Redo();
                Check(history.Current.Layers[0].Genga.Keys.SequenceEqual(new[] { 0, 2, 4, 6 }));
            });
            Run("quick animation loops keep identities and close their final exposure", () => {
                Sheet sheet = Sheet.New();
                var layer = sheet.Layers[0];
                layer.Set(90, true, "1");
                var prior = layer.DrawingAtFrame(90);
                prior.Complete = true;
                Check(QuickFill.Numbers(0, 1, 6, 2, 1).Length == 12);
                var plan = QuickFill.Numbers(0, 1, 6, 2, 3);
                plan.Apply(sheet, 0, false);
                Check(plan.Length == 36 && layer.ActiveDrawings().Count() == 6);
                Check(layer.Douga.Take(18).Select(cue => cue.Value).SequenceEqual(
                    Enumerable.Range(0, 18).Select(i => Symbols.Number(i % 6 + 1))));
                Check(layer.ExposureAtFrame(35).DrawingId == layer.DrawingAtFrame(34).Id);
                Check(layer.ExposureAtFrame(36).DrawingId == null && layer.Cell(36, true) == "×");
                Check(layer.DrawingAtFrame(0).Id == prior.Id && layer.DrawingAtFrame(24).Complete);
                Check(layer.Genga.Count == 0);
                layer.Set(60, true, "2");
                QuickFill.Numbers(58, 1, 1, 2, 1).Apply(sheet, 0, false);
                Check(layer.Cell(60, true) == "2");
            });
            Run("key numbering and repeated selections preserve timing and drawing identity", () => {
                var sheet = Sheet.New();
                var layer = sheet.Layers[0];
                QuickFill.Numbers(0,1,2,2,1,false).Apply(sheet,0,false);
                layer.Set(2,false,"○");
                QuickFill.Repeat(layer,false,0,3,2).Apply(sheet,0,false);
                Check(layer.Genga.Keys.SequenceEqual(new[] {0,2,4,6,8,10}));
                Check(layer.Cell(10,false) == "○" && layer.Douga.Count == 0);
                layer.Set(0,true,"7"); layer.Set(2,true,"3");
                var original = layer.DrawingAtFrame(0);
                var repeated = QuickFill.Repeat(layer,true,0,3,2);
                Check(repeated.Conflicts(layer).Contains(4));
                repeated.Apply(sheet,0,true);
                Check(layer.ActiveDrawings().Count() == 2 && layer.DrawingAtFrame(8).Id == original.Id);
                Check(layer.Cell(7,true) == "" && layer.Cell(12,true) == "×");
            });
            Run("drawing list merges contiguous references and sorts actual labels", () => {
                Sheet sheet = Sheet.New();
                var layer = sheet.Layers[0];
                layer.Set(16, false, "2.5′");
                layer.Set(16, true, "5");
                layer.Set(18, true, "5");
                layer.Set(20, true, "×");
                layer.Set(40, true, "5");
                layer.Set(44, true, "×");
                layer.Set(64, true, "5");
                layer.Set(72, true, "10");
                layer.Set(80, false, "○");
                layer.Set(80, true, "2");
                sheet.Layers.Add(new Layer { Name = "B" });
                sheet.Layers[1].Set(99, true, "5");
                var catalog = new DrawingCatalog(sheet);
                var entries = catalog.Layers[0].Entries;
                Check(entries.Select(entry => layer.Drawings[entry.Id].Label).SequenceEqual(new[] { "2", "5", "10" }));
                Check(entries[0].Role == DrawingRole.Inbetween && entries[2].Role == DrawingRole.Unclassified);
                Check(entries[1].Role == DrawingRole.Key && entries[1].Sources.Single() == "2.5'");
                Check(entries[1].Starts.SequenceEqual(new[] { 16, 40, 64 }));
                Check(catalog.Layers[1].Entries.Single().Starts.Single() == 99);
                layer.Drawings[entries[1].Id].Complete = true;
                var counts = catalog.CountRows(sheet).Last();
                Check(counts.SequenceEqual(new[] { "合计", "1", "1", "2", "4", "1", "3", "4" }));
                // The catalog shares drawing identity with production state and the timeline.
                Check(layer.DrawingAtFrame(18).Complete && layer.DrawingAtFrame(64).Complete);
            });
            Run("large drawing index and catalog reuse", () => {
                var watch = Stopwatch.StartNew();
                Sheet shot = Sheet.New();
                QuickFill.Numbers(0, 1, 10000, 2, 3).Apply(shot, 0, false);
                var catalog = new DrawingCatalog(shot);
                Check(catalog.Layers[0].Entries.Length == 10000);
                Check(catalog.Layers[0].Entries.First().Starts.SequenceEqual(new[] { 0, 20000, 40000 }));
                Console.WriteLine("Large drawing index / 60000 frames: " + watch.ElapsedMilliseconds + " ms");
            });
            Run("number range moves drawings by identity and rejects shared boundary", () => {
                Layer layer = Genga("1 / 2 / 3");
                Conversion.Apply(layer);
                string id = layer.DrawingAtFrame(1).Id;
                layer.Drawings[id].Complete = true;
                layer.RenumberDrawings(1, 3, 12);
                Check(Douga(layer, 5) == "1 12 13 14 5" && layer.DrawingAtFrame(1).Id == id && layer.Drawings[id].Complete);
                layer.Set(8, true, "12", layer.Drawings[id]);
                try { layer.RenumberDrawings(1, 3, 20); throw new Exception("Expected range conflict."); }
                catch (InvalidOperationException) { Check(layer.Cell(1, true) == "12"); }
            });
            Run("drawing view and Excel report skip long leading blanks", () => {
                Sheet shot = ReportFixture();
                DrawingSection first = Reports.Sections(shot).First();
                Check(first.FirstFrame == 500 && first.LastFrame == 508);
                Check(first.Inbetweens.SequenceEqual(new[] { "2", "3", "4" }));
                Check(Reports.Production(shot).Skip(1).All(row => row[2] == "未分配"));
                Check(Reports.SectionsTable(shot).Skip(1).First().Last() == "5");
                using (var bytes = new MemoryStream(Workbook.Create(shot)))
                using (var zip = new System.IO.Compression.ZipArchive(bytes, System.IO.Compression.ZipArchiveMode.Read))
                using (var xml = zip.GetEntry("xl/workbook.xml").Open())
                {
                    var doc = new System.Xml.XmlDocument();
                    doc.Load(xml);
                    Check(doc.GetElementsByTagName("sheet").Count == 4);
                }
                var catalog = new DrawingCatalog(shot);
                Check(Reports.CompactDrawings(shot, catalog).Skip(1).First()[0] == "1 〔1〕");
                Check(Reports.DrawingDetails(shot, catalog).Skip(1).First()[5] == "500");
            });
            Run("timing references at indefinite holds, clears and unknown cues", () => {
                var layer = Genga("1 |  ○ ×  2");
                Conversion.Apply(layer);
                Check(layer.ExposureAtFrame(2).DrawingId == layer.DrawingAtFrame(0).Id);
                Check(layer.ExposureAtFrame(2).Start == 0);
                Check(layer.ExposureAtFrame(3).DrawingId == layer.DrawingAtFrame(3).Id);
                Check(layer.ExposureAtFrame(5).Kind == ExposureKind.Empty);
                var copy = layer.Copy();
                copy.Set(4, true, "●");
                Check(copy.ExposureAtFrame(5).Kind == ExposureKind.Unknown);
                Check(layer.ExposureAtFrame(5).Kind == ExposureKind.Empty);
            });
            Run("unknown symbol stops conversion before mutation", () => {
                Layer layer = Genga("1 ? 2");
                layer.Set(0, true, "9");
                var prior = layer.DrawingAtFrame(0).Id;
                Check(Conversion.Apply(layer).Unsupported.SequenceEqual(new[] { 1 }));
                Check(layer.DrawingAtFrame(0).Id == prior);
                Check(layer.Cell(1, false) == "?");
                Check(Symbols.IsDrawing("ア") && !Symbols.IsDrawing("・"));
            });
            Run("layer-independent identities and references", () => {
                Check(Symbols.ReferenceSource("1") == "1");
                Check(Symbols.ReferenceSource("1’′") == "1");
                var a = Genga("1 1' 1");
                var b = Genga("1 ○ 2");
                a.References.Add("1", "A1.jpg");
                Conversion.Apply(a);
                Conversion.Apply(b);
                Check(a.DrawingAtFrame(0).Id == a.DrawingAtFrame(2).Id);
                Check(a.DrawingAtFrame(0).Id != a.DrawingAtFrame(1).Id);
                Check(a.DrawingAtFrame(0).Id != b.DrawingAtFrame(0).Id);
                Check(a.DrawingAtFrame(0).Reference == a.DrawingAtFrame(1).Reference);
                Check(Statistics.Count(a.ActiveDrawings().Concat(b.ActiveDrawings())).Total == 5);
            });
            Run("split and restore cycle occurrence", () => {
                var a = Genga("1 ○ 2 ○ 1 ○ 2 ○ 1");
                Conversion.Apply(a);
                var first = a.DrawingAtFrame(1);
                first.Complete = true;
                a.SplitSegments.Add(Conversion.FindSegments(a)[2].Occurrence);
                Conversion.Apply(a);
                Check(a.DrawingAtFrame(1).Id == first.Id && a.DrawingAtFrame(1).Complete);
                Check(a.DrawingAtFrame(5).Id != first.Id && !a.DrawingAtFrame(5).Complete);
                Check(a.ActiveDrawings().Count() == 5);
                a.SplitSegments.Clear();
                Conversion.Apply(a);
                Check(a.DrawingAtFrame(1).Id == a.DrawingAtFrame(5).Id);
            });
            Run("preserve production across renumbering and archive uncertain records", () => {
                var a = Genga(" 2 ○ 3");
                Conversion.Apply(a);
                var id = a.DrawingAtFrame(1).Id;
                var sharedInbetween = a.DrawingAtFrame(2).Id;
                a.DrawingAtFrame(1).Complete = true;
                a.Set(0, false, "7");
                Check(Conversion.Apply(a).Detached.Count == 0);
                Check(a.DrawingAtFrame(1).Id == id && a.DrawingAtFrame(1).Label == "2" && a.DrawingAtFrame(1).Complete);
                Check(a.DrawingAtFrame(2).Id == sharedInbetween);
                a.Set(1, false, "9");
                Check(Conversion.Apply(a).Detached.Single().Id == id && a.Drawings[id].Complete);
                Check(!a.DrawingAtFrame(1).Complete);
            });
            Run("quoted tabular paste, blank offsets, and manual cross-sheet copy", () => {
                var sheet = Sheet.New();
                var clipboard = Tabular.Parse("1.5\t1.5\r\n\t\r\n1A\t\"1A\"\r\n\"二\n行\"\t×", '\t');
                Editing.Fill(sheet, 3, 0, clipboard);
                Check(sheet.Layers[0].Cell(3, true) == "1.5");
                Check(sheet.Layers[0].Cell(4, true) == "");
                Check(sheet.Layers[0].Cell(5, true) == "1A");
                Check(sheet.Layers[0].Cell(6, false) == "二\n行");
                Check(sheet.Layers[0].Cell(6, true) == "×");
                Check(Tabular.Parse("\r\n\r\n", '\t').Count == 2);
                Reject(() => Tabular.Parse("\"broken", '\t'));
                sheet.Layers.Add(new Layer { Name = "B" });
                Editing.Fill(sheet, 3, 0, Tabular.Parse("3\t7", '\t'), true);
                Check(sheet.Layers[0].Cell(3, false) == "3" && sheet.Layers[0].Cell(3, true) == "1.5");
                Check(sheet.Layers[1].Cell(3, false) == "7" && sheet.Layers[1].Cell(3, true) == "");
            });
            Run("manual edits prefer active drawing over archived record with the same label", () => {
                var layer = Genga("7 ○ 8");
                layer.Set(0, true, "1");
                Drawing original = layer.DrawingAtFrame(0);
                original.Complete = true;
                Conversion.Apply(layer);
                Drawing active = layer.DrawingAtFrame(0);
                Check(active.Id != original.Id);
                layer.Set(1, true, "1");
                Check(layer.DrawingAtFrame(1).Id == active.Id && !layer.DrawingAtFrame(1).Complete);
                Check(layer.Drawings[original.Id].Complete);
            });
            Run("undo, redo, manual override, production CSV and JSON", () => {
                var history = new History(Sheet.New());
                history.Edit(sheet => {
                    sheet.Layers[0] = Genga("1 ○ 2 ○ 1 ○ 2");
                    Conversion.Apply(sheet.Layers[0]);
                });
                string id = history.Current.Layers[0].DrawingAtFrame(1).Id;
                history.Edit(sheet => {
                    var person = new Person { Name = "Alex, Li", Color = "#536677" };
                    sheet.People.Add(person);
                    var drawing = sheet.Layers[0].Drawings[id];
                    drawing.Assignee = person.Id;
                    drawing.Complete = true;
                    sheet.Layers[0].Set(3, true, "2");
                });
                Check(history.Current.Layers[0].DrawingAtFrame(3).Id == id);
                history.Undo();
                Check(!history.Current.Layers[0].DrawingAtFrame(1).Complete);
                history.Redo();
                Check(history.Current.Layers[0].DrawingAtFrame(3).Complete);
                var loaded = Storage.Decode<Sheet>(Storage.Encode(history.Current));
                Storage.Validate(loaded);
                Check(loaded.Layers[0].DrawingAtFrame(5).Id == id);
                Check(Editing.ExportDrawings(loaded).Contains("\"Alex, Li\""));
                Check(Editing.ExportFrames(loaded).Contains("动画 A"));
                loaded.RemovePerson(loaded.People.Single().Id);
                Check(loaded.Layers[0].Drawings[id].Assignee == null);
                loaded.Layers[0].DrawingAt[2] = id;
                Reject(() => Storage.Validate(loaded));
            });
            Run("project revision rejects concurrent overwritten JSON and preserves the project UUID", () => {
                string path = Path.Combine(Path.GetTempPath(), Guid.NewGuid() + ".ats.json");
                try
                {
                    var initial = Sheet.New("Test cut", 61, 30, 3, "作者");
                    string first = Storage.SaveProject(path, initial, null);
                    string revision;
                    var secondWindow = Storage.LoadProject(path, out revision);
                    Check(revision == first && secondWindow.ProjectId == initial.ProjectId &&
                        secondWindow.Author == "作者" && secondWindow.Layers.Select(l => l.Name).SequenceEqual(new[] { "A", "B", "C" }));
                    initial.Note = "first window";
                    Storage.SaveProject(path, initial, first);
                    try { Storage.SaveProject(path, secondWindow, revision); throw new Exception("overwrite was accepted"); }
                    catch (IOException) { }
                    Check(Storage.Load(path).Note == "first window");
                }
                finally { File.Delete(path); }
            });
            Run("project merge unions layer data and completion and leaves timing conflicts explicit", () => {
                var current = Sheet.New("cut", 16, 24, 2);
                current.Layers[0].Set(0, false, "1");
                current.Layers[0].Set(0, true, "1");
                var coworker = current.Copy();
                coworker.Layers[0].DrawingAtFrame(0).Complete = true;
                coworker.Layers[0].Set(0, false, "2");
                coworker.Layers[1].Set(8, false, "5");
                var merge = new ProjectMerge(false);
                var result = merge.Apply(current, coworker);
                Check(merge.Conflicts.Count == 1 && result.Layers[0].Cell(0, false) == "1");
                Check(result.Layers[0].DrawingAtFrame(0).Complete && result.Layers[1].Cell(8, false) == "5");
                Check(new ProjectMerge(true).Apply(current, coworker).Layers[0].Cell(0, false) == "2");
                Check(merge.Apply(current, Sheet.New()).ProjectId == current.ProjectId);
            });
            Run("scoped conversion retains numbering, clears held spill and diagnoses foreign text", () => {
                var layer = Genga("１ ○ ２ ? ３");
                Check(Conversion.Apply(layer, new HashSet<int> { 0, 1 }, 5).Unsupported.Count == 0);
                Check(layer.Cell(0, true) == "1" && layer.Cell(1, true) == "2" &&
                    layer.ExposureAtFrame(2).Kind == ExposureKind.Empty &&
                    layer.Cell(3, true) == "" && layer.Cell(4, true) == "");
                Check(Conversion.Apply(layer, new HashSet<int> { 2, 3 }, 5).Unsupported.SequenceEqual(new[] { 3 }));
                Check(layer.Cell(1, true) == "2");
            });
            Run("different project, selected layer, independent staff and repeat merge receipt", () => {
                var project = Sheet.New("current", 12, 24, 2);
                var first = new Person { Name = "同名", Color = "#123456" };
                var second = new Person { Name = "同名", Color = "#456789" };
                project.People.AddRange(new[] { first, second });
                project.Layers[0].Set(0, true, "1");
                project.Layers[0].Set(2, true, "2");
                var incoming = project.Copy();
                incoming.ProjectId = Guid.NewGuid().ToString("N");
                incoming.Layers[0].Set(0, false, "5");
                incoming.Layers[1].Set(4, false, "9");
                for (int i = 0; i < 2; i++)
                {
                    var draw = incoming.Layers[0].DrawingAtFrame(i * 2);
                    draw.Assignee = incoming.People[i].Id;
                    draw.Complete = true;
                }
                var firstOnly = new ProjectMerge(true, new[] { "B" }, new[] { first.Id });
                var next = firstOnly.Apply(project, incoming);
                Check(next.ProjectId == project.ProjectId && next.Layers[0].Cell(0, false) == "" &&
                    next.Layers[1].Cell(4, false) == "9" && next.Layers[0].DrawingAtFrame(0).Complete &&
                    !next.Layers[0].DrawingAtFrame(2).Complete && firstOnly.Imported.Single().PersonId == first.Id);
                var both = new ProjectMerge(false, Array.Empty<string>(), new[] { first.Id, second.Id });
                next = both.Apply(next, incoming);
                Check(both.Imported.Count == 2 && both.Imported.Sum(row => row.NewlyComplete) == 1);
                var repeat = new ProjectMerge(true, Array.Empty<string>(), new[] { first.Id, second.Id });
                next = repeat.Apply(next, incoming);
                Check(repeat.Imported.All(row => row.NewlyComplete == 0) && next.Layers[0].ActiveDrawings().Count() == 2);
                next.MergeReceipts.Add(new MergeReceipt { Source = "worker-copy.ats.json", Rows = both.Imported });
                Storage.Validate(Storage.Decode<Sheet>(Storage.Encode(next)));
            });
            Run("native refresh adds new layers, retains production when exposures move and detects competing edits", () => {
                var old = NativeBridge.Snapshot("Frame,原画,動画\r\n,A,A\r\n1,1,1\r\n2,,\r\n3,2,2\r\n4,,", "view.sxf", "old", 24);
                var newScore = NativeBridge.Snapshot("Frame,原画,動画,原画,動画\r\n,A,A,B,B\r\n1,3,,,\r\n2,1,1,9,1\r\n3,2,2,,\r\n4,,,,", "view.sxf", "new", 24);
                var local = NativeBridge.Import(old);
                var person = new Person { Name = "B", Color = "#335577" };
                local.People.Add(person);
                var drawing = local.Layers[0].DrawingAtFrame(0);
                drawing.Assignee = person.Id;
                drawing.Complete = true;
                local.Layers[0].Set(0, false, "5");
                local.Layers[0].Set(3, false, "8");
                var refresh = new NativeRefresh(false);
                var next = refresh.Apply(local, newScore);
                Storage.Validate(next);
                var moved = next.Layers[0].DrawingAtFrame(1);
                Check(refresh.Conflicts.Count == 1 && moved.Id == drawing.Id && moved.Complete &&
                    moved.Assignee == person.Id && next.Layers[0].Cell(0, false) == "5" &&
                    next.Layers[0].Cell(3, false) == "8" && next.Layers[1].Cell(1, false) == "9");
                Check(new NativeRefresh(true).Apply(local, newScore).Layers[0].Cell(0, false) == "3");
            });
            Run("reconversion retains uniquely matched imported drawing metadata", () => {
                var sheet = Sheet.New();
                var person = new Person { Name = "原画师", Color = "#283649" };
                sheet.People.Add(person);
                var layer = sheet.Layers[0];
                layer.Set(0, false, "13");
                layer.Set(0, true, "40");
                var drawing = layer.DrawingAtFrame(0);
                drawing.NativeLabel = "40";
                drawing.Assignee = person.Id;
                drawing.Complete = true;
                Conversion.Apply(layer);
                var result = layer.DrawingAtFrame(0);
                Check(result.Id == drawing.Id && result.Assignee == person.Id && result.Complete && result.Label == "1");
            });
            Run("native handoff stale target, partial apply, unexpected changes and recovery", () => {
                string folder = Path.Combine(Path.GetTempPath(), "ATS-" + Guid.NewGuid());
                Directory.CreateDirectory(folder);
                string target = Path.Combine(folder, "cut.sxf");
                string csv = Path.Combine(folder, "sheet.csv");
                string original = "\"Frame\",\"原画\",\"台詞\",\"動画\",\r\n\"\",\"A\",\"\",\"A\"\r\n1,1,,1\r\n2,○,,2\r\n3,2,,1\r\n4,×,,×";
                try
                {
                    Func<string, NativeSnapshot> snapshot = text => {
                        File.WriteAllText(csv, text, Encoding.GetEncoding(932));
                        return NativeBridge.Read(csv, target, 932);
                    };
                    var baseline = snapshot(original);
                    var sheet = NativeBridge.Import(baseline);
                    sheet.Layers[0].Set(1, true, "1");
                    sheet.Layers[0].Set(2, true, "2");
                    var plan = NativeBridge.Plan(sheet, baseline, "A");
                    Check(plan.Edits.Count == 2);
                    var savedPlan = Storage.Decode<NativePlan>(Storage.Encode(plan));
                    var partial = snapshot(original.Replace("2,○,,2", "2,○,,1"));
                    var good = snapshot(original.Replace("2,○,,2", "2,○,,1").Replace("3,2,,1", "3,2,,2"));
                    Check(NativeBridge.Verify(savedPlan, good, false).Count == 0);
                    Check(NativeBridge.Verify(savedPlan, partial, false).SequenceEqual(new[] { 3 }));
                    Check(NativeBridge.Verify(savedPlan, baseline, true).Count == 0);
                    Check(NativeBridge.Verify(savedPlan, snapshot(original.Replace("4,×,,", "4,×,dialogue,")), true)
                          .SequenceEqual(new[] { 4 }));
                    Reject(() => NativeBridge.Plan(sheet, partial, "A"));
                    var wrong = snapshot(original);
                    wrong.Target += ".other.sxf";
                    Reject(() => NativeBridge.Plan(sheet, wrong, "A"));
                    File.WriteAllText(target, "synthetic sxf");
                    var changedDisk = snapshot(original);
                    Reject(() => NativeBridge.Plan(sheet, changedDisk, "A"));
                    Reject(() => NativeBridge.Verify(savedPlan, changedDisk, true));
                    File.Delete(target);
                    sheet.Layers[0].Set(1, true, "77");
                    Reject(() => NativeBridge.Plan(sheet, baseline, "A"));
                    Check(!File.Exists(target));
                }
                finally { Directory.Delete(folder, true); }
            });
            Run("large quoted paste and repeated cycles / 25001 frames", () => {
                var watch = Stopwatch.StartNew();
                var sheet = Sheet.New();
                var source = String.Concat(Enumerable.Repeat("1\r\n○\r\n2\r\n○\r\n", 6250)) + "1";
                Editing.Fill(sheet, 0, 0, Tabular.Parse(source, '\t'));
                Conversion.Apply(sheet.Layers[0]);
                Check(sheet.Frames == 25001 && sheet.Layers[0].ActiveDrawings().Count() == 4);
                Check(sheet.Layers[0].Cell(25000, true) == "1");
                Console.WriteLine("Large paste + conversion: " + watch.ElapsedMilliseconds + " ms");
            });
            if (args.Length == 2)
                Run("real SXF fixture change, actual readback and complete rollback", () => VerifySxfFixture(args[0], args[1]));
            Console.WriteLine(passed + " core test groups passed.");
        }

        private static Sheet ReportFixture()
        {
            Sheet shot = Sheet.New();
            shot.Frames = 530;
            var layer = shot.Layers[0];
            int[] frames = { 499, 500, 503, 506, 507 };
            string[] values = { "1", "/", "○", "/", "2" };
            for (int i = 0; i < values.Length; i++) layer.Set(frames[i], false, values[i]);
            Conversion.Apply(layer);
            return shot;
        }

        private static void VerifySxfFixture(string original, string candidate)
        {
            string staged = Path.Combine(Path.GetTempPath(), "ATS-" + Guid.NewGuid() + ".sxf");
            try
            {
                File.Copy(original, staged);
                var before = NativeBridge.ReadSxf(staged);
                var expected = NativeBridge.Import(before);
                var changed = NativeBridge.Import(NativeBridge.ReadSxf(candidate));
                Check(expected.Frames == changed.Frames && expected.Fps == changed.Fps);
                Check(expected.Layers.Select(l => l.Name).SequenceEqual(changed.Layers.Select(l => l.Name)));
                var edits = expected.Layers.SelectMany((layer, i) =>
                    Enumerable.Range(0, expected.Frames)
                        .Where(frame => layer.Cell(frame, true) != changed.Layers[i].Cell(frame, true))
                        .Select(frame => Tuple.Create(i, frame))).ToArray();
                Check(edits.Length == 1);
                int index = edits[0].Item1, row = edits[0].Item2;
                Layer target = expected.Layers[index];
                target.Set(row, true, changed.Layers[index].Cell(row, true));
                var plan = NativeBridge.Plan(expected, before, target.Name);
                string backup;
                var written = NativeBridge.Write(expected, out backup);
                try
                {
                    Check(NativeBridge.Verify(plan, written, false).Count == 0);
                    Check(File.ReadAllBytes(staged).SequenceEqual(File.ReadAllBytes(candidate)));
                    Check(File.ReadAllBytes(backup).SequenceEqual(File.ReadAllBytes(original)));
                    Reject(() => NativeBridge.Verify(plan, written, true));
                    Reject(() => NativeBridge.Write(expected, out _));
                    File.Copy(backup, staged, true);
                    Check(NativeBridge.Verify(plan, NativeBridge.ReadSxf(staged), true).Count == 0);
                }
                finally { if (backup != null && File.Exists(backup)) File.Delete(backup); }
                var timing = NativeBridge.Import(NativeBridge.ReadSxf(staged));
                Layer first = timing.Layers[0];
                int gap = Enumerable.Range(0, timing.Frames).First(frame =>
                    first.Cell(frame, false) == "" && first.Cell(frame, true) == "");
                first.Set(gap, false, "\\");
                first.Set(gap, true, "8888");
                first.Set(gap + 1, false, "3.5");
                first.Set(gap + 2, false, "3a");
                first.Genga[gap + 3] = "-"; // Existing JSON may retain the typed alias.
                first.Set(gap + 4, true, "×");
                first.Douga[gap + 4] = "*";
                timing.Fps = 25;
                var entered = NativeBridge.Write(timing, out backup);
                try
                {
                    var updated = NativeBridge.Import(entered).Layers[0];
                    Check(updated.Cell(gap, false) == "○");
                    Check(updated.Cell(gap, true) == first.Cell(gap, true));
                    Check(updated.Cell(gap + 1, false) == "3.5");
                    Check(updated.Cell(gap + 2, false) == "3a");
                    Check(updated.Cell(gap + 3, false) == "●" && updated.Cell(gap + 4, true) == "×");
                    Check(entered.Fps == 25);
                    Check(File.ReadAllBytes(backup).SequenceEqual(File.ReadAllBytes(original)));
                }
                finally { if (backup != null && File.Exists(backup)) File.Delete(backup); }

                timing.Native = entered;
                Editing.Resize(timing, timing.Frames + 8);
                var extended = NativeBridge.Write(timing, out backup);
                try
                {
                    Check(extended.Rows.Length == entered.Rows.Length + 8);
                    Check(NativeBridge.Import(extended).Layers[0].ExposureAtFrame(timing.Frames - 1).Kind == ExposureKind.Empty);
                    Check(File.Exists(backup));
                    var firstBackup = backup;
                    timing.Native = extended;
                    timing.Fps = 23;
                    int insertion = gap + 4;
                    var untouched = timing.Layers[1].Douga.ToArray();
                    Editing.InsertAnimation(timing, 0, insertion, 1, 2, 9999);
                    var second = NativeBridge.Write(timing, out backup);
                    try
                    {
                        Check(second.Fps == 23 && backup != firstBackup && File.Exists(firstBackup));
                        var repaired = NativeBridge.Import(second);
                        Check(repaired.Layers[0].Cell(insertion, true) == "9999");
                        Check(repaired.Layers[1].Douga.SequenceEqual(untouched));
                        File.Copy(firstBackup, staged, true);
                        Check(NativeBridge.ReadSxf(staged).SourceFileHash == entered.SourceFileHash);
                    }
                    finally { if (File.Exists(firstBackup)) File.Delete(firstBackup); }
                }
                finally { if (backup != null && File.Exists(backup)) File.Delete(backup); }
            }
            finally { if (File.Exists(staged)) File.Delete(staged); }
        }
    }
}
