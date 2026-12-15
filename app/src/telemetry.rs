use std::time::{Duration, Instant};

use serde::Serialize;
use sysinfo::{Networks, System};

use crate::winsensors::{HWiNFOSharedMem, SensorReading, WindowsSensors};

const BYTES_PER_KB: f64 = 1024.0;
const BYTES_PER_GB: f64 = 1024.0 * 1024.0 * 1024.0;
const LHM_URL: &str = "http://127.0.0.1:8085/data.json";
const LHM_RETRY_SEC: u64 = 30;
const NVML_MAX_FAILURES: u32 = 5;

#[derive(Debug, Clone, Serialize)]
pub struct PcTelemetry {
    pub cpu: f64,
    pub cpu_t: f64,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub cpu_t_approx: Option<bool>,
    pub gpu: f64,
    pub gpu_t: f64,
    pub ram: f64,
    pub ram_gb: String,
    pub net_down: f64,
    pub net_up: f64,
}

impl Default for PcTelemetry {
    fn default() -> Self {
        Self {
            cpu: 0.0,
            cpu_t: 0.0,
            cpu_t_approx: None,
            gpu: -1.0,
            gpu_t: 0.0,
            ram: 0.0,
            ram_gb: String::new(),
            net_down: 0.0,
            net_up: 0.0,
        }
    }
}

fn round1(v: f64) -> f64 {
    (v * 10.0).round() / 10.0
}

// ---- Dynamic NVML (nvml.dll) on Windows — zero extra crate or GPU driver dependency ----

#[cfg(windows)]
mod nvml_win {
    use std::ffi::c_void;
    use windows::core::{PCSTR, PCWSTR};
    use windows::Win32::Foundation::{FreeLibrary, HMODULE};
    use windows::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryW};

    #[repr(C)]
    #[derive(Default)]
    struct NvmlUtil { gpu: u32, memory: u32 }

    type FnInit = unsafe extern "C" fn() -> i32;
    type FnShutdown = unsafe extern "C" fn() -> i32;
    type FnGetHandle = unsafe extern "C" fn(u32, *mut *mut c_void) -> i32;
    type FnGetUtil = unsafe extern "C" fn(*mut c_void, *mut NvmlUtil) -> i32;
    type FnGetTemp = unsafe extern "C" fn(*mut c_void, u32, *mut u32) -> i32;

    pub struct Nvml {
        lib: HMODULE,
        handle: *mut c_void,
        f_shutdown: Option<FnShutdown>,
        f_util: FnGetUtil,
        f_temp: FnGetTemp,
    }

    unsafe impl Send for Nvml {}

    impl Nvml {
        pub fn try_init() -> Option<Self> {
            let candidates = [
                "nvml.dll\0",
                "C:\\Windows\\System32\\nvml.dll\0",
                "C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll\0",
            ];
            for path in candidates {
                let w: Vec<u16> = path.encode_utf16().collect();
                let Ok(lib) = (unsafe { LoadLibraryW(PCWSTR(w.as_ptr())) }) else { continue };
                unsafe {
                    let init = GetProcAddress(lib, PCSTR(b"nvmlInit_v2\0".as_ptr()))
                        .or_else(|| GetProcAddress(lib, PCSTR(b"nvmlInit\0".as_ptr())));
                    let shutdown = GetProcAddress(lib, PCSTR(b"nvmlShutdown\0".as_ptr()));
                    let get_handle = GetProcAddress(lib, PCSTR(b"nvmlDeviceGetHandleByIndex_v2\0".as_ptr()))
                        .or_else(|| GetProcAddress(lib, PCSTR(b"nvmlDeviceGetHandleByIndex\0".as_ptr())));
                    let get_util = GetProcAddress(lib, PCSTR(b"nvmlDeviceGetUtilizationRates\0".as_ptr()));
                    let get_temp = GetProcAddress(lib, PCSTR(b"nvmlDeviceGetTemperature\0".as_ptr()));

                    if let (Some(fi), Some(fh), Some(fu), Some(ft)) = (init, get_handle, get_util, get_temp) {
                        let f_init: FnInit = std::mem::transmute(fi);
                        let f_handle: FnGetHandle = std::mem::transmute(fh);
                        let f_util: FnGetUtil = std::mem::transmute(fu);
                        let f_temp: FnGetTemp = std::mem::transmute(ft);
                        let f_shutdown: Option<FnShutdown> = shutdown.map(|p| std::mem::transmute(p));
                        if f_init() == 0 {
                            let mut dev: *mut c_void = std::ptr::null_mut();
                            if f_handle(0, &mut dev) == 0 && !dev.is_null() {
                                return Some(Self { lib, handle: dev, f_shutdown, f_util, f_temp });
                            }
                            if let Some(fs) = f_shutdown { fs(); }
                        }
                    }
                    let _ = FreeLibrary(lib);
                }
            }
            None
        }

        pub fn read(&self) -> Option<(f64, f64)> {
            let mut u = NvmlUtil::default();
            let mut t = 0u32;
            unsafe {
                if (self.f_util)(self.handle, &mut u) != 0 {
                    return None;
                }
                if (self.f_temp)(self.handle, 0, &mut t) != 0 {
                    return None;
                }
            }
            Some((u.gpu as f64, t as f64))
        }
    }

    impl Drop for Nvml {
        fn drop(&mut self) {
            unsafe {
                if let Some(fs) = self.f_shutdown { fs(); }
                let _ = FreeLibrary(self.lib);
            }
        }
    }
}

