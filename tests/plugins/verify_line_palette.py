"""Exercise the selection tool through a disposable Stylos tool palette.

Pass a configured test installation and a drawing. The optional region is in
input-pane client pixels, as for a mouse drag during raster recognition.
"""
import argparse
import ctypes as C
from ctypes import wintypes as W
from pathlib import Path

import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "better-canvas" / "bench"))
from desktop import callback, capture, launch, user, windows

COMMAND = 0x7468
SURFACE = "StylosLineSelectionSurface"
PANE = "StylosLineSelectionInput"

def wait(get, seconds=30):
    until = time.monotonic() + seconds
    while time.monotonic() < until:
        result = get()
        if result:
            return result
        time.sleep(.05)
    raise AssertionError(f"Timed out waiting for {get.__name__}")

def verify_viewport(canvas, pane):
    # Scrolling can move child windows without changing the viewport rect.
    def origin():
        p = W.POINT()
        user.MapWindowPoints(pane, canvas, C.byref(p), 1)
        return (p.x, p.y)
    expected = origin()
    assert user.SetWindowPos(pane, 0, expected[0] + 37, expected[1] + 19, 0, 0, 0x15)
    wait(lambda: origin() == expected)


def verify_hover(pane, surface, hits, minimum_span):
    from PIL import ImageChops
    user.SendMessageW(pane, 0x2a3, 0, 0)  # WM_MOUSELEAVE
    time.sleep(.10)
    idle = capture(surface).convert("L")
    for x, y, right in hits[::max(1, len(hits) // 80)]:
        point = (y << 16) | ((x + right) // 2)
        user.SendMessageW(pane, 0x200, 0, point)
        time.sleep(.08)
        hovered = capture(surface).convert("L")
        change = ImageChops.subtract(idle, hovered).getbbox()
        if change and max(change[2] - change[0], change[3] - change[1]) >= minimum_span:
            user.SendMessageW(pane, 0x2a3, 0, 0)
            wait(lambda: capture(surface).convert("L").tobytes() == idle.tobytes())
            print("Hover darkened and restored the segment at", change)
            return
    raise AssertionError(f"No hover preview spanned {minimum_span} screen pixels")


def verify_cursor(canvas):
    result = "LineCursorTestResult"
    def probe(command, value=0, point=0):
        user.RemovePropW(canvas, result)
        assert user.PostMessageW(canvas, 0x8000 + 0x6d0 + command, value, point)
        return wait(lambda: user.GetPropW(canvas, result), 5)

    def alt(down):
        user.PostMessageW(canvas, 0x104 if down else 0x105, 0x12,
                         0x20380001 if down else 0xc0380001)

    assert probe(0, 4) & 2, "Alt did not resolve to the drawing gesture"
    alt(True)
    assert probe(1, 0x200, (52 << 16) | 52) == 3, "Alt hover lost the crosshair"
    assert probe(0, 0) == 1
    alt(False)
    assert probe(2) == 3, "Alt without a click activated the menu"
    assert probe(0, 4) == 7, "A native cursor consumer also claimed the drawing gesture"
    alt(True)
    assert probe(1, 0x201, (52 << 16) | 52) == 7
    assert probe(0, 6) == 7
    assert probe(1, 0x200, (64 << 16) | 64) == 7, "Alt+Shift drag lost cursor or capture"
    assert probe(0, 4) == 7
    assert probe(1, 0x200, (70 << 16) | 72) == 7
    assert probe(0, 0) == 1
    alt(False)
    assert probe(1, 0x200, (80 << 16) | 76) == 7, "Alt release interrupted the stroke"
    assert probe(1, 0x202, (80 << 16) | 76) == 3
    assert probe(2) == 3


def verify(executable, source, region, key, probe, hover_span, cursor_probe, prepared=False):
    with tempfile.TemporaryDirectory() as folder:
        directory = Path(folder)
        drawing = directory / source.name
        original = source.read_bytes()
        drawing.write_bytes(original)
        scratch = directory / "temp"
        scratch.mkdir()
        with launch(executable, drawing, {"TEMP": str(scratch), "TMP": str(scratch)}) as app:
            def find(kind, parent=None):
                return next((w for w, c in windows(app.pid, parent) if c == kind), None)
            frame = wait(lambda: find("DrawFrameWnd"))
            canvas = wait(lambda: find("CCelWindow", frame))
            def palette_window():
                found=[]
                @callback
                def visit(w, _):
                    name=C.create_unicode_buffer(64)
                    user.GetClassNameW(w,name,len(name))
                    if name.value=="CToolPalette":
                        found.append(w)
                        return False
                    return True
                user.EnumThreadWindows(app.tid,visit,0)
                return found[0] if found else None
            palette=wait(palette_window)
            if not user.IsWindowVisible(palette):
                user.PostMessageW(frame,0x111,0x5019,0)  # Window > Tool Palette.
                wait(lambda: user.IsWindowVisible(palette))
            button = wait(lambda: user.GetDlgItem(palette, COMMAND))
            assert user.IsWindowVisible(button)
            wait(lambda: user.IsWindowEnabled(button))
            assert user.GetMenuState(user.GetMenu(frame), COMMAND, 0) == -1
            if prepared:
                warm = wait(lambda: user.FindWindowExW(canvas, None, PANE, None), 90)
                surface = wait(lambda: user.FindWindowExW(warm, None, SURFACE, None), 90)
                wait(lambda: user.GetPropW(surface, "StylosLineSelectionReady"), 90)
                assert not user.IsWindowVisible(warm)
                activated = time.perf_counter()
            if key and (cursor_probe or prepared):
                user.PostMessageW(canvas, 0x100, ord(key.upper()), 1)
                user.PostMessageW(canvas, 0x101, ord(key.upper()), 0xc0000001)
            else:
                user.SendMessageW(button, 0xf5, 0, 0)  # BM_CLICK
            def current_pane():
                pane = user.FindWindowExW(canvas, None, PANE, None)
                return pane if pane and user.IsWindowVisible(pane) else None
            pane = wait(current_pane)
            if prepared:
                assert pane == warm and user.IsWindowVisible(surface)
                print(f"Prepared surface activated in {(time.perf_counter()-activated)*1000:.1f} ms", flush=True)
            assert user.SendMessageW(button, 0xf0, 0, 0) == 1  # BM_GETCHECK
            user.SendMessageW(button, 0xf5, 0, 0)
            assert current_pane() == pane
            if region:
                x, y, right, bottom = region
                for msg, px, py in ((0x201,x,y),(0x200,right,bottom),(0x202,right,bottom)):
                    user.PostMessageW(pane, msg, int(msg!=0x202), (py<<16)|px)
                pane = wait(lambda: current_pane() if current_pane()!=pane else None)
            surface = wait(lambda: user.FindWindowExW(pane, None, SURFACE, None), 180)
            wait(lambda: user.IsWindowVisible(surface))
            if cursor_probe:
                verify_cursor(canvas)
            if hover_span:
                verify_viewport(canvas, pane)
            if probe or hover_span:
                # The line-qa probe publishes the number of returned LSV1 paths
                # on the native canvas. Click visible ink inside the tested area.
                import struct
                gdi = C.windll.gdi32
                mask = gdi.CreateRectRgn(0,0,0,0)
                try:
                    wait(lambda: user.GetWindowRgn(surface,mask)>0)
                    size = gdi.GetRegionData(mask,0,None)
                    data = C.create_string_buffer(size)
                    assert gdi.GetRegionData(mask,size,data)
                finally:
                    gdi.DeleteObject(mask)
                client = W.RECT()
                user.GetClientRect(pane,C.byref(client))
                l,t,r,b = region or (0,0,client.right,client.bottom)
                hits = [(max(l,x),y,min(r,right)) for x,y,right,_ in struct.iter_unpack("<iiii",data.raw[32:])
                        if t<=y<b and max(l,x)<min(r,right)]
                if hover_span:
                    verify_hover(pane, surface, hits, hover_span)
            if probe:
                for x,y,right in hits[::max(1,len(hits)//100)]:
                    point = (y<<16)|((x+right)//2)
                    for msg in (0x200,0x201,0x202):
                        user.PostMessageW(pane,msg,int(msg==0x201),point)
                    user.PostMessageW(canvas,0,0,0)
                    time.sleep(.10)
                    if user.GetPropW(canvas,"SelectionQACount"):
                        break
                assert user.GetPropW(canvas,"SelectionQACount"), f"No selected path in {len(hits)} visible ink runs"
            # Give a native palette tool the next stroke, even if it was the
            # same native tool as before activating the external selection tool.
            user.SendMessageW(palette,0x201,1,(200<<16)|32)
            user.SendMessageW(palette,0x202,0,(200<<16)|32)
            wait(lambda: not current_pane())
            assert user.SendMessageW(button,0xf0,0,0)==0
            if key:
                user.PostMessageW(canvas,0x100,ord(key.upper()),1)
                user.PostMessageW(canvas,0x101,ord(key.upper()),0xc0000001)
                wait(current_pane)
                user.PostMessageW(canvas,0x100,0x1b,1)
                wait(lambda: not current_pane())
        assert drawing.read_bytes()==original
        print("Palette activation, vector surface and tool switching passed:",source.name)

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe",type=Path,required=True)
    parser.add_argument("--drawing",type=Path,required=True)
    parser.add_argument("--region",nargs=4,type=int,metavar=("LEFT","TOP","RIGHT","BOTTOM"))
    parser.add_argument("--key",help="Existing single-letter line selection shortcut")
    parser.add_argument("--probe",action="store_true",help="Also validate path delivery with the line-qa test module installed")
    parser.add_argument("--hover-span", type=int, default=0,
                        help="Check viewport anchoring and measure hover on a fixture with a known long stroke")
    parser.add_argument("--cursor-probe", action="store_true",
                        help="Verify Alt hover and captured strokes using the line cursor test plugin")
    parser.add_argument("--prepared", action="store_true", help="Wait for background selection preparation and check reuse of its surface")
    args=parser.parse_args()
    verify(args.exe.resolve(),args.drawing.resolve(),args.region,args.key,args.probe,args.hover_span,args.cursor_probe,args.prepared)
