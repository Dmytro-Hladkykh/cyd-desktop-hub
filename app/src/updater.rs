//! GitHub Releases update checker and one-click App + Board Firmware updater.

use std::io::Read;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use serde::{Deserialize, Serialize};
use serde_json::Value;

use crate::config::APP_VERSION;
use crate::utils::{normalize_host, USER_AGENT};

pub const GITHUB_REPO: &str = "Dmytro-Hladkykh/cyd-desktop-hub";
pub const RELEASES_API: &str = "https://api.github.com/repos/Dmytro-Hladkykh/cyd-desktop-hub/releases/latest";
const ALLOWED_ASSET_PREFIX: &str = "https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/download/";
const ALLOWED_RELEASE_PREFIX: &str = "https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/";

const ASSET_APP: &str = "CYD-Desktop-Hub.exe";
const ASSET_FW_2USB: &str = "cyd-desktop-hub-cyd2usb-update.bin";
const ASSET_FW_1USB: &str = "cyd-desktop-hub-cyd-update.bin";
const ASSET_SUMS: &str = "SHA256SUMS.txt";

const MAX_API_BYTES: usize = 256 * 1024;
const MAX_SUMS_BYTES: usize = 64 * 1024;
const MAX_FW_BYTES: usize = 4 * 1024 * 1024;
#[cfg(windows)]
const MAX_APP_BYTES: usize = 32 * 1024 * 1024;
const MAX_NOTES_CHARS: usize = 600;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct ReleaseInfo {
    pub version: String,
    pub url: String,
    pub notes: String,
    pub has_app: bool,
    pub has_fw_cyd2usb: bool,
    pub has_fw_cyd: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize, Default)]
pub enum UpdateOp {
    #[default]
    Idle,
    Downloading,
    Verifying,
    Flashing,
    Rebooting,
    Restarting,
    Done,
    Error(String),
}

impl UpdateOp {
    pub fn is_busy(&self) -> bool {
        matches!(
            self,
            Self::Downloading | Self::Verifying | Self::Flashing | Self::Rebooting | Self::Restarting
        )
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize, Default)]
pub struct UpdateSnapshot {
    pub checking: bool,
    pub checked: bool,
    pub check_err: Option<String>,
    pub release: Option<ReleaseInfo>,
    pub detected_variant: Option<String>,
    pub app_op: UpdateOp,
    pub fw_op: UpdateOp,
}

#[derive(Debug, Clone)]
struct ParsedRelease {
    info: ReleaseInfo,
    #[cfg_attr(not(windows), allow(dead_code))]
    app_url: Option<String>,
    fw_2usb_url: Option<String>,
    fw_1usb_url: Option<String>,
    sums_url: Option<String>,
}

#[derive(Default)]
struct UpdaterInner {
    checking: bool,
    checked: bool,
    check_err: Option<String>,
    release: Option<ParsedRelease>,
    detected_variant: Option<String>,
    app_op: UpdateOp,
    fw_op: UpdateOp,
}

#[derive(Clone)]
pub struct Updater {
    inner: Arc<Mutex<UpdaterInner>>,
    on_change: Arc<dyn Fn() + Send + Sync>,
}

impl Updater {
    pub fn new(on_change: Arc<dyn Fn() + Send + Sync>) -> Self {
        Self {
            inner: Arc::new(Mutex::new(UpdaterInner::default())),
            on_change,
        }
    }

    pub fn snapshot(&self) -> UpdateSnapshot {
        let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        UpdateSnapshot {
            checking: g.checking,
            checked: g.checked,
            check_err: g.check_err.clone(),
            release: g.release.as_ref().map(|r| r.info.clone()),
            detected_variant: g.detected_variant.clone(),
            app_op: g.app_op.clone(),
            fw_op: g.fw_op.clone(),
        }
    }

