#![windows_subsystem = "windows"]
mod onion;
mod pointer;
use onion::{Onions, Slot};
mod score;
use cpui::{App, Color, Font, Options, Painter, Rect, Ui};
use score::Sheet;
use std::{
    collections::BTreeSet,
    env,
    ffi::OsStr,
    os::windows::ffi::OsStrExt,
    path::{Path, PathBuf},
    time::{Duration, Instant},
};
use windows_sys::Win32::{
    Foundation::HWND,
    System::DataExchange::COPYDATASTRUCT,
    UI::{
        Input::KeyboardAndMouse::{GetFocus, GetKeyState},
        WindowsAndMessaging::*,
    },
};
const POLL: u32 = WM_APP + 40;
fn wide(s: &OsStr) -> Vec<u16> {
    s.encode_wide().chain(Some(0)).collect()
}
fn key(v: u32) -> bool {
    unsafe { GetKeyState(v as i32) < 0 }
}
fn chord(v: u32) -> bool {
    v != 0
        && key(v & 255)
        && key(17) == (v & 256 != 0)
        && key(16) == (v & 512 != 0)
        && key(18) == (v & 1024 != 0)
}
struct Bridge {
    host: HWND,
    owner: HWND,
    window: HWND,
}
impl Bridge {
    fn embed(&mut self) -> bool {
        unsafe {
            let title = wide(OsStr::new(&surface_title()));
            let w = FindWindowW(std::ptr::null(), title.as_ptr());
            if w.is_null() || IsWindow(self.owner) == 0 {
                return false;
            }
            let style = GetWindowLongPtrW(w, GWL_STYLE) as u32;
            SetWindowLongPtrW(
                w,
                GWL_STYLE,
                ((style & !(WS_OVERLAPPEDWINDOW | WS_POPUP)) | WS_CHILD | WS_CLIPSIBLINGS) as isize,
            );
            SetParent(w, self.owner);
            if GetParent(w) != self.owner {
                return false;
            }
            let mut area = windows_sys::Win32::Foundation::RECT::default();
            GetClientRect(self.owner, &mut area);
            SetWindowPos(
                w,
                std::ptr::null_mut(),
                0,
                0,
                area.right,
                area.bottom,
                SWP_NOACTIVATE | SWP_NOZORDER | SWP_FRAMECHANGED,
            );
            self.window = w;
            true
        }
    }
    fn send(&self, m: u32, l: isize) -> isize {
        unsafe { SendMessageW(self.host, m, self.window as usize, l) }
    }
    fn path_request(&self, kind: usize, path: &Path) -> bool {
        let bytes = wide(path.as_os_str());
        if bytes.len() > 260 {
            return false;
        }
        let cd = COPYDATASTRUCT {
            dwData: kind,
            cbData: (bytes.len() * 2) as u32,
            lpData: bytes.as_ptr() as *mut _,
        };
        self.send(WM_COPYDATA, &cd as *const _ as isize) == 1
    }
    fn present(
        &self,
        paths: [Option<&Path>; 121],
        offsets: [i32; 20],
        selected: usize,
        hide: bool,
        exposure: ExposureSelection,
    ) -> isize {
        #[repr(C)]
        struct Packet {
            paths: [[u16; 260]; 121],
            offsets: [i32; 20],
            selected: u32,
            hide: u32,
            exposure: ExposureSelection,
        }
        let mut packet = Packet {
            paths: [[0; 260]; 121],
            offsets,
            selected: selected as u32,
            hide: hide as u32,
            exposure,
        };
        for (dst, p) in packet.paths.iter_mut().zip(paths) {
            if let Some(p) = p {
                let s = wide(p.as_os_str());
                if s.len() > 260 {
                    return 0;
                }
                dst[..s.len()].copy_from_slice(&s);
            }
        }
        let cd = COPYDATASTRUCT {
            dwData: 1,
            cbData: size_of_val(&packet) as u32,
            lpData: (&mut packet as *mut Packet).cast(),
        };
        self.send(WM_COPYDATA, &cd as *const _ as isize)
    }
}
const POINT: f32 = 96.0 / 72.0;
const DIVIDER: f32 = 2.0 * POINT;

fn centered(p: &mut Painter, cell: Rect, label: &str, color: Color) {
    let font = Font::ui(13.);
    let x = cell.x + (cell.w - p.measure(font, label)) * 0.5;
    // CPUI positions a canvas text run by the top of its line box.
    p.text(font, (x, cell.y + (cell.h - 16.) * 0.5), label, color);
}

