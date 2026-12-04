use std::{
    collections::{BTreeMap, BTreeSet},
    fs,
    path::{Path, PathBuf},
};
use windows_sys::Win32::Globalization::MultiByteToWideChar;

fn native(bytes: &[u8]) -> String {
    let bytes = bytes.split(|b| *b == 0).next().unwrap_or_default();
    let mut wide = vec![0; bytes.len()];
    let n = unsafe {
        MultiByteToWideChar(
            0,
            0,
            bytes.as_ptr(),
            bytes.len() as i32,
            wide.as_mut_ptr(),
            wide.len() as i32,
        )
    };
    String::from_utf16_lossy(&wide[..n as usize])
}
struct Reader<'a>(&'a [u8]);
impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let (a, b) = self.0.split_at_checked(n)?;
        self.0 = b;
        Some(a)
    }
    fn word(&mut self) -> Option<usize> {
        Some(u16::from_be_bytes(self.take(2)?.try_into().ok()?) as usize)
    }
    fn long(&mut self) -> Option<usize> {
        Some(u32::from_be_bytes(self.take(4)?.try_into().ok()?) as usize)
    }
    fn section(&mut self) -> Option<Reader<'a>> {
        let n = self.long()?;
        Some(Reader(self.take(n)?))
    }
}
#[derive(Clone)]
pub struct Run {
    pub start: usize,
    pub stop: bool,
    pub label: String,
    pub path: Option<PathBuf>,
}
pub struct Layer {
    pub name: String,
    pub column: usize,
    pub runs: Vec<Run>,
    pub visible: bool,
    offset: usize,
    stride: usize,
    catalog_stamp: Option<(std::time::SystemTime, u64)>,
}
impl Layer {
    pub fn index(&self, f: usize) -> Option<usize> {
        self.runs.partition_point(|r| r.start <= f).checked_sub(1)
    }
    pub fn at(&self, f: usize) -> Option<&Run> {
        self.runs.get(self.index(f)?)
    }
    pub fn adjacent(&self, f: usize, d: i32) -> Option<&Run> {
        let mut i = self.index(f).map(|x| x as isize).unwrap_or(-1);
        for _ in 0..d.unsigned_abs() {
            loop {
                i += d.signum() as isize;
                let r = self.runs.get(usize::try_from(i).ok()?)?;
                if !r.label.is_empty() {
                    break;
                }
            }
        }
        self.runs.get(usize::try_from(i).ok()?)
    }
}
pub struct Sheet {
    pub layers: Vec<Layer>,
    pub frames: usize,
    pub fps: usize,
    pub path: PathBuf,
    pub bank: PathBuf,
    bytes: Vec<u8>,
}
fn discovered_label(s: &str) -> Option<String> {
    let end = s.rfind(|c: char| c.is_ascii_digit())? + 1;
    let start = s[..end]
        .trim_end_matches(|c: char| c.is_ascii_digit())
        .len();
    let value = s[start..end].parse::<i32>().ok()?;
    if value <= 0 {
        return None;
    }
    let suffix: String = s[end..]
        .chars()
        .take(2)
        .take_while(|c| c.is_ascii_alphanumeric() || *c == '+' || *c == '-')
        .collect();
    Some(format!(
        "{}{}",
        value.min(6000),
        suffix.to_ascii_uppercase()
    ))
}
pub fn key_animation(dir: &Path) -> bool {
    dir.file_name().and_then(|s| s.to_str()).is_some_and(|s| {
        s.eq_ignore_ascii_case("Key Animation") || matches!(s, "原画" | "原畫" | "原")
    })
}
// CF06 is the per-folder index maintained by the Stylos file browser. The
// position field sorts the palette; the two strings bind a label to a file.
fn catalog_records(data: &[u8]) -> Option<Vec<(String, String)>> {
    let mut file = Reader(data);
    if file.take(4)? != b"CF06" || file.word()? > 0x1ff {
        return None;
    }
    let mut body = file.section()?;
    body.long()?;
    let count = body.long()?;
    body.long()?;
    if count > 100_000 || count > body.0.len() / 12 {
        return None;
    }
    let mut records = Vec::with_capacity(count);
    for _ in 0..count {
        let mut row = body.section()?;
        let size = row.word()?;
        let filename = native(row.take(size)?);
        let size = row.word()?;
        let label = native(row.take(size)?);
        row.long()?;
        records.push((filename, label));
    }
    Some(records)
}

