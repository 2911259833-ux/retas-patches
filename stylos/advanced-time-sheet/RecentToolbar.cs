using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace AdvancedTimeSheet
{
    internal static class RecentNative
    {
        private const string X86 = "AdvancedTimeSheetRecent32.dll";
        private const string X64 = "AdvancedTimeSheetRecent64.dll";
        private const DllImportSearchPath SearchPath = DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32;

        [DllImport(X86, EntryPoint = "AtsToolbarCreate"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern int Create32(IntPtr handle, int width, int height, out IntPtr frame);
        [DllImport(X64, EntryPoint = "AtsToolbarCreate"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern int Create64(IntPtr handle, int width, int height, out IntPtr frame);
        [DllImport(X86, EntryPoint = "AtsToolbarPresent"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern int Present32(IntPtr frame, int width, int height, IntPtr pixels, int pitch);
        [DllImport(X64, EntryPoint = "AtsToolbarPresent"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern int Present64(IntPtr frame, int width, int height, IntPtr pixels, int pitch);
        [DllImport(X86, EntryPoint = "AtsToolbarClose"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern void Close32(IntPtr frame);
        [DllImport(X64, EntryPoint = "AtsToolbarClose"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern void Close64(IntPtr frame);
        [DllImport(X86, EntryPoint = "AtsRecentOverlay"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern bool Overlay32(IntPtr window, int width, int height, IntPtr pixels);
        [DllImport(X64, EntryPoint = "AtsRecentOverlay"), DefaultDllImportSearchPaths(SearchPath)]
        private static extern bool Overlay64(IntPtr window, int width, int height, IntPtr pixels);

        internal static bool Missing(Exception ex) => ex is DllNotFoundException || ex is EntryPointNotFoundException ||
            ex is BadImageFormatException;

        internal static int Create(IntPtr window, Size size, out IntPtr frame) => IntPtr.Size == 8
            ? Create64(window,size.Width,size.Height,out frame) : Create32(window,size.Width,size.Height,out frame);

        internal static int Present(IntPtr frame, Bitmap bitmap)
        {
            var data = bitmap.LockBits(new Rectangle(Point.Empty,bitmap.Size), ImageLockMode.ReadOnly, bitmap.PixelFormat);
            try {
                return IntPtr.Size == 8 ? Present64(frame,data.Width,data.Height,data.Scan0,data.Stride)
                    : Present32(frame,data.Width,data.Height,data.Scan0,data.Stride);
            }
            finally { bitmap.UnlockBits(data); }
        }

        internal static bool Overlay(IntPtr window, Bitmap bitmap)
        {
            var data = bitmap.LockBits(new Rectangle(Point.Empty,bitmap.Size), ImageLockMode.ReadOnly, bitmap.PixelFormat);
            try {
                return data.Stride == data.Width * 4 && (IntPtr.Size == 8
                    ? Overlay64(window,data.Width,data.Height,data.Scan0) : Overlay32(window,data.Width,data.Height,data.Scan0));
            }
            catch (Exception ex) when (Missing(ex)) { return false; }
            finally { bitmap.UnlockBits(data); }
        }

        internal static void Close(IntPtr frame)
        {
            if (IntPtr.Size == 8) Close64(frame); else Close32(frame);
        }
    }

    internal sealed class RecentActionBar : Panel
    {
        internal FlowLayoutPanel Buttons { get; } = new FlowLayoutPanel {
            AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, WrapContents = false, Margin = Padding.Empty
        };
        private readonly Presenter presenter;
        internal bool UsedDirectX => presenter.UsedDirectX;

        internal RecentActionBar()
        {
            Margin = Padding.Empty;
            AutoSize = true;
            AutoSizeMode = AutoSizeMode.GrowAndShrink;
            Controls.Add(Buttons);
            presenter = new Presenter(Buttons);
            Controls.Add(presenter);
            presenter.BringToFront();
            Buttons.ControlAdded += (_, e) => {
                e.Control.Invalidated += (sender, args) => presenter.RefreshFrame();
                e.Control.GotFocus += (sender, args) => presenter.RefreshFrame();
                e.Control.LostFocus += (sender, args) => presenter.RefreshFrame();
            };
            Buttons.Layout += (_, __) => PositionPresenter();
        }

        public override Size GetPreferredSize(Size proposedSize) => Buttons.GetPreferredSize(proposedSize);

        protected override void OnLayout(LayoutEventArgs e)
        {
            base.OnLayout(e);
            PositionPresenter();
        }

        private void PositionPresenter()
        {
            if (presenter == null) return;
            int width = 0, height = 0;
            foreach (Control button in Buttons.Controls)
            {
                width = Math.Max(width, button.Right + button.Margin.Right);
                height = Math.Max(height, button.Bottom + button.Margin.Bottom);
            }
            var bounds = new Rectangle(0, 0, width, height);
            if (presenter.Bounds != bounds) presenter.Bounds = bounds;
            presenter.RefreshFrame();
        }

        private sealed class Presenter : Control
        {
            private readonly FlowLayoutPanel source;
            private readonly Timer retry = new Timer { Interval = 16 };
            private IntPtr frame;
            private Bitmap bitmap;
            private bool dirty = true, capturing, realPaint, unavailable;
            private int attempts;
            internal bool UsedDirectX { get; private set; }

            internal Presenter(FlowLayoutPanel source)
            {
                this.source = source;
                SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint | ControlStyles.Opaque, true);
                TabStop = false;
                retry.Tick += (_, __) => { retry.Stop(); Invalidate(); };
            }

            internal void RefreshFrame()
            {
                if (capturing || Disposing || IsDisposed) return;
                dirty = true;
                attempts = 0;
                Invalidate();
            }

            protected override void WndProc(ref Message message)
            {
                if (message.Msg == 0x0084) { message.Result = new IntPtr(-1); return; } // HTTRANSPARENT
                bool paint = realPaint;
                realPaint = message.Msg == 0x000f;
                try { base.WndProc(ref message); }
                finally { realPaint = paint; }
            }

            protected override void OnPaint(PaintEventArgs e)
            {
                if (Width <= 0 || Height <= 0) return;
                if (bitmap == null || bitmap.Size != Size)
                {
                    bitmap?.Dispose();
                    bitmap = new Bitmap(Width,Height,PixelFormat.Format32bppArgb);
                    dirty = true;
                }
                if (dirty)
                {
                    capturing = true;
                    try { source.DrawToBitmap(bitmap,new Rectangle(Point.Empty,Size)); }
                    finally { capturing = false; }
                    dirty = false;
                }
                if (!realPaint || !TryPresent()) e.Graphics.DrawImageUnscaled(bitmap,Point.Empty);
            }

            private bool TryPresent()
            {
                if (unavailable) return false;
                try
                {
                    if (frame == IntPtr.Zero && RecentNative.Create(Handle,ClientSize,out frame) < 0)
                    {
                        unavailable = true;
                        return false;
                    }
                    int result = RecentNative.Present(frame,bitmap);
                    if (result == 0) { UsedDirectX = true; attempts = 0; return true; }
                    if (result == unchecked((int)0x887a000a) && ++attempts <= 3)
                    {
                        retry.Start();
                        return true;
                    }
                    if (result == 0x087a0001) return true; // DXGI_STATUS_OCCLUDED
                    CloseFrame();
                    unavailable = true;
                }
                catch (Exception ex) when (RecentNative.Missing(ex)) { unavailable = true; }
                return false;
            }

            private void CloseFrame()
            {
                if (frame == IntPtr.Zero) return;
                RecentNative.Close(frame);
                frame = IntPtr.Zero;
            }

            protected override void OnHandleDestroyed(EventArgs e)
            {
                retry.Stop();
                CloseFrame();
                base.OnHandleDestroyed(e);
            }

            protected override void Dispose(bool disposing)
            {
                base.Dispose(disposing);
                if (disposing) { retry.Dispose(); bitmap?.Dispose(); }
            }
        }
    }

}