    pub fn check_async(&self) {
        {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.checking {
                return;
            }
            g.checking = true;
            g.check_err = None;
        }
        (self.on_change)();

        let me = self.clone();
        if let Err(e) = std::thread::Builder::new()
            .name("update-check".into())
            .spawn(move || {
                let res = fetch_latest_release();
                {
                    let mut g = me.inner.lock().unwrap_or_else(|e| e.into_inner());
                    g.checking = false;
                    g.checked = true;
                    match res {
                        Ok(rel) => {
                            g.release = Some(rel);
                            g.check_err = None;
                            if !g.app_op.is_busy() {
                                g.app_op = UpdateOp::Idle;
                            }
                            if !g.fw_op.is_busy() {
                                g.fw_op = UpdateOp::Idle;
                            }
                        }
                        Err(e) => {
                            log::warn!("update check failed: {e}");
                            g.check_err = Some(e);
                        }
                    }
                }
                (me.on_change)();
            })
        {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            g.checking = false;
            g.checked = true;
            g.check_err = Some(format!("Failed to start check: {e}"));
            drop(g);
            (self.on_change)();
        }
    }

    pub fn detect_board_variant(&self, ip: String) {
        let host = normalize_host(&ip);
        if host.is_empty() {
            return;
        }
        let me = self.clone();
        std::thread::Builder::new()
            .name("board-variant".into())
            .spawn(move || {
                let Some(variant) = query_board_variant(&host) else { return };
                let changed = {
                    let mut g = me.inner.lock().unwrap_or_else(|e| e.into_inner());
                    if g.detected_variant.as_ref() != Some(&variant) {
                        g.detected_variant = Some(variant);
                        true
                    } else {
                        false
                    }
                };
                if changed {
                    (me.on_change)();
                }
            })
            .ok();
    }

    pub fn clear_detected_variant(&self) {
        let changed = {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            let mut ch = g.detected_variant.take().is_some();
            if g.fw_op == UpdateOp::Rebooting {
                g.fw_op = UpdateOp::Idle;
                ch = true;
            }
            ch
        };
        if changed {
            (self.on_change)();
        }
    }

    pub fn on_board_fw_updated(&self, fw: &str) {
        let changed = {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.fw_op == UpdateOp::Rebooting {
                if g.release.as_ref().is_some_and(|r| !is_newer(&r.info.version, fw)) {
                    g.fw_op = UpdateOp::Done;
                } else {
                    g.fw_op = UpdateOp::Error(format!("Display rebooted on v{}", fw.trim_start_matches('v')));
                }
                true
            } else {
                false
            }
        };
        if changed {
            (self.on_change)();
        }
    }

    pub fn start_app_update(&self, on_quit: Arc<dyn Fn() + Send + Sync>) {
        #[cfg(not(windows))]
        {
            let _ = on_quit;
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if !g.app_op.is_busy() && !g.fw_op.is_busy() {
                g.app_op = UpdateOp::Error("Self-update is only supported on Windows".into());
                drop(g);
                (self.on_change)();
            }
        }
        #[cfg(windows)]
        {
            let (app_url, sums_url, version) = {
                let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                if g.app_op.is_busy() || g.fw_op.is_busy() {
                    return;
                }
                let Some(ref rel) = g.release else {
                    g.app_op = UpdateOp::Error("No release metadata loaded".into());
                    drop(g);
                    (self.on_change)();
                    return;
                };
                let (Some(au), Some(su)) = (rel.app_url.clone(), rel.sums_url.clone()) else {
                    g.app_op = UpdateOp::Error("Windows app binary or checksum missing in release".into());
                    drop(g);
                    (self.on_change)();
                    return;
                };
                let ver = rel.info.version.clone();
                g.app_op = UpdateOp::Downloading;
                (au, su, ver)
            };
            (self.on_change)();

            let me = self.clone();
            if let Err(e) = std::thread::Builder::new()
                .name("update-app".into())
                .spawn(move || {
                    let res = me.run_app_update(&app_url, &sums_url, &version, &on_quit);
                    if let Err(e) = res {
                        log::warn!("app update failed: {e}");
                        me.set_app_op(UpdateOp::Error(e));
                    }
                })
            {
                self.set_app_op(UpdateOp::Error(format!("Failed to start update: {e}")));
            }
        }
    }