struct NvidiaSource {
    #[cfg(windows)]
    nvml: Option<nvml_win::Nvml>,
    failures: u32,
}

impl NvidiaSource {
    fn new() -> Self {
        Self {
            #[cfg(windows)]
            nvml: nvml_win::Nvml::try_init(),
            failures: 0,
        }
    }

    fn read(&mut self) -> Option<(f64, f64)> {
        if self.failures >= NVML_MAX_FAILURES {
            return None;
        }
        #[cfg(windows)]
        if let Some(ref nvml) = self.nvml {
            if let Some(v) = nvml.read() {
                self.failures = 0;
                return Some(v);
            }
            self.failures += 1;
        }
        None
    }
}

// ---- LibreHardwareMonitor HTTP (Windows-only, matching review fix) ----

const LHM_CPU_TEMP_NAMES: &[&str] = &[
    "cpu package", "core (tctl/tdie)", "tctl/tdie", "package", "core average", "cpu (tctl/tdie)",
];
const LHM_GPU_TEMP_NAMES: &[&str] = &["gpu core", "gpu hot spot", "gpu temperature"];
const LHM_GPU_LOAD_NAMES: &[&str] = &["gpu core", "d3d 3d"];

struct LhmSource {
    next_try: Instant,
    agent: ureq::Agent,
}

impl LhmSource {
    fn new() -> Self {
        let agent = ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_millis(300))
            .timeout_read(Duration::from_millis(500))
            .build();
        Self {
            next_try: Instant::now() - Duration::from_secs(60),
            agent,
        }
    }

    fn read(&mut self) -> SensorReading {
        let now = Instant::now();
        if now < self.next_try {
            return SensorReading::default();
        }
        match self.agent.get(LHM_URL).call().and_then(|r| r.into_json::<serde_json::Value>().map_err(|e| e.into())) {
            Ok(root) => parse_lhm_tree(&root),
            Err(_) => {
                self.next_try = now + Duration::from_secs(LHM_RETRY_SEC);
                SensorReading::default()
            }
        }
    }
}