fn track_border(
    p: &mut Painter,
    r: Rect,
    thickness: f32,
    color: Color,
    vertical: bool,
    start: bool,
    end: bool,
) {
    if !vertical || start {
        p.rect(Rect::new(r.x, r.y, r.w, thickness), color);
    }
    if !vertical || end {
        p.rect(
            Rect::new(r.x, r.bottom() - thickness, r.w, thickness),
            color,
        );
    }
    if vertical || start {
        p.rect(Rect::new(r.x, r.y, thickness, r.h), color);
    }
    if vertical || end {
        p.rect(Rect::new(r.right() - thickness, r.y, thickness, r.h), color);
    }
}

fn numbered_tick(p: &mut Painter, cell: Rect, vertical: bool, label: &str, color: Color) {
    let gap = if vertical {
        p.measure(Font::ui(13.), label)
    } else {
        16.
    } + 4.;
    let line = ruler_tick(cell, vertical, 1.);
    let length = ((if vertical { line.w } else { line.h }) - gap) * 0.5;
    if length <= 0. {
        return;
    }
    if vertical {
        p.rect(Rect::new(line.x, line.y, length, line.h), color);
        p.rect(
            Rect::new(line.right() - length, line.y, length, line.h),
            color,
        );
    } else {
        p.rect(Rect::new(line.x, line.y, line.w, length), color);
        p.rect(
            Rect::new(line.x, line.bottom() - length, line.w, length),
            color,
        );
    }
}
fn ruler_tick(cell: Rect, vertical: bool, fraction: f32) -> Rect {
    if vertical {
        let length = cell.w * fraction;
        Rect::new(
            cell.x + (cell.w - length) * 0.5,
            cell.y + (cell.h - 1.) * 0.5,
            length,
            1.,
        )
    } else {
        let length = cell.h * fraction;
        Rect::new(
            cell.x + (cell.w - 1.) * 0.5,
            cell.y + (cell.h - length) * 0.5,
            1.,
            length,
        )
    }
}

