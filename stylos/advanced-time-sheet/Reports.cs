using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Xml;

namespace AdvancedTimeSheet
{
    internal sealed class DrawingSection
    {
        public string Layer;
        public int FirstFrame;
        public int LastFrame;
        public string FirstKey;
        public string LastKey;
        public string FirstDrawing;
        public string LastDrawing;
        public string[] Inbetweens;

        public string[] Row()
        {
            return new[] { Layer, FirstKey, FirstDrawing, string.Join("、", Inbetweens),
                Symbols.Number(Inbetweens.Length), LastKey, LastDrawing,
                FirstFrame.ToString(CultureInfo.InvariantCulture), LastFrame.ToString(CultureInfo.InvariantCulture) };
        }
    }

    internal static class Reports
    {
        public static readonly string[] SectionHeader = {
            "图层", "起始原画", "起始动画", "中割动画编号", "中割张数",
            "结束原画", "结束动画", "起始帧", "结束帧"
        };

        public static IEnumerable<DrawingSection> Sections(Sheet sheet)
        {
            foreach (Layer layer in sheet.Layers)
            {
                var covered = new HashSet<int>();
                var rows = new List<DrawingSection>();
                var drawingFrames = new SortedSet<int>(layer.DrawingAt.Keys);
                foreach (Segment segment in Conversion.FindSegments(layer, true))
                {
                    var frames = segment.Inbetweens.Concat(segment.End > segment.Start + 1
                        ? drawingFrames.GetViewBetween(segment.Start + 1, segment.End - 1) : Enumerable.Empty<int>())
                        .Distinct().OrderBy(frame => frame).ToArray();
                    foreach (int frame in frames) covered.Add(frame);
                    covered.Add(segment.Start);
                    covered.Add(segment.End);
                    var seen = new HashSet<string>();
                    rows.Add(new DrawingSection {
                        Layer = layer.Name, FirstFrame = segment.Start + 1, LastFrame = segment.End + 1,
                        FirstKey = layer.Cell(segment.Start, false), LastKey = layer.Cell(segment.End, false),
                        FirstDrawing = layer.Cell(segment.Start, true), LastDrawing = layer.Cell(segment.End, true),
                        Inbetweens = frames.Where(frame => {
                            var drawing = layer.DrawingAtFrame(frame);
                            return drawing == null || seen.Add(drawing.Id);
                        }).Select(frame => DrawingLabel(layer, frame)).ToArray()
                    });
                }
                // Leading/trailing drawings and an animation-only layer have no pair of endpoints.
                foreach (int frame in layer.Genga.Keys.Concat(layer.DrawingAt.Keys).Distinct().OrderBy(f => f))
                {
                    if (covered.Contains(frame)) continue;
                    string key = layer.Cell(frame, false);
                    if (!Symbols.IsDrawing(key) && !Symbols.IsInbetween(key) && layer.DrawingAtFrame(frame) == null)
                        continue;
                    string drawing = layer.Cell(frame, true);
                    rows.Add(new DrawingSection {
                        Layer = layer.Name, FirstFrame = frame + 1, LastFrame = frame + 1,
                        FirstKey = Symbols.IsDrawing(key) ? key : "", FirstDrawing = Symbols.IsInbetween(key) ? "" : drawing,
                        LastKey = "", LastDrawing = "",
                        Inbetweens = Symbols.IsInbetween(key) ? new[] { DrawingLabel(layer, frame) } : new string[0]
                    });
                }
                foreach (var row in rows.OrderBy(r => r.FirstFrame)) yield return row;
            }
        }

        private static string DrawingLabel(Layer layer, int frame)
        {
            Drawing drawing = layer.DrawingAtFrame(frame);
            return drawing == null ? "待转记" : drawing.Label;
        }

        public static IEnumerable<string[]> SectionsTable(Sheet sheet)
        {
            yield return SectionHeader.Concat(new[] { "本层独立画张数" }).ToArray();
            var byLayer = Sections(sheet).ToLookup(row => row.Layer);
            foreach (Layer layer in sheet.Layers)
            {
                string total = Symbols.Number(layer.ActiveDrawings().Count());
                if (!byLayer.Contains(layer.Name))
                    yield return new[] { layer.Name, "", "", "", "", "", "", "", "", total };
                foreach (var row in byLayer[layer.Name])
                {
                    yield return row.Row().Concat(new[] { total }).ToArray();
                    total = "";
                }
            }
        }