    pub fn start_fw_update(&self, ip: String, variant: String) {
        let host = normalize_host(&ip);
        if host.is_empty() {
            self.set_fw_op(UpdateOp::Error("Display is offline".into()));
            return;
        }
        if variant != "cyd2usb" && variant != "cyd" {
            self.set_fw_op(UpdateOp::Error("Invalid board variant".into()));
            return;
        }

        let (fw_url, sums_url, asset_name) = {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.fw_op.is_busy() || g.app_op.is_busy() {
                return;
            }
            let Some(ref rel) = g.release else {
                g.fw_op = UpdateOp::Error("No release metadata loaded".into());
                drop(g);
                (self.on_change)();
                return;
            };
            let (url, name) = if variant == "cyd2usb" {
                (rel.fw_2usb_url.clone(), ASSET_FW_2USB)
            } else {
                (rel.fw_1usb_url.clone(), ASSET_FW_1USB)
            };
            let (Some(fu), Some(su)) = (url, rel.sums_url.clone()) else {
                g.fw_op = UpdateOp::Error("Firmware binary or checksum missing in release".into());
                drop(g);
                (self.on_change)();
                return;
            };
            g.fw_op = UpdateOp::Downloading;
            (fu, su, name)
        };
        (self.on_change)();

        let me = self.clone();
        if let Err(e) = std::thread::Builder::new()
            .name("update-fw".into())
            .spawn(move || {
                if let Err(e) = me.run_fw_update(&host, &fw_url, &sums_url, asset_name) {
                    log::warn!("firmware OTA update failed: {e}");
                    me.set_fw_op(UpdateOp::Error(e));
                }
            })
        {
            self.set_fw_op(UpdateOp::Error(format!("Failed to start OTA: {e}")));
        }
    }

    #[cfg_attr(not(windows), allow(dead_code))]
    fn set_app_op(&self, op: UpdateOp) {
        self.inner.lock().unwrap_or_else(|e| e.into_inner()).app_op = op;
        (self.on_change)();
    }

    fn set_fw_op(&self, op: UpdateOp) {
        self.inner.lock().unwrap_or_else(|e| e.into_inner()).fw_op = op;
        (self.on_change)();
    }

    #[cfg(windows)]
    fn run_app_update(
        &self,
        app_url: &str,
        sums_url: &str,
        version: &str,
        on_quit: &Arc<dyn Fn() + Send + Sync>,
    ) -> Result<(), String> {
        let http = github_agent(Duration::from_secs(120));
        let sums = download_text(&http, sums_url, MAX_SUMS_BYTES)?;
        let expected = parse_sha256_for_asset(&sums, ASSET_APP)
            .ok_or_else(|| format!("{ASSET_SUMS} has no entry for {ASSET_APP}"))?;

        let bytes = download_bytes(&http, app_url, MAX_APP_BYTES)?;
        self.set_app_op(UpdateOp::Verifying);

        if !verify_sha256(&bytes, &expected) {
            return Err("SHA-256 checksum mismatch for app binary".into());
        }
        if !bytes.starts_with(b"MZ") {
            return Err("Downloaded file is not a valid Windows executable".into());
        }

        self.set_app_op(UpdateOp::Restarting);
        swap_and_relaunch_windows(&bytes, version, on_quit)
    }

