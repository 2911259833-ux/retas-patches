// Capture a gesture at pointer-down so its owner and final position survive a drag outside the grid.
use cpui::{Rect, Waker};
use std::cell::RefCell;
use windows_sys::Win32::{
    Foundation::{HWND, POINT},
    Graphics::Gdi::ScreenToClient,
    UI::{
        HiDpi::GetDpiForWindow,
        Input::KeyboardAndMouse::{GetCapture, ReleaseCapture, SetCapture},
        Shell::{DefSubclassProc, RemoveWindowSubclass, SetWindowSubclass},
        WindowsAndMessaging::*,
    },
};

#[derive(Clone, Copy, Default)]
pub struct Layout {
    pub tracks: Rect,
    pub ruler: Rect,
    pub slider: Rect,
    pub vertical: bool,
    pub first: usize,
    pub last: usize,
    pub frame_count: usize,
    pub offset: f32,
    pub pitch: f32,
}
#[derive(Clone, Copy)]
enum Drag {
    Pan(f32, f32),
    Slider,
    Ruler,
}

#[derive(Default)]
struct Gesture {
    layout: Layout,
    drag: Option<Drag>,
    solo_rect: Rect,
    solo_down: bool,
    solo_clicked: bool,
    seek: Option<(usize, bool)>,
    delta: (f32, f32),
    wake: Option<Waker>,
}
impl Gesture {
    fn sample(&mut self, point: (f32, f32)) -> bool {
        let Some(drag) = self.drag else { return false };
        let l = self.layout;
        match drag {
            Drag::Pan(x, y) => {
                self.delta.0 += x - point.0;
                self.delta.1 += y - point.1;
                self.drag = Some(Drag::Pan(point.0, point.1));
            }
            Drag::Slider => {
                let (at, span) = if l.vertical {
                    (point.1 - l.slider.y, l.slider.h)
                } else {
                    (point.0 - l.slider.x, l.slider.w)
                };
                let fraction = ((at - 8.) / (span - 16.).max(1.)).clamp(0., 1.);
                self.seek = Some((
                    l.first + (fraction * (l.last - l.first) as f32).round() as usize,
                    false,
                ));
            }
            Drag::Ruler => {
                let at = if l.vertical {
                    point.1 - l.ruler.y
                } else {
                    point.0 - l.ruler.x
                };
                let frame = (l.offset + at / l.pitch).floor() as usize;
                self.seek = Some((frame.min(l.frame_count - 1), true));
            }
        }
        if let Some(wake) = &self.wake {
            wake.wake();
        }
        true
    }
}
thread_local! { static GESTURE:RefCell<Gesture>=RefCell::default(); }

pub fn bind(window: HWND, host: HWND, wake: Waker) {
    GESTURE.with_borrow_mut(|g| g.wake = Some(wake));
    unsafe {
        SetWindowSubclass(window, Some(messages), 1, host as usize);
    }
}
pub fn layout(layout: Layout) {
    GESTURE.with_borrow_mut(|g| g.layout = layout);
}
pub fn take_seek() -> Option<(usize, bool)> {
    GESTURE.with_borrow_mut(|g| g.seek.take())
}
pub fn delta() -> (f32, f32) {
    GESTURE.with_borrow_mut(|g| std::mem::take(&mut g.delta))
}

pub fn solo_button(rect: Rect) -> bool {
    GESTURE.with_borrow_mut(|g| {
        g.solo_rect = rect;
        std::mem::take(&mut g.solo_clicked)
    })
}

fn over_tracks(window: HWND, point: POINT) -> bool {
    let scale = unsafe { GetDpiForWindow(window) }.max(96) as f32 / 96.;
    GESTURE.with_borrow(|g| {
        g.layout
            .tracks
            .contains(point.x as f32 / scale, point.y as f32 / scale)
    })
}

fn host_hand(window: HWND, host: usize) -> bool {
    unsafe { SendMessageW(host as HWND, super::POLL + 7, window as usize, 0) == 1 }
}

