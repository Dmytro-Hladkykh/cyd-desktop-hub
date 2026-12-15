#![cfg_attr(not(windows), allow(dead_code))]

use std::collections::{HashMap, HashSet};
use std::time::{SystemTime, UNIX_EPOCH};
#[cfg(windows)]
use std::time::{Duration, Instant};

const HWINFO_SIG: u32 = 0x5369_5748; // 'HWiS'
const HWINFO_HDR_SIZE: usize = 44;
const HWINFO_SENSOR_MIN_SIZE: usize = 264;
const HWINFO_READING_MIN_SIZE: usize = 292;
const HWINFO_NAME_START: usize = 8;
const HWINFO_NAME_END: usize = 136;
const HWINFO_LABEL_START: usize = 12;
const HWINFO_LABEL_END: usize = 140;
const HWINFO_VALUE_OFFSET: usize = 284;
const HWINFO_TYPE_TEMP: u32 = 1;
const HWINFO_TYPE_USAGE: u32 = 7;
const HWINFO_TEMP_MIN_C: f64 = 5.0;
const HWINFO_TEMP_MAX_C: f64 = 125.0;
const HWINFO_STALE_SEC: i64 = 30;
#[cfg(windows)]
const HWINFO_MAX_MAP_BYTES: usize = 4 * 1024 * 1024;
#[cfg(windows)]
const HWINFO_RETRY_SEC: u64 = 15;

const HWINFO_CPU_KEYWORDS: &[&str] = &[
    "cpu", "ryzen", "core i", "core ultra", "xeon", "epyc", "threadripper", "pentium", "celeron", "athlon",
];
const HWINFO_GPU_KEYWORDS: &[&str] = &["gpu", "nvidia", "geforce", "radeon", "rtx", "gtx", "intel arc"];
const HWINFO_CPU_TEMP_NAMES: &[&str] = &[
    "cpu (tctl/tdie)", "cpu tctl/tdie", "tctl/tdie", "cpu package",
    "core temperatures", "core average", "core max", "cpu die", "cpu",
];
const HWINFO_GPU_TEMP_NAMES: &[&str] = &["gpu temperature", "gpu core", "gpu thermal diode", "gpu hot spot"];
const HWINFO_GPU_LOAD_NAMES: &[&str] = &["gpu core load", "gpu d3d usage", "gpu utilization"];

const KELVIN_OFFSET: f64 = 273.15;

#[derive(Debug, Default, Clone)]
pub struct SensorReading {
    pub cpu_t: Option<f64>,
    pub gpu_t: Option<f64>,
    pub gpu: Option<f64>,
}

fn read_u32(b: &[u8], off: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(off..off + 4)?.try_into().ok()?))
}

fn read_i64(b: &[u8], off: usize) -> Option<i64> {
    Some(i64::from_le_bytes(b.get(off..off + 8)?.try_into().ok()?))
}

fn read_f64(b: &[u8], off: usize) -> Option<f64> {
    Some(f64::from_le_bytes(b.get(off..off + 8)?.try_into().ok()?))
}

fn cstr_lower(raw: &[u8]) -> String {
    let end = raw.iter().position(|&b| b == 0).unwrap_or(raw.len());
    raw[..end]
        .iter()
        .map(|&b| (b as char).to_ascii_lowercase())
        .collect::<String>()
        .trim()
        .to_string()
}