    fn run_fw_update(&self, host: &str, fw_url: &str, sums_url: &str, asset_name: &str) -> Result<(), String> {
        let http = github_agent(Duration::from_secs(120));
        let sums = download_text(&http, sums_url, MAX_SUMS_BYTES)?;
        let expected = parse_sha256_for_asset(&sums, asset_name)
            .ok_or_else(|| format!("{ASSET_SUMS} has no entry for {asset_name}"))?;

        let bytes = download_bytes(&http, fw_url, MAX_FW_BYTES)?;
        self.set_fw_op(UpdateOp::Verifying);

        if !verify_sha256(&bytes, &expected) {
            return Err("SHA-256 checksum mismatch for firmware binary".into());
        }
        if bytes.first() != Some(&0xE9) {
            return Err("Downloaded file is not a valid ESP32 firmware image".into());
        }

        self.set_fw_op(UpdateOp::Flashing);
        let ota_agent = ureq::AgentBuilder::new()
            .redirects(0)
            .timeout_connect(Duration::from_secs(4))
            .timeout(Duration::from_secs(90))
            .user_agent(USER_AGENT)
            .build();
        let url = format!("http://{host}/api/ota");
        let resp = ota_agent
            .post(&url)
            .set("Connection", "close")
            .set("X-CYD-UI", "1")
            .set("Content-Type", "application/octet-stream")
            .send_bytes(&bytes)
            .map_err(|e| format!("OTA upload failed: {e}"))?;
        if resp.status() != 200 {
            return Err(format!("OTA rejected: HTTP {}", resp.status()));
        }

        self.set_fw_op(UpdateOp::Rebooting);
        for _ in 0..90 {
            std::thread::sleep(Duration::from_millis(500));
            if self.inner.lock().unwrap_or_else(|e| e.into_inner()).fw_op != UpdateOp::Rebooting {
                return Ok(());
            }
        }
        let timed_out = {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.fw_op == UpdateOp::Rebooting {
                g.fw_op = UpdateOp::Error("Display did not reconnect after reboot".into());
                true
            } else {
                false
            }
        };
        if timed_out {
            (self.on_change)();
        }
        Ok(())
    }
}

/// Remove leftover `<exe>.old` created during a Windows self-update.
pub fn cleanup_old_exe(wait: bool) {
    let Ok(cur) = std::env::current_exe() else { return };
    let old = old_exe_path(&cur);
    let tries = if wait { 10 } else { 1 };
    for _ in 0..tries {
        match std::fs::remove_file(&old) {
            Ok(()) => break,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => break,
            Err(_) if wait => std::thread::sleep(Duration::from_millis(200)),
            Err(_) => break,
        }
    }
}

fn old_exe_path(cur: &std::path::Path) -> std::path::PathBuf {
    let mut os = cur.as_os_str().to_os_string();
    os.push(".old");
    std::path::PathBuf::from(os)
}

#[cfg(windows)]
fn new_exe_path(cur: &std::path::Path) -> std::path::PathBuf {
    let mut os = cur.as_os_str().to_os_string();
    os.push(".new");
    std::path::PathBuf::from(os)
}

#[cfg(windows)]
fn swap_and_relaunch_windows(
    bytes: &[u8],
    version: &str,
    on_quit: &Arc<dyn Fn() + Send + Sync>,
) -> Result<(), String> {
    use std::io::Write;

    let cur = std::env::current_exe().map_err(|e| format!("current_exe: {e}"))?;
    let tmp = new_exe_path(&cur);
    let old = old_exe_path(&cur);

    let mut f = std::fs::OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .open(&tmp)
        .map_err(|e| format!("write staging file: {e}"))?;
    if let Err(e) = f.write_all(bytes).and_then(|_| f.flush()).and_then(|_| f.sync_all()) {
        drop(f);
        let _ = std::fs::remove_file(&tmp);
        return Err(format!("write staging file: {e}"));
    }
    drop(f);

    if let Err(e) = std::fs::remove_file(&old) {
        if e.kind() != std::io::ErrorKind::NotFound {
            let _ = std::fs::remove_file(&tmp);
            return Err(format!("remove previous backup: {e}"));
        }
    }

    if let Err(e) = std::fs::rename(&cur, &old) {
        let _ = std::fs::remove_file(&tmp);
        return Err(format!("rename running executable: {e}"));
    }

    let mut renamed = Err(std::io::Error::other("rename failed"));
    for _ in 0..5 {
        match std::fs::rename(&tmp, &cur) {
            Ok(()) => {
                renamed = Ok(());
                break;
            }
            Err(e) => {
                renamed = Err(e);
                std::thread::sleep(Duration::from_millis(100));
            }
        }
    }
    if let Err(e) = renamed {
        let _ = std::fs::rename(&old, &cur);
        let _ = std::fs::remove_file(&tmp);
        return Err(format!("install new executable: {e}"));
    }

    update_uninstall_display_version(version);

    let mut cmd = std::process::Command::new(&cur);
    cmd.arg("--after-update");
    if std::env::args().any(|a| a == "--verbose") {
        cmd.arg("--verbose");
    }
    if let Err(e) = cmd.spawn() {
        log::warn!("failed to relaunch updated exe: {e}");
    }
    (on_quit)();
    Ok(())
}