        public static IEnumerable<string[]> Production(Sheet sheet)
        {
            yield return new[] { "图层", "动画编号", "人员", "状态", "画张 ID", "参考", "当前使用", "镜头", "人员 ID" };
            var names = sheet.People.ToDictionary(p => p.Id, p => p.Name);
            foreach (var layer in sheet.Layers)
            {
                var active = new HashSet<string>(layer.DrawingAt.Values);
                foreach (var drawing in layer.Drawings.Values.Where(d => active.Contains(d.Id) || d.Managed)
                    .OrderBy(d => active.Contains(d.Id) ? 0 : 1).ThenBy(d => d.Label.Length).ThenBy(d => d.Label, StringComparer.Ordinal))
                {
                    string name;
                    if (drawing.Assignee == null || !names.TryGetValue(drawing.Assignee, out name)) name = "未分配";
                    yield return new[] { layer.Name, drawing.Label, name, drawing.Complete ? "已完成" : "待完成",
                        drawing.Id, drawing.Reference, active.Contains(drawing.Id) ? "是" : "否", sheet.Name, drawing.Assignee };
                }
            }
        }

        public static IEnumerable<string[]> CompactDrawings(Sheet sheet, DrawingCatalog catalog)
        {
            var totals = catalog.CountRows(sheet).ToArray();
            yield return sheet.Layers.Select(layer => layer.Name).Concat(new[] { "" }).Concat(totals[0]).ToArray();
            int rowCount = Math.Max(totals.Length - 1, catalog.Layers.Max(layer => layer.Entries.Length));
            for (int row = 0; row < rowCount; row++)
            {
                var labels = new string[sheet.Layers.Count];
                for (int column = 0; column < labels.Length; column++)
                {
                    var entries = catalog.Layers[column].Entries;
                    if (row >= entries.Length) continue;
                    var entry = entries[row];
                    string label = sheet.Layers[column].Drawings[entry.Id].Label;
                    labels[column] = entry.Sources.Count == 0 ? label : label + " 〔" + string.Join("、", entry.Sources) + "〕";
                }
                yield return labels.Concat(new[] { "" }).Concat(row + 1 < totals.Length
                    ? totals[row + 1] : new string[DrawingCounts.Headings.Length]).ToArray();
            }
        }

        public static IEnumerable<string[]> WorkbookFrames(Sheet sheet)
        {
            yield return new[] { "帧" }.Concat(sheet.Layers.Select(l => "原画 " + l.Name))
                .Concat(sheet.Layers.Select(l => "动画 " + l.Name))
                .Concat(sheet.Layers.Select(l => "曝光画张 " + l.Name)).ToArray();
            for (int frame = 0; frame < sheet.Frames; frame++)
                yield return new[] { Symbols.Number(frame + 1) }.Concat(sheet.Layers.Select(l => l.Cell(frame, false)))
                    .Concat(sheet.Layers.Select(l => l.Cell(frame, true))).Concat(sheet.Layers.Select(l => {
                        string id = l.ExposureAtFrame(frame).DrawingId;
                        return id == null ? null : l.Drawings[id].Label;
                    })).ToArray();
        }

        public static IEnumerable<string[]> DrawingDetails(Sheet sheet, DrawingCatalog catalog)
        {
            yield return new[] { "镜头", "图层", "动画编号", "原画来源", "画张类型", "首次出现帧",
                "其他曝光起始帧", "人员", "完成状态" };
            var names = sheet.People.ToDictionary(p => p.Id, p => p.Name);
            for (int i = 0; i < sheet.Layers.Count; i++)
            {
                var layer = sheet.Layers[i];
                foreach (var entry in catalog.Layers[i].Entries)
                {
                    var drawing = layer.Drawings[entry.Id];
                    string name;
                    if (drawing.Assignee == null || !names.TryGetValue(drawing.Assignee, out name)) name = "未分配";
                    yield return new[] { sheet.Name, layer.Name, drawing.Label, string.Join("、", entry.Sources),
                        entry.RoleText, Symbols.Number(entry.Starts[0] + 1),
                        string.Join("、", entry.Starts.Skip(1).Select(frame => Symbols.Number(frame + 1))),
                        name, drawing.Complete ? "已完成" : "待完成" };
                }
            }
        }
    }