/// Pure-Rust parser for HWiNFO64 Shared Memory v2 (`Global\HWiNFO_SENS_SMF2`).
pub fn parse_hwinfo_sm2(blob: &[u8], now_unix: Option<i64>) -> SensorReading {
    let mut out = SensorReading::default();
    if blob.len() < HWINFO_HDR_SIZE {
        return out;
    }
    let sig = read_u32(blob, 0).unwrap_or(0);
    let poll_time = read_i64(blob, 12).unwrap_or(0);
    let s_off = read_u32(blob, 20).unwrap_or(0) as usize;
    let s_sz = read_u32(blob, 24).unwrap_or(0) as usize;
    let s_num = read_u32(blob, 28).unwrap_or(0) as usize;
    let r_off = read_u32(blob, 32).unwrap_or(0) as usize;
    let r_sz = read_u32(blob, 36).unwrap_or(0) as usize;
    let r_num = read_u32(blob, 40).unwrap_or(0) as usize;

    if sig != HWINFO_SIG || s_sz < HWINFO_SENSOR_MIN_SIZE || r_sz < HWINFO_READING_MIN_SIZE {
        return out;
    }
    let now = now_unix.unwrap_or_else(|| {
        SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0)
    });
    if poll_time != 0 && (now - poll_time).abs() > HWINFO_STALE_SEC {
        return out;
    }

    #[derive(Clone, Copy, PartialEq, Eq)]
    enum Kind { Cpu, Gpu }

    let mut sensors: HashMap<u32, Kind> = HashMap::new();
    for i in 0..s_num {
        let Some(off) = i.checked_mul(s_sz).and_then(|x| s_off.checked_add(x)) else { break };
        if off + HWINFO_SENSOR_MIN_SIZE > blob.len() {
            break;
        }
        let name = cstr_lower(&blob[off + HWINFO_NAME_START..off + HWINFO_NAME_END]);
        let has_cpu = HWINFO_CPU_KEYWORDS.iter().any(|k| name.contains(k));
        let has_gpu = HWINFO_GPU_KEYWORDS.iter().any(|k| name.contains(k));
        if name.contains("gpu") {
            sensors.insert(i as u32, Kind::Gpu);
        } else if has_cpu {
            sensors.insert(i as u32, Kind::Cpu);
        } else if has_gpu {
            sensors.insert(i as u32, Kind::Gpu);
        }
    }

    let mut cpu_prio = usize::MAX;
    let mut gpu_prio = usize::MAX;
    for i in 0..r_num {
        let Some(off) = i.checked_mul(r_sz).and_then(|x| r_off.checked_add(x)) else { break };
        if off + HWINFO_READING_MIN_SIZE > blob.len() {
            break;
        }
        let rtype = read_u32(blob, off).unwrap_or(0);
        let sidx = read_u32(blob, off + 4).unwrap_or(u32::MAX);
        let Some(&kind) = sensors.get(&sidx) else { continue };
        let label = cstr_lower(&blob[off + HWINFO_LABEL_START..off + HWINFO_LABEL_END]);
        let val = read_f64(blob, off + HWINFO_VALUE_OFFSET).unwrap_or(f64::NAN);
        if !val.is_finite() {
            continue;
        }
        if rtype == HWINFO_TYPE_TEMP && val > HWINFO_TEMP_MIN_C && val < HWINFO_TEMP_MAX_C {
            match kind {
                Kind::Cpu => {
                    for (p, pat) in HWINFO_CPU_TEMP_NAMES.iter().enumerate() {
                        if label.starts_with(pat) && p < cpu_prio {
                            out.cpu_t = Some(val);
                            cpu_prio = p;
                            break;
                        }
                    }
                }
                Kind::Gpu => {
                    for (p, pat) in HWINFO_GPU_TEMP_NAMES.iter().enumerate() {
                        if label.starts_with(pat) && p < gpu_prio {
                            out.gpu_t = Some(val);
                            gpu_prio = p;
                            break;
                        }
                    }
                }
            }
        } else if rtype == HWINFO_TYPE_USAGE && kind == Kind::Gpu && (0.0..=100.0).contains(&val) {
            if out.gpu.is_none() && HWINFO_GPU_LOAD_NAMES.iter().any(|p| label.starts_with(p)) {
                out.gpu = Some(val);
            }
        }
    }
    out
}