#[cfg(windows)]
fn update_uninstall_display_version(version: &str) {
    use windows::core::PCWSTR;
    use windows::Win32::System::Registry::{
        RegCloseKey, RegOpenKeyExW, RegSetValueExW, HKEY, HKEY_CURRENT_USER, KEY_SET_VALUE, REG_SZ,
    };

    let sub = crate::utils::to_wide("Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\CYDDesktopHub");
    let val = crate::utils::to_wide("DisplayVersion");
    let ver = crate::utils::to_wide(version.trim_start_matches('v'));
    let mut hkey = HKEY::default();
    if unsafe { RegOpenKeyExW(HKEY_CURRENT_USER, PCWSTR(sub.as_ptr()), 0, KEY_SET_VALUE, &mut hkey).0 != 0 } {
        return;
    }
    let bytes = unsafe { std::slice::from_raw_parts(ver.as_ptr() as *const u8, ver.len() * 2) };
    let _ = unsafe { RegSetValueExW(hkey, PCWSTR(val.as_ptr()), 0, REG_SZ, Some(bytes)) };
    unsafe {
        let _ = RegCloseKey(hkey);
    }
}

fn github_agent(timeout: Duration) -> ureq::Agent {
    let ua = format!("{USER_AGENT}/{APP_VERSION}");
    ureq::AgentBuilder::new()
        .redirects(5)
        .timeout_connect(Duration::from_secs(5))
        .timeout(timeout)
        .user_agent(&ua)
        .build()
}

fn read_bounded(resp: ureq::Response, max_bytes: usize) -> Result<Vec<u8>, String> {
    let mut buf = Vec::new();
    resp.into_reader()
        .take((max_bytes + 1) as u64)
        .read_to_end(&mut buf)
        .map_err(|e| format!("read response: {e}"))?;
    if buf.len() > max_bytes {
        return Err(format!("response exceeds {} bytes", max_bytes));
    }
    Ok(buf)
}

fn download_bytes(http: &ureq::Agent, url: &str, max_bytes: usize) -> Result<Vec<u8>, String> {
    if !url.starts_with(ALLOWED_ASSET_PREFIX) {
        return Err("Blocked untrusted download URL".into());
    }
    let resp = http
        .get(url)
        .set("Connection", "close")
        .call()
        .map_err(|e| format!("Download failed: {e}"))?;
    read_bounded(resp, max_bytes)
}

fn download_text(http: &ureq::Agent, url: &str, max_bytes: usize) -> Result<String, String> {
    let bytes = download_bytes(http, url, max_bytes)?;
    String::from_utf8(bytes).map_err(|_| "Invalid UTF-8 in downloaded file".into())
}

fn fetch_latest_release() -> Result<ParsedRelease, String> {
    let http = github_agent(Duration::from_secs(10));
    let resp = http
        .get(RELEASES_API)
        .set("Connection", "close")
        .set("Accept", "application/vnd.github+json")
        .call()
        .map_err(|e| format!("GitHub check failed: {e}"))?;
    let bytes = read_bounded(resp, MAX_API_BYTES)?;
    let val: Value = serde_json::from_slice(&bytes).map_err(|e| format!("Invalid GitHub JSON: {e}"))?;
    parse_release_json(&val)
}

