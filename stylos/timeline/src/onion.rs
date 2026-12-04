use super::centered;
use cpui::{Color, Key, Rect, Ui};
use std::collections::BTreeSet;

#[derive(Clone, Copy, PartialEq)]
pub enum Slot {
    More(usize),
    Offset(i32),
}
impl Slot {
    pub fn width(self) -> f32 {
        match self {
            Self::More(_) => 22.,
            Self::Offset(n) => (n.unsigned_abs().to_string().len() as f32 * 8. + 6.).max(22.),
        }
    }
}
pub struct Onions {
    fixed: [bool; 10],
    extra: [BTreeSet<i32>; 2],
    pub limit: usize,
}
impl Default for Onions {
    fn default() -> Self {
        Self {
            fixed: [
                true, true, true, false, false, true, true, true, false, false,
            ],
            extra: Default::default(),
            limit: 3,
        }
    }
}
impl Onions {
    pub fn set_limit(&mut self, n: usize) -> bool {
        let n = n.clamp(3, 5);
        if self.limit == n {
            return false;
        }
        self.limit = n;
        for side in &mut self.extra {
            while side.len() > n {
                side.pop_last();
            }
        }
        true
    }
    fn fixed_index(n: i32) -> usize {
        n.unsigned_abs() as usize - 1 + if n > 0 { 5 } else { 0 }
    }
    fn enabled(&self, n: i32) -> bool {
        if n == 0 {
            false
        } else if n.unsigned_abs() <= 5 {
            self.fixed[Self::fixed_index(n)]
        } else {
            self.extra[usize::from(n > 0)].contains(&n.abs())
        }
    }
    pub fn add(&mut self, side: usize, n: i32) -> bool {
        if n <= 0 {
            return false;
        }
        let offset = if side == 0 { -n } else { n };
        if n <= 5 {
            self.fixed[Self::fixed_index(offset)] = true;
            return true;
        }
        if self.extra[side].len() >= self.limit {
            return self.extra[side].contains(&n);
        }
        self.extra[side].insert(n);
        true
    }
    pub fn toggle(&mut self, n: i32) {
        if n == 0 {
            return;
        }
        if n.unsigned_abs() <= 5 {
            let i = Self::fixed_index(n);
            self.fixed[i] = !self.fixed[i]
        } else {
            self.extra[usize::from(n > 0)].remove(&n.abs());
        }
    }
    pub fn lanes(&self) -> [Vec<Slot>; 2] {
        let mut before = vec![Slot::More(0)];
        before.extend(self.extra[0].iter().rev().map(|n| Slot::Offset(-n)));
        before.extend((-5..=0).map(Slot::Offset));
        let mut after: Vec<_> = (1..=5).map(Slot::Offset).collect();
        after.extend(self.extra[1].iter().copied().map(Slot::Offset));
        after.push(Slot::More(1));
        [before, after]
    }
    pub fn selected(&self) -> impl Iterator<Item = i32> + '_ {
        (0..2).flat_map(move |side| {
            (1..=5)
                .filter(move |n| self.fixed[side * 5 + (*n as usize) - 1])
                .chain(self.extra[side].iter().copied())
                .map(move |n| if side == 0 { -n } else { n })
        })
    }
    pub fn lane(
        &self,
        ui: &mut Ui,
        slots: &[Slot],
        vertical: bool,
        available: f32,
        gap: f32,
        after_rgb: u32,
    ) -> Option<Slot> {
        let overflow = Self::length(slots, vertical, gap) > available;
        let container = match (vertical, overflow) {
            (true, true) => ui.scroll().h(available).w(Self::lane_width(slots) + 6.),
            (false, true) => ui.scroll().flex_row().w(available).h(30.),
            (true, false) => ui.column(),
            (false, false) => ui.row(),
        };
        let mut clicked = None;
        container.gap(gap).children(|ui| {
            for &slot in slots {
                let (label, aria, color, selectable, selected) = match slot {
                    Slot::More(side) => (
                        "…".to_owned(),
                        format!("添加{}张洋葱皮", if side == 0 { "前" } else { "后" }),
                        0xf5f5f5,
                        true,
                        false,
                    ),
                    Slot::Offset(0) => ("0".into(), "当前张".into(), 0xffffff, false, false),
                    Slot::Offset(n) => {
                        let selected = self.enabled(n);
                        (
                            n.unsigned_abs().to_string(),
                            format!("洋葱皮 {n:+}"),
                            if !selected {
                                0xf5f5f5
                            } else if n < 0 {
                                0x49895a
                            } else {
                                after_rgb
                            },
                            true,
                            selected,
                        )
                    }
                };
                let width = slot.width();
                let canvas = ui.canvas(width, 22).aria_label(aria);
                let canvas = if selectable {
                    canvas
                        .keys(&[Key::Space, Key::Enter])
                        .aria_role(cpui::accesskit::Role::Button)
                } else {
                    canvas
                };
                let r = canvas.paint(|p| {
                    let b = Rect::new(0., 0., width, 22.);
                    p.rounded(b, 3., Color::hex(color));
                    if p.response().focus_ring() > 0.0 && selectable {
                        let ring = Color::hex(0x1e61cc);
                        p.rect(Rect::new(1., 1., width - 2., 1.), ring);
                        p.rect(Rect::new(1., 20., width - 2., 1.), ring);
                    }

                    centered(
                        p,
                        b,
                        &label,
                        Color::hex(if selected { 0xffffff } else { 0x1a1a1a }),
                    );
                });
                if selectable
                    && (r.clicked()
                        || ui.key_pressed_on(&r, Key::Space)
                        || ui.key_pressed_on(&r, Key::Enter))
                {
                    clicked = Some(slot)
                }
            }
        });
        clicked
    }
    pub fn length(slots: &[Slot], vertical: bool, gap: f32) -> f32 {
        slots
            .iter()
            .map(|s| if vertical { 22. } else { s.width() })
            .sum::<f32>()
            + gap * slots.len().saturating_sub(1) as f32
    }
    pub fn lane_width(slots: &[Slot]) -> f32 {
        slots.iter().map(|s| s.width()).fold(22., f32::max)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn independent_limits_and_directional_order() {
        let mut o = Onions::default();
        for n in [20, 7, 10] {
            assert!(o.add(0, n));
        }
        assert!(!o.add(0, 15));
        assert!(o.add(0, 20)); // Re-entering an existing distance consumes no slot.
        assert!(o.add(1, 20));
        let lanes = o.lanes();
        assert!(lanes[0].starts_with(&[
            Slot::More(0),
            Slot::Offset(-20),
            Slot::Offset(-10),
            Slot::Offset(-7),
            Slot::Offset(-5)
        ]));
        assert!(lanes[1].ends_with(&[Slot::Offset(5), Slot::Offset(20), Slot::More(1)]));
        o.toggle(-10);
        assert!(!o.lanes()[0].contains(&Slot::Offset(-10)));
        o.toggle(1);
        assert!(o.lanes()[1].contains(&Slot::Offset(1)));
        assert!(!o.selected().any(|n| n == 1));
        assert!(o.selected().any(|n| n == 20));
        o.set_limit(5);
        for n in [8, 9, 11] {
            assert!(o.add(0, n));
        }
        assert!(!o.add(0, 100));
        assert!(!o.add(1, 0));
        assert!(o.set_limit(3));
        assert_eq!(o.extra[0].len(), 3);
        assert!(o.enabled(20));
    }
}
