using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.IO.Compression;

namespace AdvancedTimeSheet
{
    internal static class AquaControls
    {
        internal const string Archive = "AdvancedTimeSheet.Aqua.zip";
        private static readonly Dictionary<string, Bitmap> bitmaps = new Dictionary<string, Bitmap>();
        private static readonly string[] TrafficActions = { "close", "minimize", "maximize" };
        private static readonly Lazy<bool> available = new Lazy<bool>(Load);
        internal static bool Available => available.Value;

        private static bool Load()
        {
            try
            {
                string path = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, Archive);
                if (!File.Exists(path)) return false;
                using (var stream = File.OpenRead(path))
                using (var skin = new ZipArchive(stream, ZipArchiveMode.Read))
                    foreach (var entry in skin.Entries)
                    {
                        if (entry.FullName != entry.Name || !entry.Name.EndsWith(".png", StringComparison.OrdinalIgnoreCase)) continue;
                        using (var imageData = entry.Open())
                        using (var image = Image.FromStream(imageData))
                            bitmaps.Add(Path.GetFileNameWithoutExtension(entry.Name), new Bitmap(image));
                    }
                return true;
            }
            catch (Exception error) when (error is IOException || error is UnauthorizedAccessException ||
                error is ArgumentException || error is InvalidDataException)
            {
                foreach (var image in bitmaps.Values) image.Dispose();
                bitmaps.Clear();
                return false;
            }
        }

        private static Bitmap Asset(string name)
        {
            return Available && bitmaps.TryGetValue(name, out var image) ? image : null;
        }

        internal static Color Ink(AquaTheme theme, bool enabled, bool selected = false)
        {
            if (enabled) return selected ? theme.SelectionText : theme.Text;
            return theme.IsDark ? Color.FromArgb(177, 190, 201) : Color.FromArgb(74, 87, 98);
        }

        internal static bool Traffic(Graphics graphics, Rectangle bounds, int index, bool active, bool hot, bool pressed)
        {
            string name = active ? TrafficActions[index] + (pressed ? "-active" : hot ? "-hover" : "") : "unfocused";
            var image = Asset(name);
            if (image == null) return false;
            graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            graphics.DrawImage(image, bounds);
            return true;
        }

        internal static bool Check(Graphics graphics, Rectangle bounds, bool check, bool hot, bool enabled)
        {
            var image = Asset(check ? (hot && enabled ? "check5" : "check2") : (hot && enabled ? "check3" : "check1"));
            if (image == null) return false;
            graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            graphics.DrawImage(image, bounds);
            return true;
        }

        internal static bool Button(Graphics graphics, Rectangle bounds, AquaTheme theme, bool selected, bool hover,
            bool pressed, bool enabled, bool compact = false)
        {
            string name = !enabled ? (selected ? "button-pressed" : "button-insensitive") :
                selected ? "button-pressed" :
                compact ? (pressed ? "toolbutton-pressed" : hover ? "toolbutton-prelight" : "toolbutton-normal") :
                (pressed ? "button-pressed" : hover ? "button-prelight" : "button-normal");
            var image = Asset(name);
            if (image == null) return false;
            var state = graphics.Save();
            graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            graphics.PixelOffsetMode = PixelOffsetMode.Half;
            using (var attributes = new ImageAttributes())
            {
                attributes.SetWrapMode(WrapMode.TileFlipXY);
                if (theme.IsDark && (!selected || !enabled))
                    attributes.SetColorMatrix(Graphite(enabled, selected));
                else if (!enabled && selected)
                    attributes.SetColorMatrix(Graphite(false, true, light: true));
                else if (selected && (pressed || hover))
                {
                    float gain = pressed ? .84f : 1.07f;
                    attributes.SetColorMatrix(new ColorMatrix { Matrix00 = gain, Matrix11 = gain, Matrix22 = gain });
                }
                int horizontal = image.Width > 26 ? 15 : 5;
                int vertical = image.Width > 26 ? 12 : 5;
                DrawSliced(graphics, image, bounds, horizontal, vertical, attributes);
            }
            graphics.Restore(state);
            return true;
        }

        internal static bool Choice(Graphics graphics, Rectangle bounds, AquaTheme theme, bool hover, bool pressed, bool enabled)
        {
            bool highlighted = enabled && (hover || pressed);
            var face = Asset(highlighted ? "combo-prelight" : "combo-normal");
            var arrow = Asset(!enabled ? "combo-arrow-insens" : highlighted ? "combo-arrow-prelight" : "combo-arrow");
            if (face == null || arrow == null || bounds.Width < 2 || bounds.Height < 2) return false;
            var state = graphics.Save();
            graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            graphics.PixelOffsetMode = PixelOffsetMode.Half;
            using (var attributes = new ImageAttributes())
            {
                attributes.SetWrapMode(WrapMode.TileFlipXY);
                if (theme.IsDark) attributes.SetColorMatrix(Graphite(enabled, false));
                DrawSliced(graphics, face, AquaMetrics.FieldFace(bounds, graphics.DpiY), 5, 5, attributes);
            }
            float scale = graphics.DpiX / 96f;
            int width = (int)Math.Round(arrow.Width * scale), height = (int)Math.Round(arrow.Height * scale);
            var arrowBounds = new Rectangle(bounds.Right - (int)Math.Round(9 * scale) - width,
                bounds.Top + (bounds.Height - height) / 2, width, height);
            AquaMenu.PaintIcon(graphics, arrow, arrowBounds, theme, false, enabled || !theme.IsDark);
            graphics.Restore(state);
            return true;
        }