/// Group PDH `\GPU Engine(*)\Utilization Percentage` instance names by adapter LUID, taking max across engine types.
pub fn gpu_load_by_adapter<'a>(samples: impl IntoIterator<Item = (&'a str, f64)>) -> HashMap<String, f64> {
    let mut per: HashMap<String, HashMap<String, f64>> = HashMap::new();
    for (name, value) in samples {
        let lower = name.to_ascii_lowercase();
        let Some(luid_pos) = lower.find("luid_0x") else { continue };
        let after_luid = &lower[luid_pos + 5..];
        let mut parts = after_luid.split('_');
        let (Some(hi), Some(lo)) = (parts.next(), parts.next()) else { continue };
        if !hi.starts_with("0x") || !lo.starts_with("0x") {
            continue;
        }
        let Some(eng_pos) = lower.find("engtype_") else { continue };
        let eng = lower[eng_pos + 8..].trim();
        if eng.is_empty() {
            continue;
        }
        let luid = format!("{hi}_{lo}");
        *per.entry(luid).or_default().entry(eng.to_string()).or_insert(0.0) += value.max(0.0);
    }
    per.into_iter()
        .filter_map(|(luid, engs)| {
            engs.into_values()
                .reduce(f64::max)
                .map(|m| (luid, m.min(100.0)))
        })
        .collect()
}

pub fn kelvin_to_c(value: f64, high_precision: bool) -> f64 {
    (if high_precision { value / 10.0 } else { value }) - KELVIN_OFFSET
}

/// Filters Windows ACPI ThermalZone readings to reject static dummy/placeholder sensors (e.g. 301K/303K).
pub struct ThermalZoneFilter {
    pub high_precision: bool,
    seen: HashMap<String, HashSet<i32>>,
}

impl ThermalZoneFilter {
    const MIN_C: f64 = 20.0;
    const MAX_C: f64 = 110.0;
    // Common hardcoded ACPI dummy values reported by desktop motherboards (301K, 303K, etc.)
    const PLACEHOLDERS: &'static [f64] = &[27.85, 27.8, 29.85, 30.0, 0.0];

    pub fn new(high_precision: bool) -> Self {
        Self { high_precision, seen: HashMap::new() }
    }

    pub fn feed<'a>(&mut self, raw: impl IntoIterator<Item = (&'a str, f64)>) -> Option<f64> {
        let mut best: Option<f64> = None;
        for (zone, val) in raw {
            let c = kelvin_to_c(val, self.high_precision);
            if !(c > Self::MIN_C && c < Self::MAX_C) {
                continue;
            }
            let hist = self.seen.entry(zone.to_string()).or_default();
            if hist.len() < 8 {
                hist.insert((c * 10.0).round() as i32);
            }
            let is_placeholder = Self::PLACEHOLDERS.iter().any(|&p| (c - p).abs() < 0.06);
            let live = hist.len() >= 3 || (hist.len() >= 2 && !is_placeholder);
            if live && best.map_or(true, |b| c > b) {
                best = Some(c);
            }
        }
        best
    }
}

pub struct HWiNFOSharedMem {
    #[cfg(windows)]
    next_try: Option<Instant>,
}

impl HWiNFOSharedMem {
    pub fn new() -> Self {
        Self {
            #[cfg(windows)]
            next_try: None,
        }
    }

    pub fn read(&mut self) -> SensorReading {
        #[cfg(windows)]
        {
            let now = Instant::now();
            if self.next_try.map_or(false, |t| now < t) {
                return SensorReading::default();
            }
            let wall = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).ok();
            for name in ["Global\\HWiNFO_SENS_SMF2", "Local\\HWiNFO_SENS_SMF2"] {
                if let Some(blob) = read_hwinfo_mapping(name) {
                    let parsed = parse_hwinfo_sm2(&blob, wall);
                    if parsed.cpu_t.is_some() || parsed.gpu_t.is_some() || parsed.gpu.is_some() {
                        return parsed;
                    }
                }
            }
            self.next_try = Some(now + Duration::from_secs(HWINFO_RETRY_SEC));
        }
        SensorReading::default()
    }
}