unsafe extern "system" fn messages(
    w: HWND,
    m: u32,
    wp: usize,
    lp: isize,
    id: usize,
    host: usize,
) -> isize {
    match m {
        // Winit reapplies its cached top-level style when first showing the surface.
        WM_STYLECHANGING if wp as i32 == GWL_STYLE => {
            let change = unsafe { &mut *(lp as *mut STYLESTRUCT) };
            change.styleNew =
                (change.styleNew & !(WS_OVERLAPPEDWINDOW | WS_POPUP)) | WS_CHILD | WS_CLIPSIBLINGS;
            return 0;
        }
        WM_MOUSEACTIVATE if (lp as u16) == HTCLIENT as u16 => {
            let mut cursor = POINT::default();
            let owner = unsafe { GetAncestor(w, GA_ROOT) };
            let foreground = unsafe { GetForegroundWindow() };
            if (foreground == owner || foreground == unsafe { GetAncestor(w, GA_ROOTOWNER) })
                && !owner.is_null()
                && unsafe { GetCursorPos(&mut cursor) } != 0
                && unsafe { ScreenToClient(w, &mut cursor) } != 0
                && over_tracks(w, cursor)
            {
                // Keep the canvas active and still deliver this first click.
                return MA_NOACTIVATE as isize;
            }
        }
        WM_LBUTTONDOWN | WM_LBUTTONDBLCLK | WM_MOUSEMOVE | WM_LBUTTONUP => {
            let scale = unsafe { GetDpiForWindow(w) }.max(96) as f32 / 96.;
            let point = (
                (lp as i16) as f32 / scale,
                ((lp >> 16) as i16) as f32 / scale,
            );
            let over_solo = GESTURE.with_borrow(|g| g.solo_rect.contains(point.0, point.1));
            if matches!(m, WM_LBUTTONDOWN | WM_LBUTTONDBLCLK) && over_solo {
                GESTURE.with_borrow_mut(|g| g.solo_down = true);
                unsafe {
                    SetCapture(w);
                }
                return 0;
            }
            if m == WM_LBUTTONUP && GESTURE.with_borrow_mut(|g| std::mem::take(&mut g.solo_down)) {
                if unsafe { GetCapture() } == w {
                    unsafe {
                        ReleaseCapture();
                    }
                }
                if over_solo {
                    GESTURE.with_borrow_mut(|g| {
                        g.solo_clicked = true;
                        if let Some(w) = &g.wake {
                            w.wake()
                        }
                    });
                }
                return 0;
            }
            if matches!(m, WM_LBUTTONDOWN | WM_LBUTTONDBLCLK) {
                let layout = GESTURE.with_borrow(|g| g.layout);
                let drag = if layout.slider.contains(point.0, point.1) {
                    Some(Drag::Slider)
                } else if layout.ruler.contains(point.0, point.1) {
                    Some(Drag::Ruler)
                } else if layout.tracks.contains(point.0, point.1) && host_hand(w, host) {
                    Some(Drag::Pan(point.0, point.1))
                } else {
                    None
                };
                if drag.is_some() {
                    unsafe {
                        SetCapture(w);
                    }
                    GESTURE.with_borrow_mut(|g| {
                        g.drag = drag;
                        g.sample(point);
                    });
                    return 0;
                }
            } else {
                let claimed = GESTURE.with_borrow_mut(|g| {
                    let claimed = g.sample(point);
                    if m == WM_LBUTTONUP {
                        g.drag = None;
                    }
                    claimed
                });
                if !claimed
                    && m == WM_MOUSEMOVE
                    && wp & 0x73 == 0 // no mouse button held
                    && unsafe { windows_sys::Win32::UI::Input::KeyboardAndMouse::GetFocus() } == w
                    && GESTURE.with_borrow(|g| g.layout.tracks.contains(point.0, point.1))
                {
                    // Moving from a focused toolbar/title bar onto the grid
                    // lets the canvas receive subsequent tool presses/releases.
                    host_hand(w, host);
                }
                if claimed {
                    if m == WM_LBUTTONUP && unsafe { GetCapture() } == w {
                        unsafe {
                            ReleaseCapture();
                        }
                    }
                    return 0;
                }
            }
        }
        WM_CANCELMODE | WM_CAPTURECHANGED => {
            GESTURE.with_borrow_mut(|g| {
                g.drag = None;
                g.solo_down = false;
            });
        }
        WM_NCDESTROY => {
            GESTURE.with_borrow_mut(|g| *g = Gesture::default());
            unsafe {
                RemoveWindowSubclass(w, Some(messages), id);
            }
        }
        _ => {}
    }
    unsafe { DefSubclassProc(w, m, wp, lp) }
}