fn track_directory(bank: &Path, name: &str) -> Option<PathBuf> {
    let path = Path::new(name);
    (path.components().count() == 1 && path.file_name().is_some() && !name.contains(':'))
        .then(|| bank.join(path))
}

fn catalog_stamp(dir: &Path) -> Option<(std::time::SystemTime, u64)> {
    let meta = fs::metadata(dir.join("cfinfo.cf6")).ok()?;
    Some((meta.modified().ok()?, meta.len()))
}

fn numeric_alias(label: &str) -> Option<String> {
    let digits = label.bytes().take_while(u8::is_ascii_digit).count();
    let suffix = &label[digits..];
    if digits == 0
        || suffix.len() > 2
        || !suffix
            .bytes()
            .all(|c| c.is_ascii_alphabetic() || c == b'+' || c == b'-')
    {
        return None;
    }
    let value = label[..digits].parse::<u32>().ok()?;
    (1..=6000)
        .contains(&value)
        .then(|| format!("{}{}", value, suffix.to_ascii_uppercase()))
}

#[derive(Default)]
struct Catalog {
    exact: BTreeMap<String, PathBuf>,
    numeric: BTreeMap<String, Option<PathBuf>>,
}
impl Catalog {
    fn insert(&mut self, label: String, path: PathBuf, key: bool) {
        if label.is_empty() {
            return;
        }
        if !key {
            if let Some(alias) = numeric_alias(&label) {
                self.numeric
                    .entry(alias)
                    .and_modify(|p| {
                        if p.as_ref() != Some(&path) {
                            *p = None;
                        }
                    })
                    .or_insert_with(|| Some(path.clone()));
            }
        }
        self.exact.entry(label).or_insert(path);
    }
    fn resolve(&self, label: &str, key: bool) -> Option<PathBuf> {
        if let Some(path) = self.exact.get(label) {
            return Some(path.clone());
        }
        if key {
            return None;
        }
        self.numeric.get(&numeric_alias(label)?)?.clone()
    }
    fn open(dir: &Path, key: bool) -> Self {
        use std::io::{ErrorKind, Read};
        let mut catalog = Self::default();
        let mut names = BTreeSet::new();
        match fs::File::open(dir.join("cfinfo.cf6")) {
            Ok(f) => {
                let mut data = Vec::new();
                let limit = 64 * 1024 * 1024;
                if f.take(limit + 1).read_to_end(&mut data).is_err() || data.len() as u64 > limit {
                    return catalog;
                }
                let Some(records) = catalog_records(&data) else {
                    return catalog;
                };
                for (name, label) in records {
                    // Only accept direct children, including on drive-relative paths.
                    if name.is_empty()
                        || name == "."
                        || name == ".."
                        || name.contains(['/', '\\', ':'])
                    {
                        continue;
                    }
                    names.insert(name.to_lowercase());
                    let path = dir.join(name);
                    if path.is_file() {
                        catalog.insert(label, path, key);
                    }
                }
            }
            Err(e) if e.kind() == ErrorKind::NotFound => {}
            Err(_) => return catalog,
        }
        // Native CelFolder also discovers newly added images. Never derive a
        // second label from a filename already registered in the browser.
        for entry in fs::read_dir(dir).into_iter().flatten().flatten() {
            let path = entry.path();
            if !entry.file_type().is_ok_and(|t| t.is_file())
                || names.contains(&entry.file_name().to_string_lossy().to_lowercase())
            {
                continue;
            }
            let ext = path
                .extension()
                .and_then(|s| s.to_str())
                .unwrap_or("")
                .to_ascii_lowercase();
            if !matches!(
                ext.as_str(),
                "dga" | "cel" | "png" | "jpg" | "jpeg" | "bmp" | "tif" | "tiff" | "tga"
            ) {
                continue;
            }
            if let Some(label) = path
                .file_stem()
                .and_then(|s| s.to_str())
                .and_then(discovered_label)
            {
                catalog.insert(label, path, key);
            }
        }
        catalog
    }
}
impl Sheet {
    pub fn catalog_changed(&self) -> bool {
        self.layers.iter().any(|l| {
            track_directory(&self.bank, &l.name)
                .is_some_and(|d| catalog_stamp(&d) != l.catalog_stamp)
        })
    }
    pub fn open(cel: &Path) -> Result<Self, String> {
        let layer = cel.parent().ok_or("找不到胶片目录")?;
        let bank = layer.parent().ok_or("找不到胶片组目录")?;
        let root = bank.parent().ok_or("找不到工程目录")?;
        let mut sheets = fs::read_dir(root)
            .map_err(|e| e.to_string())?
            .flatten()
            .map(|e| e.path())
            .filter(|p| p.extension().is_some_and(|x| x.eq_ignore_ascii_case("sxf")));
        let path = sheets.next().ok_or("当前胶片所在工程中没有 SXF 律表")?;
        if sheets.next().is_some() {
            return Err("工程内存在多个 SXF，无法确定当前律表".into());
        }
        Self::read_scoped(path, bank, |dir| {
            dir.as_os_str().eq_ignore_ascii_case(layer.as_os_str())
        })
    }
    #[cfg(test)]
    pub fn read(path: PathBuf, bank: &Path) -> Result<Self, String> {
        Self::read_scoped(path, bank, |_| true)
    }
    pub fn scope(&mut self, include: impl FnMut(&Path) -> bool) {
        if let Some((_, _, mut layers)) =
            decode(&self.bytes, &self.bank, key_animation(&self.bank), include)
        {
            for layer in &mut layers {
                if let Some(old) = self.layers.iter().find(|old| old.column == layer.column) {
                    layer.visible = old.visible;
                }
            }
            self.layers = layers;
        }
    }
    fn read_scoped(
        path: PathBuf,
        bank: &Path,
        include: impl FnMut(&Path) -> bool,
    ) -> Result<Self, String> {
        use std::io::Read;
        let mut data = Vec::new();
        fs::File::open(&path)
            .map_err(|e| e.to_string())?
            .take(128 * 1024 * 1024 + 1)
            .read_to_end(&mut data)
            .map_err(|e| e.to_string())?;
        if data.len() > 128 * 1024 * 1024 {
            return Err("律表过大".into());
        }
        let key = key_animation(bank);
        let (frames, fps, layers) = decode(&data, bank, key, include).ok_or("无法解析 SXF 律表")?;
        Ok(Self {
            frames,
            fps,
            layers,
            path,
            bank: bank.to_owned(),
            bytes: data,
        })
    }
}
fn decode(
    bytes: &[u8],
    bank: &Path,
    key: bool,
    mut include: impl FnMut(&Path) -> bool,
) -> Option<(usize, usize, Vec<Layer>)> {
    let mut r = Reader(bytes);
    if r.take(8)? != b"WBSC\x01\x00\x00\x07" {
        return None;
    }
    let mut sections = [None; 7];
    for _ in 0..7 {
        let tag = r.word()?.checked_sub(0xff01)?;
        let slot = sections.get_mut(tag)?;
        if slot.is_some() {
            return None;
        }
        *slot = Some(r.section()?.0);
    }
    let mut g = Reader(sections[0]?);
    g.word()?;
    let frames = g.long()?;
    let count = g.long()?;
    let fps = g.word()?;
    if !(4..=6000).contains(&frames) || !(1..=100).contains(&count) || fps == 0 {
        return None;
    }
    let mut table = Reader(sections[if key { 2 } else { 3 }]?);
    let mut layers = Vec::new();
    for column in 0..count {
        let mut s = table.section()?;
        let n = s.word()?;
        let name = native(s.take(n)?);
        if !include(&bank.join(&name)) {
            continue;
        }
        let visible = s.long()? != 0;
        let stride = s.long()?;
        if stride < 10 {
            return None;
        }
        let offset = s.0.as_ptr() as usize - bytes.as_ptr() as usize;
        let mut runs = Vec::new();
        let dir = track_directory(bank, &name);
        let stamp = dir.as_deref().and_then(catalog_stamp);
        let paths = dir
            .as_deref()
            .map(|d| Catalog::open(d, key))
            .unwrap_or_default();
        for start in 0..frames {
            let c = s.take(stride)?;
            let marker = u16::from_be_bytes([c[0], c[1]]);
            if marker & 9 == 0 {
                continue;
            }
            let label = if marker & 1 != 0 {
                native(&c[2..10])
            } else {
                String::new()
            };
            let path = paths.resolve(&label, key);
            runs.push(Run {
                start,
                label,
                path,
                stop: marker & 8 != 0 && marker & 1 == 0,
            });
        }
        layers.push(Layer {
            column,
            catalog_stamp: stamp,
            name,
            runs,
            visible,
            offset,
            stride,
        });
    }
    layers.reverse();
    Some((frames, fps, layers))
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn browser_numbers_and_filename_collisions() {
        let dir = std::env::temp_dir().join(format!("flipper-cf06-test-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let rows = [
            ("1.jpg", "0.5"),
            ("2.jpg", "1"),
            ("2a.jpg", "4"),
            ("3.jpg", "5"),
            ("5.jpg", "10"),
            ("6.jpg", "11"),
            ("7.jpg", "12"),
        ];
        let mut body = Vec::from(10u32.to_be_bytes());
        body.extend((rows.len() as u32).to_be_bytes());
        body.extend(1u32.to_be_bytes());
        for (i, (name, label)) in rows.iter().enumerate() {
            fs::write(dir.join(name), []).unwrap();
            let mut row = Vec::new();
            for text in [*name, *label] {
                row.extend((text.len() as u16).to_be_bytes());
                row.extend(text.as_bytes());
            }
            row.extend((i as u32).to_be_bytes());
            body.extend((row.len() as u32).to_be_bytes());
            body.extend(row);
        }
        let mut raw = b"CF06".to_vec();
        raw.extend(0x100u16.to_be_bytes());
        raw.extend((body.len() as u32).to_be_bytes());
        raw.extend(body);
        let cf = dir.join("cfinfo.cf6");
        fs::write(&cf, &raw).unwrap();
        for key in [true, false] {
            let catalog = Catalog::open(&dir, key);
            for (name, label) in rows {
                assert_eq!(catalog.resolve(label, key), Some(dir.join(name)));
            }
            for missing in ["6", "7", "0.05"] {
                assert_eq!(catalog.resolve(missing, key), None);
            }
            assert_eq!(
                catalog.resolve("0001", key),
                (!key).then(|| dir.join("2.jpg"))
            );
        }
        fs::write(&cf, &raw[..raw.len() - 1]).unwrap();
        assert!(Catalog::open(&dir, true).resolve("5", true).is_none());
        fs::remove_file(cf).unwrap();
        assert_eq!(
            Catalog::open(&dir, true).resolve("2A", true),
            Some(dir.join("2a.jpg"))
        );
        for (name, _) in rows {
            fs::remove_file(dir.join(name)).unwrap();
        }
        fs::remove_dir(dir).unwrap();
    }
    #[test]
    fn holds_and_stops() {
        let l = Layer {
            name: "B".into(),
            column: 0,
            catalog_stamp: None,
            visible: true,
            offset: 0,
            stride: 10,
            runs: [(2, "4"), (8, ""), (10, "5"), (12, "6")]
                .map(|(start, s)| Run {
                    start,
                    label: s.into(),
                    stop: s.is_empty(),
                    path: None,
                })
                .to_vec(),
        };
        assert_eq!(l.at(6).unwrap().label, "4");
        assert_eq!(l.at(9).unwrap().label, "");
        assert_eq!(l.adjacent(11, -1).unwrap().start, 2);
        assert_eq!(l.adjacent(11, 1).unwrap().label, "6");
    }
}

impl Sheet {
    // Stage a fixed-stride cell edit. Unknown record extensions, camera,
    // sound, the other bank and all unaffected layers remain byte-exact.
    fn edit(&mut self, k: usize, from: Option<usize>, f: usize) -> Result<(), String> {
        let layer = &self.layers[k];
        let stride = layer.stride;
        let mut candidate = self.bytes.clone();
        let cells = &mut candidate[layer.offset..layer.offset + self.frames * stride];
        let marker =
            |data: &[u8], i: usize| u16::from_be_bytes([data[i * stride], data[i * stride + 1]]);
        if let Some(source) = from {
            if source == f {
                return Ok(());
            }
            let begin = layer
                .at(source)
                .filter(|r| !r.label.is_empty())
                .ok_or("请选择曝光张")?
                .start;
            if begin == f {
                return Ok(());
            }
            if marker(cells, f) & 9 != 0 {
                return Err("目标格已有曝光标记".into());
            }
            let lo = begin.min(f);
            let hi = begin.max(f);
            if (lo + 1..hi).any(|i| marker(cells, i) & 9 != 0) {
                return Err("拖动位置不能跨过其他曝光张或停止符".into());
            }
            let src = begin * stride;
            cells.copy_within(src..src + 10, f * stride);
            cells[src..src + 10].fill(0);
        } else {
            let previous = f
                .checked_sub(1)
                .and_then(|v| layer.at(v))
                .and_then(|r| r.label.parse::<u32>().ok())
                .unwrap_or(0);
            let inserted = previous.checked_add(1).ok_or("张号超出范围")?;
            if marker(cells, f) & 9 != 0 {
                let free = (f + 1..self.frames)
                    .find(|i| marker(cells, *i) == 0)
                    .ok_or("后续没有可用帧")?;
                for i in (f..free).rev() {
                    cells.copy_within(i * stride..i * stride + 10, (i + 1) * stride);
                }
            }
            fn set_label(cell: &mut [u8], value: u32) -> Result<(), String> {
                let s = value.to_string();
                if s.len() > 8 {
                    return Err("张号超出律表范围".into());
                }
                cell[2..10].fill(0);
                cell[2..2 + s.len()].copy_from_slice(s.as_bytes());
                Ok(())
            }
            for i in f + 1..self.frames {
                if marker(cells, i) & 1 != 0 {
                    let cell = &mut cells[i * stride..i * stride + 10];
                    let label = native(&cell[2..10]);
                    if let Ok(n) = label.parse::<u32>() {
                        if n >= inserted {
                            set_label(cell, n.checked_add(1).ok_or("张号超出范围")?)?;
                        }
                    }
                }
            }
            let cell = &mut cells[f * stride..f * stride + 10];
            cell[..2].copy_from_slice(&1u16.to_be_bytes());
            set_label(cell, inserted)?;
        }
        let key = key_animation(&self.bank);
        let (_, _, layers) = decode(&candidate, &self.bank, key, |dir| {
            self.layers.iter().any(|l| dir == self.bank.join(&l.name))
        })
        .ok_or("修改后的律表无效")?;
        replace_sheet(&self.path, &self.bytes, &candidate)?;
        self.bytes = candidate;
        self.layers = layers;
        Ok(())
    }
    pub fn apply(&mut self, k: usize, from: Option<usize>, to: usize) -> Result<(), String> {
        self.edit(k, from, to)
    }
}
fn replace_sheet(path: &Path, original: &[u8], updated: &[u8]) -> Result<(), String> {
    use std::{
        fs::OpenOptions,
        io::{Read, Write},
        os::windows::fs::OpenOptionsExt,
    };
    let mut guard = OpenOptions::new()
        .read(true)
        .share_mode(4)
        .open(path)
        .map_err(|_| "律表正在被使用，无法写入")?;
    let mut current = Vec::new();
    (&mut guard)
        .take(original.len() as u64 + 1)
        .read_to_end(&mut current)
        .map_err(|e| e.to_string())?;
    if current != original {
        return Err("律表已在其他窗口修改，请重新打开时间轴".into());
    }
    let tmp = path.with_extension(format!(
        "timeline-{}-{}.tmp",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos()
    ));
    let mut file = OpenOptions::new()
        .create_new(true)
        .write(true)
        .open(&tmp)
        .map_err(|e| e.to_string())?;
    let result = (|| {
        file.write_all(updated)?;
        file.sync_all()?;
        drop(file);
        fs::rename(&tmp, path)
    })();
    if result.is_err() {
        let _ = fs::remove_file(tmp);
    }
    result.map_err(|e| e.to_string())
}
#[cfg(test)]
mod writeback_tests {
    use super::*;

    fn section(dst: &mut Vec<u8>, payload: &[u8]) {
        dst.extend_from_slice(&(payload.len() as u32).to_be_bytes());
        dst.extend_from_slice(payload);
    }

    #[test]
    fn insert_move_and_reject_stale_snapshot() {
        let root = std::env::temp_dir().join(format!("flipper-score-test-{}", std::process::id()));
        fs::create_dir_all(root.join("Inbetween/A")).unwrap();
        let path = root.join("test.sxf");
        let mut raw = b"WBSC\x01\x00\x00\x07".to_vec();
        let general = [0, 0, 0, 0, 0, 8, 0, 0, 0, 2, 0, 24];
        let mut layer = vec![0, 1, b'A', 0, 0, 0, 1, 0, 0, 0, 11];
        for f in 0..8 {
            let mut cell = [0; 11];
            if f == 0 || f == 4 {
                cell[1] = 1;
                cell[2] = if f == 0 { b'1' } else { b'2' };
            }
            cell[10] = f as u8;
            layer.extend(cell);
        }
        let mut table = vec![];
        section(&mut table, &layer);
        let mut other = layer.clone();
        other[2] = b'B';
        section(&mut table, &other);
        for (i, payload) in [
            &general[..],
            b"opaque",
            &table,
            &table,
            b"voice",
            b"sound",
            b"camera",
        ]
        .into_iter()
        .enumerate()
        {
            raw.extend_from_slice(&(0xff01 + i as u16).to_be_bytes());
            section(&mut raw, payload);
        }
        fs::write(&path, &raw).unwrap();
        let bank = root.join("Inbetween");
        let mut sheet = Sheet::read(path.clone(), &bank).unwrap();
        let mut stale = Sheet::read(path.clone(), &bank).unwrap();
        assert_eq!(sheet.layers[0].name, "B");
        sheet.scope(|dir| dir.ends_with("A"));
        assert_eq!(sheet.layers.len(), 1);
        assert_eq!(sheet.layers[0].column, 0);
        sheet.apply(0, None, 2).unwrap();
        assert_eq!(sheet.layers.len(), 1);
        assert_eq!(sheet.layers[0].at(2).unwrap().label, "2");
        assert_eq!(sheet.layers[0].at(4).unwrap().label, "3");
        sheet.apply(0, Some(2), 3).unwrap();
        assert_eq!(sheet.layers[0].at(2).unwrap().label, "1");
        assert_eq!(sheet.layers[0].at(3).unwrap().label, "2");
        assert!(stale.apply(0, None, 5).is_err());
        let end = fs::read(&path).unwrap();
        let offset = sheet.layers[0].offset;
        assert_eq!(&raw[..offset], &end[..offset]);
        assert_eq!(&raw[offset + 88..], &end[offset + 88..]);
        for i in 0..8 {
            assert_eq!(end[offset + i * 11 + 10], i as u8);
        }
        fs::remove_file(path).unwrap();
        fs::remove_dir(bank.join("A")).unwrap();
        fs::remove_dir(bank).unwrap();
        fs::remove_dir(root).unwrap();
    }
}