pub fn parse_lhm_tree(root: &serde_json::Value) -> SensorReading {
    #[derive(Clone, Copy, PartialEq, Eq)]
    enum Kind { Cpu, Gpu }

    fn extract_num(text: &str) -> Option<f64> {
        let mut s = String::new();
        let mut started = false;
        for ch in text.chars() {
            if ch.is_ascii_digit() || (ch == '-' && !started) {
                s.push(ch);
                started = true;
            } else if started && (ch == '.' || ch == ',') {
                s.push('.');
            } else if started {
                break;
            }
        }
        s.parse::<f64>().ok()
    }

    fn walk(
        node: &serde_json::Value,
        mut kind: Option<Kind>,
        out: &mut SensorReading,
        cpu_prio: &mut usize,
        gpu_prio: &mut usize,
    ) {
        let img = node.get("ImageURL").and_then(|v| v.as_str()).unwrap_or("").to_ascii_lowercase();
        let text_l = node.get("Text").and_then(|v| v.as_str()).unwrap_or("").to_ascii_lowercase();
        if img.contains("cpu") || text_l.contains("ryzen") || text_l.contains("core i") || text_l.contains("core ultra") {
            kind = Some(Kind::Cpu);
        } else if ["nvidia", "ati", "amd", "gpu"].iter().any(|k| img.contains(k))
            || (img.contains("intel") && text_l.contains("arc"))
        {
            kind = Some(Kind::Gpu);
        }
        let children = node.get("Children").and_then(|v| v.as_array());
        if children.map_or(true, |c| c.is_empty()) {
            if let Some(k) = kind {
                let value = node.get("Value").and_then(|v| v.as_str()).unwrap_or("");
                if let Some(num) = extract_num(value) {
                    let vl = value.trim().to_ascii_lowercase();
                    if (vl.contains("°c") || vl.ends_with('c')) && num > 5.0 && num < 125.0 {
                        match k {
                            Kind::Cpu => {
                                for (p, pat) in LHM_CPU_TEMP_NAMES.iter().enumerate() {
                                    if text_l.starts_with(pat) && p < *cpu_prio {
                                        out.cpu_t = Some(num);
                                        *cpu_prio = p;
                                        break;
                                    }
                                }
                            }
                            Kind::Gpu => {
                                for (p, pat) in LHM_GPU_TEMP_NAMES.iter().enumerate() {
                                    if text_l.starts_with(pat) && p < *gpu_prio {
                                        out.gpu_t = Some(num);
                                        *gpu_prio = p;
                                        break;
                                    }
                                }
                            }
                        }
                    } else if vl.ends_with('%') && k == Kind::Gpu && out.gpu.is_none() {
                        if LHM_GPU_LOAD_NAMES.iter().any(|pat| text_l.starts_with(pat)) {
                            out.gpu = Some(num);
                        }
                    }
                }
            }
        }
        if let Some(arr) = children {
            for ch in arr {
                walk(ch, kind, out, cpu_prio, gpu_prio);
            }
        }
    }

    let mut out = SensorReading::default();
    let mut cpu_prio = usize::MAX;
    let mut gpu_prio = usize::MAX;
    walk(root, None, &mut out, &mut cpu_prio, &mut gpu_prio);
    out
}

pub struct Telemetry {
    sys: System,
    nets: Networks,
    nvidia: NvidiaSource,
    lhm: Option<LhmSource>,
    hwinfo: Option<HWiNFOSharedMem>,
    win: Option<WindowsSensors>,
    t_prev: Instant,
    pub cpu_temp_source: &'static str,
}

impl Telemetry {
    pub fn new() -> Self {
        let mut sys = System::new();
        sys.refresh_cpu_usage();
        sys.refresh_memory();
        let nets = Networks::new_with_refreshed_list();
        Self {
            sys,
            nets,
            nvidia: NvidiaSource::new(),
            lhm: if cfg!(windows) { Some(LhmSource::new()) } else { None },
            hwinfo: if cfg!(windows) { Some(HWiNFOSharedMem::new()) } else { None },
            win: if cfg!(windows) { Some(WindowsSensors::new()) } else { None },
            t_prev: Instant::now(),
            cpu_temp_source: "none",
        }
    }

    pub fn sensor_summary(&self) -> String {
        self.win.as_ref().map(|w| w.summary()).unwrap_or_else(|| "non-windows".into())
    }