#[cfg(windows)]
fn read_hwinfo_mapping(name: &str) -> Option<Vec<u8>> {
    use std::os::windows::ffi::OsStrExt;
    use windows::core::PCWSTR;
    use windows::Win32::Foundation::CloseHandle;
    use windows::Win32::System::Memory::{MapViewOfFile, OpenFileMappingW, UnmapViewOfFile, FILE_MAP_READ};

    let wname: Vec<u16> = std::ffi::OsStr::new(name).encode_wide().chain(std::iter::once(0)).collect();
    let h = unsafe { OpenFileMappingW(FILE_MAP_READ.0, false, PCWSTR(wname.as_ptr())) }.ok()?;

    let result = (|| -> Option<Vec<u8>> {
        let view = unsafe { MapViewOfFile(h, FILE_MAP_READ, 0, 0, HWINFO_HDR_SIZE) };
        if view.Value.is_null() {
            return None;
        }
        let hdr = unsafe { std::slice::from_raw_parts(view.Value as *const u8, HWINFO_HDR_SIZE) }.to_vec();
        unsafe { let _ = UnmapViewOfFile(view); }

        if read_u32(&hdr, 0)? != HWINFO_SIG {
            return None;
        }
        let s_off = read_u32(&hdr, 20)? as usize;
        let s_sz = read_u32(&hdr, 24)? as usize;
        let s_num = read_u32(&hdr, 28)? as usize;
        let r_off = read_u32(&hdr, 32)? as usize;
        let r_sz = read_u32(&hdr, 36)? as usize;
        let r_num = read_u32(&hdr, 40)? as usize;

        let s_end = s_off.checked_add(s_sz.checked_mul(s_num)?)?;
        let r_end = r_off.checked_add(r_sz.checked_mul(r_num)?)?;
        let total = HWINFO_HDR_SIZE.max(s_end).max(r_end);
        if total > HWINFO_MAX_MAP_BYTES {
            return None;
        }

        let view2 = unsafe { MapViewOfFile(h, FILE_MAP_READ, 0, 0, total) };
        if view2.Value.is_null() {
            return None;
        }
        let blob = unsafe { std::slice::from_raw_parts(view2.Value as *const u8, total) }.to_vec();
        unsafe { let _ = UnmapViewOfFile(view2); }
        Some(blob)
    })();

    unsafe { let _ = CloseHandle(h); }
    result
}

// ---- Native Windows D3DKMT GPU Temp + PDH counters ----