    internal static class Workbook
    {
        private const string SheetNs = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
        private const string DocRel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
        private const string PackageRel = "http://schemas.openxmlformats.org/package/2006/relationships";
        private static readonly string[] Titles = { "逐帧摄影表", "画张清单", "制作统计", "画张明细" };

        public static byte[] Create(Sheet sheet, DrawingCatalog catalog = null)
        {
            catalog = catalog ?? new DrawingCatalog(sheet);
            using (var buffer = new MemoryStream())
            {
                using (var zip = new ZipArchive(buffer, ZipArchiveMode.Create, true))
                {
                    var sheets = new[] { Reports.WorkbookFrames(sheet), Reports.CompactDrawings(sheet, catalog),
                        catalog.CountRows(sheet), Reports.DrawingDetails(sheet, catalog) };
                    Part(zip, "[Content_Types].xml", writer => {
                        writer.WriteStartElement("Types", "http://schemas.openxmlformats.org/package/2006/content-types");
                        Element(writer, "Default", "Extension", "rels", "ContentType", "application/vnd.openxmlformats-package.relationships+xml");
                        Element(writer, "Default", "Extension", "xml", "ContentType", "application/xml");
                        Element(writer, "Override", "PartName", "/xl/workbook.xml", "ContentType",
                            "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml");
                        Element(writer, "Override", "PartName", "/xl/styles.xml", "ContentType",
                            "application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml");
                        for (int i = 1; i <= Titles.Length; i++)
                            Element(writer, "Override", "PartName", "/xl/worksheets/sheet" + i + ".xml",
                                "ContentType", "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml");
                        writer.WriteEndElement();
                    });
                    Part(zip, "_rels/.rels", writer => {
                        writer.WriteStartElement("Relationships", PackageRel);
                        Relationship(writer, "rId1", "officeDocument", "xl/workbook.xml");
                        writer.WriteEndElement();
                    });
                    Part(zip, "xl/_rels/workbook.xml.rels", writer => {
                        writer.WriteStartElement("Relationships", PackageRel);
                        for (int i = 1; i <= Titles.Length; i++)
                            Relationship(writer, "rId" + i, "worksheet", "worksheets/sheet" + i + ".xml");
                        Relationship(writer, "rId" + (Titles.Length + 1), "styles", "styles.xml");
                        writer.WriteEndElement();
                    });
                    Part(zip, "xl/workbook.xml", writer => {
                        writer.WriteStartElement("workbook", SheetNs);
                        writer.WriteStartElement("bookViews");
                        Element(writer, "workbookView");
                        writer.WriteEndElement();
                        writer.WriteStartElement("sheets");
                        for (int i = 0; i < Titles.Length; i++)
                        {
                            writer.WriteStartElement("sheet");
                            writer.WriteAttributeString("name", Titles[i]);
                            writer.WriteAttributeString("sheetId", Symbols.Number(i + 1));
                            writer.WriteAttributeString("r", "id", DocRel, "rId" + (i + 1));
                            writer.WriteEndElement();
                        }
                        writer.WriteEndElement();
                        writer.WriteEndElement();
                    });
                    Part(zip, "xl/styles.xml", Styles);
                    for (int i = 0; i < sheets.Length; i++)
                    {
                        int index = i;
                        Part(zip, "xl/worksheets/sheet" + (i + 1) + ".xml",
                            writer => WriteSheet(writer, sheets[index], index, catalog));
                    }
                }
                return buffer.ToArray();
            }
        }

        private static void Part(ZipArchive zip, string name, Action<XmlWriter> write)
        {
            using (var stream = zip.CreateEntry(name, CompressionLevel.Optimal).Open())
            using (var writer = XmlWriter.Create(stream, new XmlWriterSettings { Encoding = new UTF8Encoding(false) }))
                write(writer);
        }

        private static void Element(XmlWriter writer, string name, params string[] attrs)
        {
            writer.WriteStartElement(name);
            for (int i = 0; i < attrs.Length; i += 2) writer.WriteAttributeString(attrs[i], attrs[i + 1]);
            writer.WriteEndElement();
        }

        private static void Relationship(XmlWriter writer, string id, string kind, string target)
        {
            Element(writer, "Relationship", "Id", id, "Type", DocRel + "/" + kind, "Target", target);
        }