        internal static bool Entry(Graphics graphics, Rectangle bounds, AquaTheme theme, bool focused, bool enabled)
        {
            var face = Asset(focused && enabled ? "entry-shadow-in" : "text-entry");
            if (face == null || bounds.Width < 8 || bounds.Height < 8) return false;
            using (var attributes = new ImageAttributes())
            {
                attributes.SetWrapMode(WrapMode.TileFlipXY);
                if (theme.IsDark)
                {
                    float gain = enabled ? .16f : .21f;
                    attributes.SetColorMatrix(new ColorMatrix {
                        Matrix00 = gain, Matrix11 = gain, Matrix22 = gain, Matrix02 = focused && enabled ? -.28f : 0,
                        Matrix40 = .04f, Matrix41 = .06f, Matrix42 = focused && enabled ? .37f : .09f
                    });
                }
                else if (!enabled)
                    attributes.SetColorMatrix(new ColorMatrix {
                        Matrix00 = .50f, Matrix11 = .50f, Matrix22 = .50f, Matrix40 = .43f, Matrix41 = .45f, Matrix42 = .47f
                    });
                DrawSliced(graphics, face, AquaMetrics.FieldFace(bounds, graphics.DpiY), 3, 3, attributes);
            }
            return true;
        }

        internal static bool MenuTitle(Graphics graphics, Rectangle bounds)
        {
            var face = Asset("menubar-item");
            if (face == null) return false;
            graphics.DrawImage(face, bounds);
            return true;
        }

        internal static bool ScrollPart(Graphics graphics, Rectangle bounds, AquaTheme theme,
            bool vertical, bool thumb, bool active = false)
        {
            if (bounds.Width < 2 || bounds.Height < 2) return false;
            string axis = vertical ? "vert" : "horiz";
            var image = Asset(thumb ? "slider-" + axis + (active ? "-prelight" : "") : "trough-scrollbar-" + axis);
            if (image == null) return false;
            int cap = thumb ? 15 : 30, side = thumb ? 6 : 0;
            var state = graphics.Save();
            graphics.InterpolationMode = InterpolationMode.HighQualityBicubic;
            graphics.PixelOffsetMode = PixelOffsetMode.Half;
            using (var attributes = new ImageAttributes())
            {
                attributes.SetWrapMode(WrapMode.TileFlipXY);
                if (theme.IsDark && !thumb) attributes.SetColorMatrix(Graphite(false, false));
                DrawSliced(graphics, image, bounds, vertical ? side : cap, vertical ? cap : side, attributes);
            }
            graphics.Restore(state);
            return true;
        }

        // Preserve texture alpha while changing its luminance range on graphite chrome.
        private static ColorMatrix Graphite(bool enabled, bool selected, bool light = false)
        {
            float gain = light ? .34f : enabled ? .47f : .25f;
            float red = light ? .52f : selected ? .08f : .045f;
            float green = light ? .57f : selected ? .17f : .065f;
            float blue = light ? .62f : selected ? .23f : .09f;
            return new ColorMatrix(new[] {
                new[] { .2126f * gain, .2126f * gain, .2126f * gain, 0f, 0f },
                new[] { .7152f * gain, .7152f * gain, .7152f * gain, 0f, 0f },
                new[] { .0722f * gain, .0722f * gain, .0722f * gain, 0f, 0f },
                new[] { 0f, 0f, 0f, 1f, 0f }, new[] { red, green, blue, 0f, 1f }
            });
        }

        private static void DrawSliced(Graphics graphics, Bitmap image, Rectangle bounds, int horizontal, int vertical,
            ImageAttributes attributes)
        {
            int left = Math.Min(horizontal, (image.Width - 1) / 2), top = Math.Min(vertical, (image.Height - 1) / 2);
            float scale = graphics.DpiX / 96f;
            int dx = Math.Min((int)Math.Round(left * scale), (bounds.Width - 1) / 2);
            int dy = Math.Min((int)Math.Round(top * scale), (bounds.Height - 1) / 2);
            int[] sx = { 0, left, image.Width - left, image.Width }, sy = { 0, top, image.Height - top, image.Height };
            int[] x = { bounds.Left, bounds.Left + dx, bounds.Right - dx, bounds.Right };
            int[] y = { bounds.Top, bounds.Top + dy, bounds.Bottom - dy, bounds.Bottom };
            for (int row = 0; row < 3; row++)
                for (int col = 0; col < 3; col++)
                {
                    var target = Rectangle.FromLTRB(x[col], y[row], x[col + 1], y[row + 1]);
                    if (target.Width > 0 && target.Height > 0)
                        graphics.DrawImage(image, target, sx[col], sy[row], sx[col + 1] - sx[col], sy[row + 1] - sy[row],
                            GraphicsUnit.Pixel, attributes);
                }
        }
    }
}