#[cfg(windows)]
mod win_native {
    use super::*;
    use std::ffi::c_void;
    use std::os::windows::ffi::OsStrExt;
    use windows::core::{PCSTR, PCWSTR};
    use windows::Win32::Foundation::HMODULE;
    use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryW};
    use windows::Win32::System::Performance::{
        PdhAddEnglishCounterW, PdhCloseQuery, PdhCollectQueryData, PdhGetFormattedCounterArrayW, PdhOpenQueryW,
        PDH_FMT, PDH_FMT_COUNTERVALUE_ITEM_W, PDH_FMT_DOUBLE, PDH_MORE_DATA,
    };

    const PDH_FMT_NOCAP100_BIT: u32 = 0x0000_8000;

    const KMTQAITYPE_ADAPTERPERFDATA: i32 = 62;
    const D3DKMT_TEMP_MIN_DECIC: u32 = 50;
    const D3DKMT_TEMP_MAX_DECIC: u32 = 1300;
    const D3DKMT_REENUM_SEC: u64 = 60;

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct Luid { low: u32, high: i32 }

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    struct AdapterInfo {
        h_adapter: u32,
        luid: Luid,
        num_sources: u32,
        precise_regions: i32,
    }

    #[repr(C)]
    #[derive(Default)]
    struct EnumAdapters2 {
        num_adapters: u32,
        adapters: *mut AdapterInfo,
    }

    #[repr(C)]
    struct QueryAdapterInfo {
        h_adapter: u32,
        ty: i32,
        data: *mut c_void,
        size: u32,
    }

    #[repr(C)]
    #[derive(Default)]
    struct AdapterPerfData {
        phys_idx: u32,
        mem_freq: u64,
        max_mem_freq: u64,
        max_mem_freq_oc: u64,
        mem_bw: u64,
        pcie_bw: u64,
        fan_rpm: u32,
        power: u32,
        temperature: u32,
        power_override: u8,
    }

    #[repr(C)]
    struct CloseAdapter { h_adapter: u32 }

    type FnEnum = unsafe extern "system" fn(*mut EnumAdapters2) -> i32;
    type FnQuery = unsafe extern "system" fn(*mut QueryAdapterInfo) -> i32;
    type FnClose = unsafe extern "system" fn(*const CloseAdapter) -> i32;

    pub struct D3dGpuTemp {
        _lib: Option<HMODULE>,
        f_enum: Option<FnEnum>,
        f_query: Option<FnQuery>,
        f_close: Option<FnClose>,
        adapters: Vec<(u32, String)>,
        next_enum: Option<Instant>,
    }

    unsafe impl Send for D3dGpuTemp {}

    impl D3dGpuTemp {
        pub fn new() -> Self {
            let w: Vec<u16> = "gdi32.dll\0".encode_utf16().collect();
            let lib = unsafe { LoadLibraryW(PCWSTR(w.as_ptr())) }.ok();
            let (f_enum, f_query, f_close) = if let Some(m) = lib {
                unsafe {
                    let e = GetProcAddress(m, PCSTR(b"D3DKMTEnumAdapters2\0".as_ptr()));
                    let q = GetProcAddress(m, PCSTR(b"D3DKMTQueryAdapterInfo\0".as_ptr()));
                    let c = GetProcAddress(m, PCSTR(b"D3DKMTCloseAdapter\0".as_ptr()));
                    (
                        e.map(|p| std::mem::transmute::<_, FnEnum>(p)),
                        q.map(|p| std::mem::transmute::<_, FnQuery>(p)),
                        c.map(|p| std::mem::transmute::<_, FnClose>(p)),
                    )
                }
            } else {
                (None, None, None)
            };
            Self {
                _lib: lib,
                f_enum,
                f_query,
                f_close,
                adapters: Vec::new(),
                next_enum: None,
            }
        }

        fn close_adapters(&mut self) {
            if let Some(fc) = self.f_close {
                for (h, _) in self.adapters.drain(..) {
                    unsafe { fc(&CloseAdapter { h_adapter: h }); }
                }
            } else {
                self.adapters.clear();
            }
        }

        fn enum_adapters(&mut self) {
            self.close_adapters();
            let Some(fe) = self.f_enum else { return };
            let mut e = EnumAdapters2::default();
            if unsafe { fe(&mut e) } != 0 || e.num_adapters == 0 {
                return;
            }
            let mut arr = vec![AdapterInfo::default(); e.num_adapters as usize];
            e.adapters = arr.as_mut_ptr();
            if unsafe { fe(&mut e) } != 0 {
                return;
            }
            arr.truncate(e.num_adapters as usize);
            self.adapters = arr
                .into_iter()
                .map(|a| {
                    let key = format!("0x{:08x}_0x{:08x}", a.luid.high as u32, a.luid.low);
                    (a.h_adapter, key)
                })
                .collect();
        }

        pub fn read(&mut self) -> HashMap<String, f64> {
            let Some(fq) = self.f_query else { return HashMap::new() };
            let now = Instant::now();
            if self.adapters.is_empty() && self.next_enum.map_or(true, |t| now >= t) {
                self.next_enum = Some(now + Duration::from_secs(D3DKMT_REENUM_SEC));
                self.enum_adapters();
            }
            let mut temps = HashMap::new();
            let mut ok_any = false;
            for (h, luid) in &self.adapters {
                let mut perf = AdapterPerfData::default();
                let mut q = QueryAdapterInfo {
                    h_adapter: *h,
                    ty: KMTQAITYPE_ADAPTERPERFDATA,
                    data: &mut perf as *mut _ as *mut c_void,
                    size: std::mem::size_of::<AdapterPerfData>() as u32,
                };
                if unsafe { fq(&mut q) } == 0 {
                    ok_any = true;
                    if perf.temperature > D3DKMT_TEMP_MIN_DECIC && perf.temperature < D3DKMT_TEMP_MAX_DECIC {
                        temps.insert(luid.clone(), perf.temperature as f64 / 10.0);
                    }
                }
            }
            if !self.adapters.is_empty() && !ok_any && self.next_enum.map_or(true, |t| now >= t) {
                self.next_enum = Some(now + Duration::from_secs(D3DKMT_REENUM_SEC));
                self.enum_adapters();
            }
            temps
        }

        pub fn adapter_count(&self) -> usize {
            self.adapters.len()
        }
    }

    impl Drop for D3dGpuTemp {
        fn drop(&mut self) {
            self.close_adapters();
            if let Some(lib) = self._lib.take() {
                let _ = unsafe { windows::Win32::Foundation::FreeLibrary(lib) };
            }
        }
    }

    pub struct PdhCounter {
        query: isize,
        counter: isize,
        flags: PDH_FMT,
        ok: bool,
    }

    unsafe impl Send for PdhCounter {}

    impl PdhCounter {
        pub fn new(path: &str, nocap100: bool) -> Self {
            let flags = PDH_FMT(PDH_FMT_DOUBLE.0 | if nocap100 { PDH_FMT_NOCAP100_BIT } else { 0 });
            let mut query: isize = 0;
            let mut counter: isize = 0;
            let wpath: Vec<u16> = std::ffi::OsStr::new(path).encode_wide().chain(std::iter::once(0)).collect();
            let ok = unsafe {
                if PdhOpenQueryW(PCWSTR::null(), 0, &mut query) != 0 {
                    false
                } else if PdhAddEnglishCounterW(query, PCWSTR(wpath.as_ptr()), 0, &mut counter) != 0 {
                    PdhCloseQuery(query);
                    false
                } else {
                    PdhCollectQueryData(query);
                    true
                }
            };
            Self { query, counter, flags, ok }
        }

        pub fn is_ok(&self) -> bool {
            self.ok
        }

        pub fn read(&self) -> Vec<(String, f64)> {
            if !self.ok {
                return Vec::new();
            }
            unsafe {
                if PdhCollectQueryData(self.query) != 0 {
                    return Vec::new();
                }
                let mut size = 0u32;
                let mut count = 0u32;
                let rc = PdhGetFormattedCounterArrayW(self.counter, self.flags, &mut size, &mut count, None);
                if rc != PDH_MORE_DATA || size == 0 {
                    return Vec::new();
                }
                // Allocate u64-aligned storage so casting to PDH_FMT_COUNTERVALUE_ITEM_W (align 8) is never UB
                let mut buf = vec![0u64; (size as usize).div_ceil(8)];
                let ptr = buf.as_mut_ptr() as *mut PDH_FMT_COUNTERVALUE_ITEM_W;
                if PdhGetFormattedCounterArrayW(self.counter, self.flags, &mut size, &mut count, Some(ptr)) != 0 {
                    return Vec::new();
                }
                let items = std::slice::from_raw_parts(ptr, count as usize);
                let mut out = Vec::with_capacity(count as usize);
                for it in items {
                    if (it.FmtValue.CStatus == 0 || it.FmtValue.CStatus == 1) && !it.szName.is_null() {
                        if let Ok(name) = it.szName.to_string() {
                            out.push((name, it.FmtValue.Anonymous.doubleValue));
                        }
                    }
                }
                out
            }
        }
    }

    impl Drop for PdhCounter {
        fn drop(&mut self) {
            if self.ok {
                unsafe { PdhCloseQuery(self.query); }
                self.ok = false;
            }
        }
    }

    pub struct NativeSensors {
        gpu_temp: D3dGpuTemp,
        gpu_load: PdhCounter,
        cpu_zone: Option<(PdhCounter, ThermalZoneFilter)>,
    }

    impl NativeSensors {
        pub fn new() -> Self {
            let gpu_temp = D3dGpuTemp::new();
            let gpu_load = PdhCounter::new("\\GPU Engine(*)\\Utilization Percentage", false);
            let mut cpu_zone = None;
            for (idx, path) in [
                "\\Thermal Zone Information(*)\\High Precision Temperature",
                "\\Thermal Zone Information(*)\\Temperature",
            ]
            .iter()
            .enumerate()
            {
                let c = PdhCounter::new(path, true);
                if c.is_ok() {
                    cpu_zone = Some((c, ThermalZoneFilter::new(idx == 0)));
                    break;
                }
            }
            Self { gpu_temp, gpu_load, cpu_zone }
        }

        pub fn read(&mut self, read_gpu: bool, read_cpu: bool) -> SensorReading {
            let mut res = SensorReading::default();
            if read_gpu {
                let temps = self.gpu_temp.read();
                let raw_load = self.gpu_load.read();
                let loads = gpu_load_by_adapter(raw_load.iter().map(|(k, v)| (k.as_str(), *v)));
                if !temps.is_empty() {
                    if let Some((luid, &temp)) = temps.iter().max_by(|(k1, v1), (k2, v2)| {
                        (loads.contains_key(*k1), v1.to_bits()).cmp(&(loads.contains_key(*k2), v2.to_bits()))
                    }) {
                        res.gpu_t = Some(temp);
                        if let Some(&l) = loads.get(luid) {
                            res.gpu = Some(l);
                        }
                    }
                }
                if res.gpu.is_none() {
                    res.gpu = loads.into_values().reduce(f64::max);
                }
            }
            if read_cpu {
                if let Some((ref c, ref mut filt)) = self.cpu_zone {
                    let raw = c.read();
                    res.cpu_t = filt.feed(raw.iter().map(|(k, v)| (k.as_str(), *v)));
                }
            }
            res
        }

        pub fn summary(&self) -> String {
            format!(
                "d3d_adapters={} gpu_pdh={} thermal_pdh={}",
                self.gpu_temp.adapter_count(),
                self.gpu_load.is_ok(),
                self.cpu_zone.is_some()
            )
        }
    }
}

