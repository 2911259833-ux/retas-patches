using System;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    // The shadow is a mouse-transparent, non-activating sibling behind the real menu.
    internal sealed class GlassShadow : NativeWindow, IDisposable
    {
        [StructLayout(LayoutKind.Sequential)]
        private struct Blend { internal byte Operation, Flags, Opacity, Alpha; }
        [StructLayout(LayoutKind.Sequential)]
        private struct Dib
        {
            internal int Header, Width, Height;
            internal short Planes, Bits;
            internal int Compression, Size, X, Y, Colors, Important;
        }
        [DllImport("user32.dll")] private static extern IntPtr GetDC(IntPtr window);
        [DllImport("user32.dll")] private static extern int ReleaseDC(IntPtr window, IntPtr dc);
        [DllImport("gdi32.dll")] private static extern IntPtr CreateCompatibleDC(IntPtr dc);
        [DllImport("gdi32.dll")] private static extern bool DeleteDC(IntPtr dc);
        [DllImport("gdi32.dll")] private static extern bool DeleteObject(IntPtr obj);
        [DllImport("gdi32.dll")] private static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
        [DllImport("gdi32.dll")] private static extern IntPtr CreateDIBSection(IntPtr dc, ref Dib info, uint usage,
            out IntPtr bits, IntPtr section, uint offset);
        [DllImport("user32.dll")] private static extern bool UpdateLayeredWindow(IntPtr window, IntPtr screen,
            ref Point position, ref Size size, IntPtr source, ref Point origin, uint key, ref Blend blend, uint flags);
        [DllImport("user32.dll")] private static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y,
            int width, int height, uint flags);

        internal GlassShadow()
        {
            CreateHandle(new CreateParams { Style = unchecked((int)0x80000000),
                ExStyle = 0x080800A8, Caption = "ATS Glass Shadow" });
        }

        internal bool Show(IntPtr menu, Point position, Size size, int[] pixels)
        {
            IntPtr screen = GetDC(IntPtr.Zero);
            if (screen == IntPtr.Zero) return false;
            IntPtr dc = CreateCompatibleDC(screen), dib = IntPtr.Zero, previous = IntPtr.Zero;
            try
            {
                if (dc == IntPtr.Zero) return false;
                var info = new Dib { Header = 40, Width = size.Width, Height = -size.Height, Planes = 1, Bits = 32 };
                dib = CreateDIBSection(dc, ref info, 0, out IntPtr bits, IntPtr.Zero, 0);
                if (dib == IntPtr.Zero || bits == IntPtr.Zero) return false;
                Marshal.Copy(pixels, 0, bits, pixels.Length);
                previous = SelectObject(dc, dib);
                var origin = Point.Empty;
                var blend = new Blend { Opacity = 255, Alpha = 1 };
                return UpdateLayeredWindow(Handle, screen, ref position, ref size, dc, ref origin, 0, ref blend, 2) &&
                    SetWindowPos(Handle, menu, 0, 0, 0, 0, 0x0053);
            }
            finally
            {
                if (previous != IntPtr.Zero) SelectObject(dc, previous);
                if (dib != IntPtr.Zero) DeleteObject(dib);
                if (dc != IntPtr.Zero) DeleteDC(dc);
                ReleaseDC(IntPtr.Zero, screen);
            }
        }

        protected override void WndProc(ref Message message)
        {
            if (message.Msg == 0x0084) { message.Result = new IntPtr(-1); return; }
            base.WndProc(ref message);
        }

        public void Dispose() { if (Handle != IntPtr.Zero) DestroyHandle(); }
    }
}