fn query_board_variant(host: &str) -> Option<String> {
    let http = ureq::AgentBuilder::new()
        .redirects(0)
        .timeout(Duration::from_secs(3))
        .user_agent(USER_AGENT)
        .build();
    let resp = http
        .get(&format!("http://{host}/api/state"))
        .set("Connection", "close")
        .call()
        .ok()?;
    let bytes = read_bounded(resp, 32 * 1024).ok()?;
    let val: Value = serde_json::from_slice(&bytes).ok()?;
    match val["status"]["board"].as_str() {
        Some("cyd2usb") => Some("cyd2usb".into()),
        Some("cyd") => Some("cyd".into()),
        _ => None,
    }
}

fn parse_release_json(v: &Value) -> Result<ParsedRelease, String> {
    let tag = v["tag_name"]
        .as_str()
        .map(|s| s.trim().trim_start_matches('v').to_string())
        .filter(|s| !s.is_empty() && parse_semver(s).is_some())
        .ok_or_else(|| "Release tag_name missing or invalid".to_string())?;

    let html_url = v["html_url"].as_str().unwrap_or("");
    let url = if html_url.starts_with(ALLOWED_RELEASE_PREFIX) {
        html_url.to_string()
    } else {
        format!("https://github.com/{GITHUB_REPO}/releases/latest")
    };

    let raw_body = v["body"].as_str().unwrap_or("");
    let clean_notes = raw_body
        .lines()
        .map(|l| l.chars().filter(|c| !c.is_control()).collect::<String>().trim().to_string())
        .filter(|l| !l.is_empty())
        .collect::<Vec<_>>()
        .join("\n");
    let notes = if clean_notes.chars().count() > MAX_NOTES_CHARS {
        let mut s: String = clean_notes.chars().take(MAX_NOTES_CHARS - 1).collect();
        s.push('…');
        s
    } else {
        clean_notes
    };

    let mut app_url = None;
    let mut fw_2usb_url = None;
    let mut fw_1usb_url = None;
    let mut sums_url = None;

    if let Some(assets) = v["assets"].as_array() {
        for a in assets {
            let name = a["name"].as_str().unwrap_or("");
            let dl = a["browser_download_url"].as_str().unwrap_or("");
            if !dl.starts_with(ALLOWED_ASSET_PREFIX) {
                continue;
            }
            match name {
                ASSET_APP => app_url = Some(dl.to_string()),
                ASSET_FW_2USB => fw_2usb_url = Some(dl.to_string()),
                ASSET_FW_1USB => fw_1usb_url = Some(dl.to_string()),
                ASSET_SUMS => sums_url = Some(dl.to_string()),
                _ => {}
            }
        }
    }

    let sums_ok = sums_url.is_some();
    let info = ReleaseInfo {
        version: tag,
        url,
        notes,
        has_app: sums_ok && app_url.is_some(),
        has_fw_cyd2usb: sums_ok && fw_2usb_url.is_some(),
        has_fw_cyd: sums_ok && fw_1usb_url.is_some(),
    };
    Ok(ParsedRelease {
        info,
        app_url,
        fw_2usb_url,
        fw_1usb_url,
        sums_url,
    })
}

fn parse_semver(s: &str) -> Option<(u32, u32, u32, bool)> {
    let s = s.trim().trim_start_matches('v');
    if s.is_empty() {
        return None;
    }
    let (core, is_stable) = match s.split_once('-') {
        Some((c, _)) => (c, false),
        None => (s, true),
    };
    let mut parts = core.split('.');
    let maj = parts.next()?.parse::<u32>().ok()?;
    let min = parts.next()?.parse::<u32>().ok()?;
    let pat = parts.next().map_or(Some(0), |p| p.parse::<u32>().ok())?;
    if parts.next().is_some() {
        return None;
    }
    Some((maj, min, pat, is_stable))
}

pub fn is_newer(latest: &str, current: &str) -> bool {
    let Some(l) = parse_semver(latest) else { return false };
    let Some(c) = parse_semver(current) else { return false };
    l > c
}

pub fn parse_sha256_for_asset(sums_txt: &str, asset_name: &str) -> Option<String> {
    for line in sums_txt.lines() {
        let mut parts = line.split_whitespace();
        let Some(hash) = parts.next() else { continue };
        let Some(file) = parts.next() else { continue };
        let file = file.trim_start_matches('*');
        if file == asset_name && hash.len() == 64 && hash.bytes().all(|b| b.is_ascii_hexdigit()) {
            return Some(hash.to_ascii_lowercase());
        }
    }
    None
}