pub struct WindowsSensors {
    #[cfg(windows)]
    inner: win_native::NativeSensors,
}

impl WindowsSensors {
    pub fn new() -> Self {
        Self {
            #[cfg(windows)]
            inner: win_native::NativeSensors::new(),
        }
    }

    pub fn read(&mut self, read_gpu: bool, read_cpu: bool) -> SensorReading {
        #[cfg(windows)]
        {
            return self.inner.read(read_gpu, read_cpu);
        }
        #[cfg(not(windows))]
        {
            let _ = (read_gpu, read_cpu);
            SensorReading::default()
        }
    }

    pub fn summary(&self) -> String {
        #[cfg(windows)]
        {
            return self.inner.summary();
        }
        #[cfg(not(windows))]
        {
            "non-windows".to_string()
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_gpu_load_by_adapter() {
        let samples = [
            ("pid_100_luid_0x00000000_0x00012345_phys_0_eng_0_engtype_3D", 40.5),
            ("pid_200_luid_0x00000000_0x00012345_phys_0_eng_0_engtype_3D", 22.0),
            ("pid_300_luid_0x00000000_0x00012345_phys_0_eng_1_engtype_Copy", 12.0),
            ("pid_400_luid_0x00000000_0x00099999_phys_0_eng_0_engtype_3D", 140.0),
        ];
        let map = gpu_load_by_adapter(samples);
        assert!((map["0x00000000_0x00012345"] - 62.5).abs() < 1e-6);
        assert!((map["0x00000000_0x00099999"] - 100.0).abs() < 1e-6);
    }

    #[test]
    fn test_thermal_zone_placeholder_filter() {
        let mut f = ThermalZoneFilter::new(true);
        // Constant 301K (27.85C) placeholder must never be emitted
        assert_eq!(f.feed([("TZ0", 3010.0)]), None);
        assert_eq!(f.feed([("TZ0", 3010.0)]), None);
        // Changing real temp (55.0C -> 56.2C) becomes live on second distinct reading
        assert_eq!(f.feed([("TZ1", 3281.5)]), None);
        let t = f.feed([("TZ1", 3293.5)]).unwrap();
        assert!((t - 56.2).abs() < 0.1);
    }

    #[test]
    fn test_hwinfo_sm2_parser() {
        let s_off = HWINFO_HDR_SIZE;
        let r_off = s_off + 2 * HWINFO_SENSOR_MIN_SIZE;
        let mut blob = vec![0u8; r_off + 2 * HWINFO_READING_MIN_SIZE];
        blob[0..4].copy_from_slice(&HWINFO_SIG.to_le_bytes());
        blob[12..20].copy_from_slice(&1_700_000_000i64.to_le_bytes());
        blob[20..24].copy_from_slice(&(s_off as u32).to_le_bytes());
        blob[24..28].copy_from_slice(&(HWINFO_SENSOR_MIN_SIZE as u32).to_le_bytes());
        blob[28..32].copy_from_slice(&2u32.to_le_bytes());
        blob[32..36].copy_from_slice(&(r_off as u32).to_le_bytes());
        blob[36..40].copy_from_slice(&(HWINFO_READING_MIN_SIZE as u32).to_le_bytes());
        blob[40..44].copy_from_slice(&2u32.to_le_bytes());

        // Sensor 0: AMD Ryzen CPU; Sensor 1: NVIDIA GeForce GPU
        blob[s_off + HWINFO_NAME_START..s_off + HWINFO_NAME_START + 13].copy_from_slice(b"AMD Ryzen 7\0\0");
        let s1 = s_off + HWINFO_SENSOR_MIN_SIZE;
        blob[s1 + HWINFO_NAME_START..s1 + HWINFO_NAME_START + 15].copy_from_slice(b"NVIDIA RTX 4070");

        // Reading 0: CPU Tctl/Tdie = 61.5C
        blob[r_off..r_off + 4].copy_from_slice(&HWINFO_TYPE_TEMP.to_le_bytes());
        blob[r_off + 4..r_off + 8].copy_from_slice(&0u32.to_le_bytes());
        blob[r_off + HWINFO_LABEL_START..r_off + HWINFO_LABEL_START + 15].copy_from_slice(b"CPU (Tctl/Tdie)");
        blob[r_off + HWINFO_VALUE_OFFSET..r_off + HWINFO_VALUE_OFFSET + 8].copy_from_slice(&61.5f64.to_le_bytes());

        // Reading 1: GPU Core Load = 48.0%
        let r1 = r_off + HWINFO_READING_MIN_SIZE;
        blob[r1..r1 + 4].copy_from_slice(&HWINFO_TYPE_USAGE.to_le_bytes());
        blob[r1 + 4..r1 + 8].copy_from_slice(&1u32.to_le_bytes());
        blob[r1 + HWINFO_LABEL_START..r1 + HWINFO_LABEL_START + 13].copy_from_slice(b"GPU Core Load");
        blob[r1 + HWINFO_VALUE_OFFSET..r1 + HWINFO_VALUE_OFFSET + 8].copy_from_slice(&48.0f64.to_le_bytes());

        let res = parse_hwinfo_sm2(&blob, Some(1_700_000_005));
        assert_eq!(res.cpu_t, Some(61.5));
        assert_eq!(res.gpu, Some(48.0));
        // Stale blob (>30s old) is rejected
        assert_eq!(parse_hwinfo_sm2(&blob, Some(1_700_000_100)).cpu_t, None);
    }
}