        private static void Styles(XmlWriter writer)
        {
            writer.WriteRaw("<styleSheet xmlns=\"" + SheetNs + "\">" +
                "<fonts count=\"3\"><font><sz val=\"11\"/><name val=\"Microsoft YaHei\"/></font>" +
                "<font><b/><sz val=\"11\"/><color rgb=\"FFFFFFFF\"/><name val=\"Microsoft YaHei\"/></font>" +
                "<font><b/><sz val=\"11\"/><name val=\"Microsoft YaHei\"/></font></fonts>" +
                "<fills count=\"3\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>" +
                "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF253F59\"/><bgColor indexed=\"64\"/></patternFill></fill></fills>" +
                "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>" +
                "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>" +
                "<cellXfs count=\"3\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>" +
                "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"2\" borderId=\"0\" xfId=\"0\" applyFont=\"1\" applyFill=\"1\"/>" +
                "<xf numFmtId=\"0\" fontId=\"2\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/></cellXfs>" +
                "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>");
        }

        private static void WriteSheet(XmlWriter writer, IEnumerable<string[]> rows, int kind, DrawingCatalog catalog)
        {
            using (var source = rows.GetEnumerator())
            {
                if (!source.MoveNext()) return;
                int count = source.Current.Length;
                int layers = catalog.Layers.Length;
                writer.WriteStartElement("worksheet", SheetNs);
                writer.WriteStartElement("sheetViews");
                writer.WriteStartElement("sheetView");
                writer.WriteAttributeString("workbookViewId", "0");
                Element(writer, "pane", "ySplit", "1", "topLeftCell", "A2", "activePane", "bottomLeft", "state", "frozen");
                writer.WriteEndElement();
                writer.WriteEndElement();
                writer.WriteStartElement("cols");
                for (int column = 0; column < count; column++)
                {
                    string number = Symbols.Number(column + 1);
                    int width = 16;
                    if (kind == 0 && column == 0) width = 9;
                    if (kind == 1 && column < layers) width = 21;
                    if (kind == 1 && column == layers) width = 3;
                    if (kind == 3 && (column == 6 || column == 10)) width = 34;
                    writer.WriteStartElement("col");
                    writer.WriteAttributeString("min", number);
                    writer.WriteAttributeString("max", number);
                    writer.WriteAttributeString("width", Symbols.Number(width));
                    writer.WriteAttributeString("customWidth", "1");
                    writer.WriteEndElement();
                }
                writer.WriteEndElement();
                writer.WriteStartElement("sheetData");
                int row = 1;
                do
                {
                    writer.WriteStartElement("row");
                    writer.WriteAttributeString("r", Symbols.Number(row));
                    if (row == 1)
                    {
                        writer.WriteAttributeString("ht", "23");
                        writer.WriteAttributeString("customHeight", "1");
                    }
                    for (int column = 0; column < source.Current.Length; column++)
                    {
                        string value = source.Current[column];
                        if (string.IsNullOrWhiteSpace(value)) continue;
                        writer.WriteStartElement("c");
                        writer.WriteAttributeString("r", ColumnName(column) + Symbols.Number(row));
                        bool number = row > 1 && (kind == 0 && column == 0 ||
                            kind == 1 && column > layers + 1 || kind == 2 && column > 0 || kind == 3 && column == 5);
                        if (number) writer.WriteElementString("v", value);
                        else
                        {
                            writer.WriteAttributeString("t", "inlineStr");
                            if (row == 1) writer.WriteAttributeString("s", "1");
                            else if (kind == 1 && column < layers &&
                                     catalog.Layers[column].Entries[row - 2].Role == DrawingRole.Key)
                                writer.WriteAttributeString("s", "2");
                            writer.WriteStartElement("is");
                            writer.WriteStartElement("t");
                            writer.WriteAttributeString("xml", "space", null, "preserve");
                            writer.WriteString(value);
                            writer.WriteEndElement();
                            writer.WriteEndElement();
                        }
                        writer.WriteEndElement();
                    }
                    writer.WriteEndElement();
                    row++;
                } while (source.MoveNext());
                writer.WriteEndElement();
                if (kind == 0 || kind == 3)
                    Element(writer, "autoFilter", "ref", "A1:" + ColumnName(count - 1) + Symbols.Number(row - 1));
                writer.WriteEndElement();
            }
        }

        private static string ColumnName(int index)
        {
            string result = "";
            for (int number = index + 1; number > 0; number = (number - 1) / 26)
                result = (char)('A' + (number - 1) % 26) + result;
            return result;
        }
    }
}