pub fn verify_sha256(bytes: &[u8], expected_hex: &str) -> bool {
    if expected_hex.len() != 64 || !expected_hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        return false;
    }
    let digest = ring::digest::digest(&ring::digest::SHA256, bytes);
    let mut got = String::with_capacity(64);
    for b in digest.as_ref() {
        use std::fmt::Write;
        let _ = write!(&mut got, "{b:02x}");
    }
    got.eq_ignore_ascii_case(expected_hex)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn test_is_newer() {
        assert!(is_newer("v3.2.0", "3.1.1"));
        assert!(is_newer("3.1.2", "3.1.1"));
        assert!(is_newer("4.0.0", "v3.9.9"));
        assert!(is_newer("3.1.1", "3.1.1-dev"));
        assert!(!is_newer("3.1.1", "3.1.1"));
        assert!(!is_newer("v3.1.0", "3.1.1"));
        assert!(!is_newer("invalid", "3.1.1"));
        assert!(!is_newer("3.2.0", ""));
    }

    #[test]
    fn test_parse_sha256_for_asset() {
        let h1 = "a".repeat(64);
        let h2 = "B".repeat(64);
        let txt = format!("{h1}  CYD-Desktop-Hub.exe\n{h2} *cyd-desktop-hub-cyd2usb-update.bin\nbadhash  other\n");
        assert_eq!(parse_sha256_for_asset(&txt, ASSET_APP), Some("a".repeat(64)));
        assert_eq!(parse_sha256_for_asset(&txt, ASSET_FW_2USB), Some("b".repeat(64)));
        assert_eq!(parse_sha256_for_asset(&txt, ASSET_FW_1USB), None);
        assert_eq!(parse_sha256_for_asset(&txt, "other"), None);
    }

    #[test]
    fn test_verify_sha256() {
        // SHA-256("abc")
        let expected = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
        assert!(verify_sha256(b"abc", expected));
        assert!(verify_sha256(b"abc", &expected.to_ascii_uppercase()));
        assert!(!verify_sha256(b"abcd", expected));
        assert!(!verify_sha256(b"abc", "short"));
    }

    #[test]
    fn test_parse_release_json() {
        let base = ALLOWED_ASSET_PREFIX;
        let long_line = "x".repeat(700);
        let v = json!({
            "tag_name": "v3.2.0",
            "html_url": "https://github.com/Dmytro-Hladkykh/cyd-desktop-hub/releases/tag/v3.2.0",
            "body": format!("- Fix UI → screen\r\n- Fix Wi-Fi — reconnect\n{long_line}"),
            "assets": [
                { "name": "CYD-Desktop-Hub.exe", "browser_download_url": format!("{base}v3.2.0/CYD-Desktop-Hub.exe") },
                { "name": "cyd-desktop-hub-cyd2usb-update.bin", "browser_download_url": format!("{base}v3.2.0/cyd-desktop-hub-cyd2usb-update.bin") },
                { "name": "cyd-desktop-hub-cyd-update.bin", "browser_download_url": "https://evil.example.com/fw.bin" },
                { "name": "SHA256SUMS.txt", "browser_download_url": format!("{base}v3.2.0/SHA256SUMS.txt") }
            ]
        });
        let rel = parse_release_json(&v).expect("valid release JSON");
        assert_eq!(rel.info.version, "3.2.0");
        assert!(rel.info.notes.starts_with("- Fix UI → screen\n- Fix Wi-Fi — reconnect\n"));
        assert!(rel.info.notes.ends_with('…'));
        assert_eq!(rel.info.notes.chars().count(), MAX_NOTES_CHARS);
        assert!(rel.info.has_app);
        assert!(rel.info.has_fw_cyd2usb);
        assert!(!rel.info.has_fw_cyd, "untrusted download URL must be ignored");
    }
}