    pub fn sample(&mut self) -> PcTelemetry {
        self.sys.refresh_cpu_usage();
        self.sys.refresh_memory();
        self.nets.refresh(false);

        let now = Instant::now();
        let dt = now.duration_since(self.t_prev).as_secs_f64().max(0.001);
        self.t_prev = now;

        let (mut rx_bytes, mut tx_bytes) = (0u64, 0u64);
        for (_name, net) in self.nets.iter() {
            rx_bytes = rx_bytes.saturating_add(net.received());
            tx_bytes = tx_bytes.saturating_add(net.transmitted());
        }
        let down = (rx_bytes as f64) / BYTES_PER_KB / dt;
        let up = (tx_bytes as f64) / BYTES_PER_KB / dt;

        let total = self.sys.total_memory() as f64;
        let used = self.sys.used_memory() as f64;
        let ram_pct = if total > 0.0 { (used / total) * 100.0 } else { 0.0 };
        let ram_gb = format!("{:.1}/{}", used / BYTES_PER_GB, (total / BYTES_PER_GB).round() as u64);

        let mut data = PcTelemetry {
            cpu: round1(self.sys.global_cpu_usage() as f64),
            cpu_t: 0.0,
            cpu_t_approx: None,
            gpu: -1.0,
            gpu_t: 0.0,
            ram: round1(ram_pct),
            ram_gb,
            net_down: round1(down.max(0.0)),
            net_up: round1(up.max(0.0)),
        };

        let nv = self.nvidia.read();
        let lhm_data = self.lhm.as_mut().map(|l| l.read()).unwrap_or_default();
        let hw_data = if lhm_data.cpu_t.is_none() {
            self.hwinfo.as_mut().map(|h| h.read()).unwrap_or_default()
        } else {
            SensorReading::default()
        };

        let mut extra = SensorReading {
            cpu_t: lhm_data.cpu_t.or(hw_data.cpu_t),
            gpu_t: lhm_data.gpu_t.or(hw_data.gpu_t),
            gpu: lhm_data.gpu.or(hw_data.gpu),
        };

        let need_gpu = nv.is_none() && (extra.gpu.is_none() || extra.gpu_t.is_none());
        let need_cpu = extra.cpu_t.is_none();
        let native = if need_gpu || need_cpu {
            self.win.as_mut().map(|w| w.read(need_gpu, need_cpu)).unwrap_or_default()
        } else {
            SensorReading::default()
        };

        self.cpu_temp_source = if lhm_data.cpu_t.is_some() {
            "lhm"
        } else if hw_data.cpu_t.is_some() {
            "hwinfo"
        } else if native.cpu_t.is_some() {
            "acpi"
        } else {
            "none"
        };

        if extra.cpu_t.is_none() {
            if let Some(t) = native.cpu_t {
                extra.cpu_t = Some(t);
                data.cpu_t_approx = Some(true);
            }
        }
        if extra.gpu_t.is_none() {
            extra.gpu_t = native.gpu_t;
        }
        if extra.gpu.is_none() {
            extra.gpu = native.gpu;
        }

        if let Some(t) = extra.cpu_t {
            data.cpu_t = round1(t);
        }
        if let Some(t) = extra.gpu_t {
            data.gpu_t = round1(t);
        }
        if let Some(g) = extra.gpu {
            data.gpu = round1(g);
        }
        if let Some((g, t)) = nv {
            data.gpu = round1(g);
            data.gpu_t = round1(t);
        }
        if data.cpu_t == 0.0 {
            data.cpu_t_approx = None;
        }
        data
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_lhm_tree_cpu_vs_gpu() {
        let tree = serde_json::json!({
            "Children": [
                {
                    "Text": "Intel Core i7-13700K",
                    "ImageURL": "images_icon/intel.png",
                    "Children": [
                        {"Text": "CPU Package", "Value": "58,5 °C", "Children": []}
                    ]
                },
                {
                    "Text": "NVIDIA RTX 4070",
                    "ImageURL": "images_icon/nvidia.png",
                    "Children": [
                        {"Text": "GPU Core", "Value": "63.0 °C", "Children": []},
                        {"Text": "GPU Core", "Value": "71.2 %", "Children": []}
                    ]
                }
            ]
        });
        let r = parse_lhm_tree(&tree);
        assert_eq!(r.cpu_t, Some(58.5));
        assert_eq!(r.gpu_t, Some(63.0));
        assert_eq!(r.gpu, Some(71.2));
    }
}