#[repr(C)]
struct ExposureSelection {
    frame: i32,
    bank: i32,
    split: i32,
    tracks: [u8; 100],
    included: [u8; 100],
}
struct Panel {
    bridge: Bridge,
    sheet: Sheet,
    layer: usize,
    frame: usize,
    exposure_frame: usize,
    first: usize,
    last: usize,
    marked: usize,
    selected: BTreeSet<(usize, usize)>,
    playing: bool,
    last_tick: Instant,
    onion: bool,
    onions: Onions,
    entry: Option<usize>,
    entry_text: String,
    focus_entry: bool,
    flags: u32,
    style: (isize, isize),
    plan_dirty: bool,
    solo: bool,
    scope_revision: Option<isize>,
    checked_scope: Instant,
    keys_down: [bool; 2],
    dirty: bool,
    started: bool,
    message: String,
    layer_offset: f32,
    frame_offset: f32,
    viewport_frames: f32,
    follow_frame: bool,
    drag_cell: Option<(usize, usize)>,
}
impl Panel {
    fn mark(&mut self, end: bool) {
        if end {
            self.last = self.marked;
            self.first = self.first.min(self.last)
        } else {
            self.first = self.marked;
            self.last = self.last.max(self.first)
        }
    }
    fn seek(&mut self, f: usize) {
        self.dirty |= self
            .sheet
            .layers
            .iter()
            .enumerate()
            .any(|(i, l)| (i == self.layer || l.visible) && l.index(self.frame) != l.index(f));
        self.frame = f;
        self.follow_frame = true;
    }
    fn step(&mut self, d: i32) {
        let l = &self.sheet.layers[self.layer];
        let r = l.adjacent(self.frame, d).or_else(|| {
            if d < 0 {
                l.runs.iter().rev().find(|r| !r.label.is_empty())
            } else {
                l.runs.iter().find(|r| !r.label.is_empty())
            }
        });
        if let Some(r) = r {
            self.seek(r.start)
        }
    }
    fn present(&mut self) {
        let l = &self.sheet.layers[self.layer];
        let current = l.at(self.frame);
        let mut paths = [None; 121];
        let mut offsets = [0; 20];
        paths[0] = current.and_then(|r| r.path.as_deref());
        if self.onion && l.visible && paths[0].is_some() {
            for (i, d) in self.onions.selected().enumerate() {
                paths[i + 1] = l.adjacent(self.frame, d).and_then(|r| r.path.as_deref());
                offsets[i] = d;
            }
        }
        // A native editable-cel handoff does not change held exposures on other tracks.
        if !self.solo
            && self.sheet.layers.iter().enumerate().any(|(i, l)| {
                i != self.layer && l.visible && l.index(self.exposure_frame) != l.index(self.frame)
            })
        {
            self.exposure_frame = self.frame;
        }
        let mut exposure = ExposureSelection {
            frame: self.exposure_frame as i32,
            bank: i32::from(!score::key_animation(&self.sheet.bank)),
            split: l.column as i32,
            tracks: [0; 100],
            included: [0; 100],
        };
        for (i, layer) in self.sheet.layers.iter().enumerate() {
            exposure.included[layer.column] = 1;
            exposure.tracks[layer.column] =
                u8::from(layer.visible && (!self.solo || i == self.layer));
        }
        let result = self.bridge.present(
            paths,
            offsets,
            self.layer,
            !l.visible || paths[0].is_none(),
            exposure,
        );
        if result == 2 {
            return;
        } // Keep the most recent playhead dirty while Stylos owns capture.
        if result == 1 {
            self.message = match current {
                Some(r) if !r.label.is_empty() && r.path.is_none() => {
                    format!("找不到胶片 {}{}", l.name, r.label)
                }
                _ => String::new(),
            };
            self.dirty = false;
        } else {
            self.playing = false;
            self.message = "切换未完成，可重新选择帧".into();
            self.dirty = false;
        }
    }
    fn edit(&mut self, k: usize, from: Option<usize>, to: usize) {
        self.playing = false;
        if self.bridge.send(POLL + 5, 0) != 1 {
            self.message = "请先关闭 Stylos 中打开的律表，再修改曝光".into();
            return;
        }
        match self.sheet.apply(k, from, to) {
            Ok(()) => {
                self.plan_dirty = true;
                self.dirty = true;
            }
            Err(e) => self.message = e,
        }
    }
    fn step_button(&mut self, ui: &mut Ui, direction: i32, label: &str) {
        let button = ui.button(label).tooltip(if direction < 0 {
            "前一赛璐珞"
        } else {
            "后一赛璐珞"
        });
        let button = if self.flags & 1 != 0 {
            button.small().w(32)
        } else {
            button
        };
        if button.clicked() && self.bridge.send(POLL + 6, direction as isize) == 0 {
            self.step(direction);
        }
    }
    fn onion_lane(&mut self, ui: &mut Ui, slots: &[Slot], vertical: bool, length: f32, gap: f32) {
        match self
            .onions
            .lane(ui, slots, vertical, length, gap, self.style.1 as u32)
        {
            Some(Slot::Offset(n)) => {
                self.onions.toggle(n);
                self.dirty = true;
            }
            Some(Slot::More(side)) => {
                self.entry = Some(side);
                self.entry_text.clear();
                self.focus_entry = true;
                unsafe {
                    windows_sys::Win32::UI::Input::KeyboardAndMouse::SetFocus(self.bridge.window);
                }
            }
            None => {}
        }
    }
    fn distance_editor(&mut self, ui: &mut Ui, side: usize, width: f32) {
        ui.row().px(3).gap(2).children(|ui| {
            let field = ui
                .text_input(&mut self.entry_text)
                .placeholder(if side == 0 {
                    "前张距离"
                } else {
                    "后张距离"
                })
                .w((width - 100.).clamp(46., 170.))
                .response();
            if self.focus_entry {
                ui.focus(&field);
                self.focus_entry = false;
            }
            let add = ui.button("添加").small().clicked() || field.submitted();
            if add {
                match self.entry_text.trim().parse::<i32>() {
                    Ok(n) if n > 0 => {
                        if self.onions.add(side, n) {
                            self.entry = None;
                            self.dirty = true;
                            self.message.clear();
                        } else {
                            self.message = format!("每侧最多 {} 格", self.onions.limit);
                        }
                    }
                    _ => self.message = "请输入正整数".into(),
                }
            }
            if ui.button("取消").small().clicked() || ui.key_pressed(cpui::Key::Escape) {
                self.entry = None;
                self.message.clear();
            }
        });
    }
    fn grid(&mut self, ui: &mut Ui, width: f32, grid_height: f32) {
        let vertical = self.flags & 1 != 0;
        let left = vertical && self.flags & 2 != 0;
        let slider = 18.;
        let label = if vertical { 44. } else { 85. };
        let header = 27. + DIVIDER;
        let dx = if vertical { 47.6 } else { 43. };
        let dy = 26.;
        let gap = dy * 0.2;
        let sx = dx + if vertical { gap } else { 0. };
        let sy = dy + if vertical { 0. } else { gap };
        let origin_x = if left { slider } else { 0. };
        let w = width - if vertical { slider } else { 0. };
        let h = grid_height - if vertical { 0. } else { slider } - DIVIDER;
        let (visible_frames, visible_layers) = if vertical {
            ((h - header) / sy, (w - label) / sx)
        } else {
            ((w - label) / sx, (h - header) / sy)
        };
        let (mx, my) = pointer::delta();
        let (df, dl) = if vertical {
            (my / sy, mx / sx)
        } else {
            (mx / sx, my / sy)
        };
        self.frame_offset = (self.frame_offset + df).clamp(0., (self.sheet.frames - 1) as f32);
        self.layer_offset =
            (self.layer_offset + dl).clamp(0., (self.sheet.layers.len() - 1) as f32);
        // The embedded surface receives its actual client extent after the
        // first layout. Keep a playhead that was visible before a shrink.
        let f = self.frame as f32;
        let was_visible =
            f >= self.frame_offset && f + 1. <= self.frame_offset + self.viewport_frames;
        let keep_frame = visible_frames < self.viewport_frames && was_visible && df == 0.;
        self.viewport_frames = visible_frames;
        if self.follow_frame || keep_frame {
            if f < self.frame_offset {
                self.frame_offset = f
            }
            if f + 1. > self.frame_offset + visible_frames {
                self.frame_offset = (f + 1. - visible_frames.floor().max(1.)).max(0.)
            }
            if (self.layer as f32) < self.layer_offset {
                self.layer_offset = self.layer as f32;
            }
            if self.layer as f32 + 1. > self.layer_offset + visible_layers {
                self.layer_offset =
                    (self.layer as f32 + 1. - visible_layers.floor().max(1.)).max(0.);
            }
            self.follow_frame = false;
        }
        let first_f = self.frame_offset.floor() as usize;
        let first_l = self.layer_offset.floor() as usize;
        // Stop at the last complete trailing cell. The leading cell can be
        // partially visible during smooth panning beneath a frozen header.
        let frame_end = (self.frame_offset + visible_frames).floor() as usize;
        let layer_end = (self.layer_offset + visible_layers + gap / if vertical { sx } else { sy })
            .floor() as usize;
        let frames = first_f..frame_end.min(self.sheet.frames);
        let layers = first_l..layer_end.min(self.sheet.layers.len());
        let cell = |f: usize, l: usize| {
            let time = f as f32 - self.frame_offset;
            let track = l as f32 - self.layer_offset;
            let (col, row) = if vertical {
                (track, time)
            } else {
                (time, track)
            };
            Rect::new(origin_x + label + col * sx, header + row * sy, dx, dy)
        };
        let bar = if vertical {
            Rect::new(if left { 0. } else { w }, 0., slider, grid_height)
        } else {
            Rect::new(0., h + DIVIDER, w, slider)
        };
        let ruler = if vertical {
            Rect::new(origin_x, header, label, h - header)
        } else {
            Rect::new(label, DIVIDER, w - label, header - DIVIDER)
        };
        let response = ui.canvas(width, grid_height).paint(|p| {
            let bg = Color::hex(0xffffff);
            let fg = Color::hex(0x1a1a1a);
            let line = Color::hex(0xe1e1e1);
            let held = Color::hex(0xf0f0f0);
            p.rect(Rect::new(0., 0., width, grid_height), bg);
            for k in layers.clone() {
                let l = &self.sheet.layers[k];
                for f in frames.clone() {
                    let r = cell(f, k);
                    let run = l.at(f).filter(|a| !a.label.is_empty());
                    let anchor = run.is_some_and(|a| a.start == f);
                    let selected = self.selected.contains(&(k, f));
                    let active = f == self.frame && k == self.layer;
                    let fill = match (selected, active) {
                        (true, true) => Color::hex(0xff9cff),
                        (true, false) => Color::hex(0x439cff),
                        _ if run.is_some() && !anchor => held,
                        _ => bg,
                    };
                    p.rect(r, fill);
                    let start = run.is_none() || anchor;
                    let end = run.is_none()
                        || f + 1 == self.sheet.frames
                        || l.at(f + 1).is_some_and(|next| next.start == f + 1);
                    let (stroke, ink) = if anchor { (1. + POINT, fg) } else { (1., line) };
                    track_border(p, r, stroke, ink, vertical, start, end);
                    if anchor {
                        p.rect(Rect::new(r.x, r.y, 1. + 2. * POINT, r.h), fg);
                    }
                    if active || selected {
                        let outline = if selected { fill } else { Color::hex(0xee5544) };
                        track_border(p, r, 1. + POINT, outline, vertical, true, true);
                        if anchor {
                            p.rect(Rect::new(r.x, r.y, 1. + 2. * POINT, r.h), outline);
                        }
                    }
                    if let Some(a) = run {
                        if anchor {
                            centered(p, r, &a.label, fg);
                        }
                        if l.at(f + 1)
                            .is_some_and(|next| next.start == f + 1 && next.stop)
                        {
                            if vertical {
                                for y in [r.bottom() - dy * 0.1 - 1., r.bottom() - 1.] {
                                    p.rect(Rect::new(r.x, y, dx, 1.), fg);
                                }
                            } else {
                                for x in [r.right() - dx * 0.1 - 1., r.right() - 1.] {
                                    p.rect(Rect::new(x, r.y, 1., dy), fg);
                                }
                            }
                        }
                    }
                }
            }
            // Repaint the frozen headers over the leading partial cell during a drag.
            let strip = if vertical {
                Rect::new(origin_x, 0., w, header)
            } else {
                Rect::new(0., 0., label, h)
            };
            p.rect(strip, fg);
            for k in layers.clone() {
                let l = &self.sheet.layers[k];
                let r = cell(first_f, k);
                let box_ = if vertical {
                    Rect::new(r.x, DIVIDER, dx, header - DIVIDER)
                } else {
                    Rect::new(0., r.y, label, dy)
                };
                if k == self.layer {
                    p.rect(box_, Color::hex(0x597766));
                }
                p.text(
                    Font::ui(13.),
                    (box_.x + 4., box_.y + (box_.h - 16.) * 0.5),
                    format!(
                        "{} {}",
                        if l.visible && (!self.solo || k == self.layer) {
                            "☑"
                        } else {
                            "☐"
                        },
                        l.name
                    ),
                    bg,
                );
            }
            let ruler = if vertical {
                Rect::new(origin_x, 0., label, h)
            } else {
                Rect::new(0., 0., w, header)
            };
            p.rect(ruler, bg);
            for f in frames.clone() {
                let r = cell(f, first_l);
                let box_ = if vertical {
                    Rect::new(origin_x, r.y, label, dy)
                } else {
                    Rect::new(r.x, DIVIDER, dx, header - DIVIDER)
                };
                if f == self.frame || f == self.first || f == self.last {
                    p.rect(
                        box_,
                        Color::hex(if f == self.frame { 0xd63838 } else { 0x439cff }),
                    );
                }
                if self.flags & 4 == 0 || f % 6 == 0 {
                    let text = (f + 1).to_string();
                    let color = if f == self.frame { bg } else { fg };
                    if self.flags & 4 != 0 {
                        numbered_tick(p, box_, vertical, &text, color);
                    }
                    centered(p, box_, &text, color);
                } else {
                    let fraction = if f % 6 == 3 { 0.8 } else { 0.4 };
                    p.rect(
                        ruler_tick(box_, vertical, fraction),
                        if f == self.frame { bg } else { fg },
                    );
                }
            }
            p.rect(Rect::new(origin_x, 0., label, header), fg);
            if frames.contains(&self.frame) {
                let r = cell(self.frame, first_l);
                let red = Color::hex(0xd63838);
                // Clip the leading partial cell against the fixed layer header.
                if vertical {
                    for y in [r.y, r.bottom() - 1.5] {
                        if y >= header {
                            p.rect(Rect::new(origin_x, y, w, 1.5), red);
                        }
                    }
                } else {
                    for x in [r.x, r.right() - 1.5] {
                        if x >= label {
                            p.rect(Rect::new(x, DIVIDER, 1.5, h - DIVIDER), red);
                        }
                    }
                }
            }
            let t = (self.frame.clamp(self.first, self.last) - self.first) as f32
                / (self.last - self.first).max(1) as f32;
            p.rect(bar, line);
            let knob = if vertical {
                Rect::new(
                    bar.x + 2.,
                    t * (grid_height - 16.).max(0.),
                    slider - 4.,
                    16.,
                )
            } else {
                Rect::new(t * (w - 16.).max(0.), bar.y + 2., 16., slider - 4.)
            };
            p.rounded(knob, 4., Color::hex(0x439cff));
            for y in [0., h] {
                p.rect(Rect::new(0., y, width, DIVIDER), held);
            }
        });
        ui.grab(&response);
        let rect = response.rect();
        let absolute = |r: Rect| Rect::new(rect.x + r.x, rect.y + r.y, r.w, r.h);
        pointer::layout(pointer::Layout {
            tracks: absolute(Rect::new(
                origin_x + label,
                header,
                (w - label).max(0.),
                (h - header).max(0.),
            )),
            slider: absolute(bar),
            ruler: absolute(ruler),
            vertical,
            first: self.first,
            last: self.last,
            frame_count: self.sheet.frames,
            offset: self.frame_offset,
            pitch: if vertical { sy } else { sx },
        });
        if let Some((px, py)) = ui.pointer() {
            let (x, y) = (px - rect.x, py - rect.y);
            let bar = if vertical {
                if left {
                    x < slider
                } else {
                    x >= rect.w - slider
                }
            } else {
                y >= rect.h - slider
            };
            let col = ((x - origin_x - label) / sx
                + (if vertical {
                    self.layer_offset
                } else {
                    self.frame_offset
                }))
            .floor() as isize;
            let row = ((y - header) / sy
                + (if vertical {
                    self.frame_offset
                } else {
                    self.layer_offset
                }))
            .floor() as isize;
            let in_col = x >= origin_x + label;
            let in_row = y >= header;
            let (fi, li) = if vertical { (row, col) } else { (col, row) };
            let (on_time, on_layer) = if vertical {
                (in_row, in_col)
            } else {
                (in_col, in_row)
            };
            let f = fi.max(0) as usize;
            let l = li.max(0) as usize;
            let inside = rect.contains(px, py) && y >= DIVIDER && y < h;
            let track_coord = if vertical {
                x - origin_x - label
            } else {
                y - header
            };
            let (stride, thickness) = if vertical { (sx, dx) } else { (sy, dy) };
            let in_track = !on_layer
                || (track_coord + self.layer_offset * stride).rem_euclid(stride) < thickness;
            let displayed = (!on_time || frames.contains(&f)) && (!on_layer || layers.contains(&l));
            let hit = displayed
                && inside
                && !bar
                && on_time
                && on_layer
                && in_track
                && l < self.sheet.layers.len()
                && f < self.sheet.frames;
            if self.flags & 8 != 0 && response.pressed() && hit && self.drag_cell.is_none() {
                self.drag_cell = Some((l, f))
            }
            if !response.pressed() {
                if let Some((k, src)) = self.drag_cell.take() {
                    if hit && l == k && f != src && self.flags & 8 != 0 {
                        self.edit(k, Some(src), f);
                        return;
                    }
                }
            }
            if response.clicked() {
                if !inside || !in_track || !displayed {
                    return;
                }
                if on_time && f < self.sheet.frames && !on_layer {
                    self.marked = f;
                    self.seek(f);
                }
                if on_layer && l < self.sheet.layers.len() && (!on_time || f < self.sheet.frames) {
                    self.layer = l;
                    self.dirty = true;
                    if !on_time {
                        if (if vertical {
                            track_coord - (l as f32 - self.layer_offset) * sx
                        } else {
                            x
                        }) < 22.
                        {
                            self.sheet.layers[l].visible ^= true;
                        }
                    } else {
                        if !key(17) {
                            self.selected.clear();
                        }
                        if !self.selected.insert((l, f)) {
                            self.selected.remove(&(l, f));
                        }
                        self.marked = f;
                        if response.double_clicked() {
                            self.seek(f)
                        }
                    }
                }
            }
        }
        if !response.pressed() {
            self.drag_cell = None;
        }
    }
}
impl App for Panel {
    fn ui(&mut self, ui: &mut Ui<'_>) {
        if !self.started {
            let waker = ui.waker();
            std::thread::spawn(move || {
                loop {
                    std::thread::sleep(Duration::from_millis(120));
                    waker.wake()
                }
            });
            self.started = true;
        }
        if self.bridge.window.is_null() {
            if !self.bridge.embed() {
                ui.close_window();
                return;
            }
            pointer::bind(self.bridge.window, self.bridge.host, ui.waker());
        }
        if unsafe { IsWindow(self.bridge.host) } == 0 {
            ui.close_window();
            return;
        }
        let cmd = self.bridge.send(POLL, 0);
        if cmd == -2 {
            return;
        }
        if cmd == -1 {
            ui.close_window();
            return;
        }
        let flags = self.bridge.send(POLL + 1, 0) as u32;
        let rebuild = self.plan_dirty;
        if rebuild {
            self.plan_dirty = false;
        }
        if rebuild
            || ((flags ^ self.flags) & 32) != 0
            || self.checked_scope.elapsed() >= Duration::from_millis(500)
        {
            self.checked_scope = Instant::now();
            let full = flags & 32 != 0;
            let revision = if full {
                -1
            } else {
                self.bridge.send(POLL + 9, 0)
            };
            let remapped = self.sheet.catalog_changed();
            if remapped
                || rebuild
                || self.scope_revision != Some(revision)
                || ((flags ^ self.flags) & 32) != 0
            {
                let column = self.sheet.layers.get(self.layer).map(|l| l.column);
                let prior: Vec<_> = self.sheet.layers.iter().map(|l| l.column).collect();
                self.sheet
                    .scope(|dir| full || self.bridge.path_request(3, dir));
                let changed = prior
                    .into_iter()
                    .ne(self.sheet.layers.iter().map(|l| l.column));
                if changed || rebuild || remapped {
                    let source = if self.sheet.layers.is_empty() {
                        Path::new("")
                    } else {
                        &self.sheet.path
                    };
                    self.bridge.path_request(4, source);
                    self.layer = self
                        .sheet
                        .layers
                        .iter()
                        .position(|l| Some(l.column) == column)
                        .unwrap_or(0);
                    self.selected.clear();
                    self.drag_cell = None;
                    self.layer_offset = self
                        .layer_offset
                        .min(self.sheet.layers.len().saturating_sub(1) as f32);
                    self.follow_frame = true;
                    self.dirty = true;
                }
                self.scope_revision = Some(revision);
            }
        }
        if self.sheet.layers.is_empty() {
            ui.text("胶片图层中没有与律表匹配的轨道");
            self.playing = false;
            self.flags = flags;
            return;
        }
        match cmd {
            1 => self.step(-1),
            2 => self.step(1),
            3 => self.mark(false),
            4 => self.mark(true),
            _ => {}
        }
        let pending = self.bridge.send(POLL + 10, 0).max(0) as usize;
        let failed = self.bridge.send(POLL + 11, 0);
        let style = (self.bridge.send(POLL + 3, 0), self.bridge.send(POLL + 4, 0));
        if rebuild || self.flags != flags || self.style != style {
            self.flags = flags;
            self.style = style;
            self.dirty = true
        }
        let chords = self.bridge.send(POLL + 2, 0) as u32;
        for i in 0..2 {
            let down =
                unsafe { GetFocus() } == self.bridge.window && chord((chords >> (i * 16)) & 0xffff);
            if down && !self.keys_down[i] {
                self.mark(i == 1)
            }
            self.keys_down[i] = down;
        }
        if let Some((f, mark)) = pointer::take_seek() {
            self.playing = false;
            if mark {
                self.marked = f;
            }
            if f != self.frame {
                self.seek(f);
            }
        }
        if self.playing {
            ui.request_repaint();
            let elapsed = (self.last_tick.elapsed().as_secs_f64() * self.sheet.fps as f64) as usize;
            if elapsed > 0 {
                let len = self.last - self.first + 1;
                self.seek(
                    self.first
                        + (self.frame.clamp(self.first, self.last) - self.first + elapsed) % len,
                );
                self.last_tick += Duration::from_secs_f64(elapsed as f64 / self.sheet.fps as f64);
            }
        }
        let limit = self.bridge.send(POLL + 8, 0) as usize;
        if self.onions.set_limit(limit) {
            self.dirty = true;
        }
        let (width, height) = ui.window_size();
        let vertical = self.flags & 1 != 0;
        let lanes = self.onions.lanes();
        let combined: Vec<_> = lanes.iter().flatten().copied().collect();
        let available = (width - 8.).max(1.);
        let gap = if !vertical && width > 635. { 16. } else { 6. };
        let total = Onions::length(&combined, vertical, gap);
        let inline = !vertical && total + 185. <= available;
        let split = total
            > if vertical {
                height - if vertical { 96. } else { 76. }
            } else {
                available
            };
        let grid_height = (height
            - 30.
            - if vertical { 96. } else { 76. }
            - if vertical || inline {
                0.
            } else if split {
                64.
            } else {
                32.
            })
        .max(1.);
        let grid_height = (grid_height - if self.entry.is_some() { 34. } else { 0. }).max(1.);
        ui.column().gap(2).children(|ui| {
            ui.row().w_fill().p(3).gap(2).children(|ui| {
                if ui.button(if self.playing { "Ⅱ" } else { "▶" }).clicked() {
                    self.playing ^= true;
                    self.last_tick = Instant::now();
                    if self.playing && !(self.first..=self.last).contains(&self.frame) {
                        self.seek(self.first)
                    }
                }
                if vertical {
                    ui.column().gap(1).children(|ui| {
                        self.step_button(ui, -1, "↑");
                        self.step_button(ui, 1, "↓");
                    });
                } else {
                    self.step_button(ui, -1, "‹");
                    self.step_button(ui, 1, "›");
                }
                ui.canvas(8, 1).paint(|_| {});
                if ui
                    .button(if self.onion { "◉" } else { "○" })
                    .tooltip("启用／关闭洋葱皮")
                    .clicked()
                {
                    self.onion ^= true;
                    self.dirty = true
                }
                if inline {
                    self.onion_lane(ui, &combined, false, available - 185., gap);
                }
            });
            if !vertical && !inline {
                if split {
                    for lane in &lanes {
                        self.onion_lane(ui, lane, false, available, gap);
                    }
                } else {
                    self.onion_lane(ui, &combined, false, available, gap);
                }
            }
            ui.row().w_fill().px(3).gap(4).children(|ui| {
                if ui.button("‹ 图层").tooltip("向前滚动图层").clicked() {
                    self.layer_offset = (self.layer_offset - 1.).max(0.)
                }
                if ui.button("图层 ›").tooltip("向后滚动图层").clicked() {
                    self.layer_offset =
                        (self.layer_offset + 1.).min((self.sheet.layers.len() - 1) as f32)
                }
                if failed < 0 {
                    ui.text("共享曝光缓存不可用");
                } else if pending > 0 {
                    ui.text(format!(
                        "缓存 {}/{}",
                        self.sheet.frames.saturating_sub(pending),
                        self.sheet.frames
                    ));
                } else if failed > 0 {
                    ui.text(format!("{} 帧曝光未完成", failed));
                }
                if !self.message.is_empty() {
                    ui.text(&self.message);
                }
                ui.spacer();
                if ui
                    .button("＋")
                    .disabled(self.flags & 8 == 0)
                    .tooltip("在选中格添加曝光张")
                    .clicked()
                {
                    self.edit(self.layer, None, self.marked)
                }
            });
            if let Some(side) = self.entry {
                self.distance_editor(ui, side, width);
            }
            if vertical {
                ui.row().items_start().gap(3).children(|ui| {
                    let mut used = 0.;
                    for lane in if split {
                        lanes.as_slice()
                    } else {
                        std::slice::from_ref(&combined)
                    } {
                        let scroll = Onions::length(lane, true, gap) > grid_height;
                        used += Onions::lane_width(lane) + 3. + if scroll { 6. } else { 0. };
                        self.onion_lane(ui, lane, true, grid_height, gap);
                    }
                    self.grid(ui, (width - used).max(1.), grid_height);
                });
            } else {
                self.grid(ui, width, grid_height);
            }
            ui.row().w_fill().px(3).children(|ui| {
                ui.spacer();
                let toggle = ui
                    .button(if self.solo {
                        "显示其他图层"
                    } else {
                        "隐藏其他图层"
                    })
                    .small()
                    .response();
                if pointer::solo_button(toggle.rect()) || toggle.clicked() {
                    self.solo = !self.solo;
                    self.dirty = true;
                }
            });
        });
        if self.dirty {
            self.present()
        }
    }
}
fn surface_title() -> String {
    format!("RetasTimelineSurface-{}", std::process::id())
}
fn main() {
    let args: Vec<_> = env::args_os().collect();
    if args.len() != 5 {
        return;
    }
    let handle = |i: usize| args[i].to_string_lossy().parse::<usize>().unwrap_or(0) as HWND;
    let bridge = Bridge {
        host: handle(1),
        owner: handle(2),
        window: std::ptr::null_mut(),
    };
    unsafe {
        use windows_sys::Win32::UI::HiDpi::{
            GetWindowDpiAwarenessContext, SetProcessDpiAwarenessContext,
        };
        SetProcessDpiAwarenessContext(GetWindowDpiAwarenessContext(bridge.owner));
    }
    // The rendering thread may no longer receive redraws if Stylos exits while
    // the palette is minimized. A process handle also covers abnormal host exit.
    let mut host_pid = 0;
    let host_process = unsafe {
        GetWindowThreadProcessId(bridge.host, &mut host_pid);
        windows_sys::Win32::System::Threading::OpenProcess(0x00100000, 0, host_pid)
    };
    if host_process.is_null() {
        return;
    }
    let handle = host_process as usize;
    std::thread::spawn(move || unsafe {
        if windows_sys::Win32::System::Threading::WaitForSingleObject(handle as _, u32::MAX) == 0 {
            std::process::exit(0);
        }
    });
    let cel = PathBuf::from(&args[3]);
    let sheet = match Sheet::open(&cel) {
        Ok(s) => s,
        Err(e) => {
            unsafe {
                MessageBoxW(
                    bridge.owner,
                    wide(OsStr::new(&e)).as_ptr(),
                    wide(OsStr::new("时间轴")).as_ptr(),
                    MB_ICONERROR,
                );
            }
            return;
        }
    };
    let (layer, frame) = sheet
        .layers
        .iter()
        .enumerate()
        .find_map(|(i, l)| {
            l.runs
                .iter()
                .find(|r| {
                    r.path.as_ref().is_some_and(|p| {
                        p.to_string_lossy()
                            .eq_ignore_ascii_case(&cel.to_string_lossy())
                    })
                })
                .map(|r| (i, r.start))
        })
        .unwrap_or((0, 0));
    let last = sheet.frames - 1;
    let app = Panel {
        bridge,
        sheet,
        layer,
        frame,
        exposure_frame: frame,
        first: 0,
        last,
        marked: frame,
        selected: BTreeSet::new(),
        playing: false,
        last_tick: Instant::now(),
        onion: false,
        onions: Onions::default(),
        entry: None,
        entry_text: String::new(),
        focus_entry: false,
        flags: 0,
        style: (0, 0),
        plan_dirty: true,
        solo: false,
        scope_revision: None,
        checked_scope: Instant::now(),
        keys_down: [false; 2],
        dirty: true,
        started: false,
        message: String::new(),
        layer_offset: 0.,
        frame_offset: 0.,
        viewport_frames: 0.,
        follow_frame: true,
        drag_cell: None,
    };
    let (w, h) = if args[4] == "1" {
        (370, 670)
    } else {
        (820, 320)
    };
    let _ = cpui::run(Options::new(surface_title()).size(w, h).min_size(1, 1), app);
}
