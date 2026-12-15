use std::net::Ipv4Addr;
use std::path::Path;

use crate::i18n::{tr, tr_fmt};

pub const USER_AGENT: &str = "CYD-Desktop-Hub";
pub const PIN_LENGTH: usize = 4;
pub const MAX_PC_NAME_LEN: usize = 23;

/// Strip optional http(s):// and path, returning a validated IPv4 or local hostname (.local / single-label).
pub fn normalize_host(raw: &str) -> String {
    let mut s = raw.trim();
    if let Some(rest) = s.strip_prefix("http://").or_else(|| s.strip_prefix("HTTP://")) {
        s = rest;
    } else if let Some(rest) = s.strip_prefix("https://").or_else(|| s.strip_prefix("HTTPS://")) {
        s = rest;
    } else if s.len() >= 7 && s[..7].eq_ignore_ascii_case("http://") {
        s = &s[7..];
    } else if s.len() >= 8 && s[..8].eq_ignore_ascii_case("https://") {
        s = &s[8..];
    }
    if let Some((host, _)) = s.split_once('/') {
        s = host.trim();
    }
    if s.is_empty() || s.contains('@') || s.contains(':') || s.contains("..") {
        return String::new();
    }
    if s.parse::<Ipv4Addr>().is_ok() {
        return if is_lan_ipv4(s) { s.to_string() } else { String::new() };
    }
    if is_valid_local_host(s) {
        s.to_string()
    } else {
        String::new()
    }
}

fn is_valid_local_host(s: &str) -> bool {
    let base = if s.len() > 6 && s[s.len() - 6..].eq_ignore_ascii_case(".local") {
        &s[..s.len() - 6]
    } else {
        s
    };
    if base.is_empty() || base.len() > 63 {
        return false;
    }
    let bytes = base.as_bytes();
    if !bytes[0].is_ascii_alphanumeric() || !bytes[bytes.len() - 1].is_ascii_alphanumeric() {
        return false;
    }
    bytes.iter().all(|b| b.is_ascii_alphanumeric() || *b == b'-')
}

/// True only for RFC1918 private LAN IPv4 addresses (rejects 0.0.0.0, loopback, link-local, multicast, reserved).
pub fn is_lan_ipv4(ip: &str) -> bool {
    let Ok(addr) = ip.parse::<Ipv4Addr>() else {
        return false;
    };
    addr.is_private()
        && !addr.is_unspecified()
        && !addr.is_loopback()
        && !addr.is_link_local()
        && !addr.is_multicast()
        && !addr.is_broadcast()
        && addr.octets()[0] < 240
}

/// Filter text to display-safe ASCII/Cyrillic glyphs within a UTF-8 byte limit.
pub fn board_text(s: &str, byte_limit: usize) -> String {
    let filtered: String = s
        .chars()
        .filter(|&c| (' '..='~').contains(&c) || ('\u{0400}'..='\u{045F}').contains(&c) || c == 'Ґ' || c == 'ґ')
        .collect();
    let trimmed = filtered.trim();
    let mut out = String::new();
    for ch in trimmed.chars() {
        if out.len() + ch.len_utf8() > byte_limit {
            break;
        }
        out.push(ch);
    }
    out
}

/// Parse RFC3339 / ISO-8601 UTC timestamp like `2026-04-12T18:30:05Z` or `2026-04-12T18:30:05.123+00:00` into Unix seconds.
pub fn parse_iso_ts(s: &str) -> f64 {
    let s = s.trim();
    if s.len() < 19 {
        return 0.0;
    }
    let b = s.as_bytes();
    if b[4] != b'-' || b[7] != b'-' || (b[10] != b'T' && b[10] != b't' && b[10] != b' ') || b[13] != b':' || b[16] != b':' {
        return 0.0;
    }
    let Ok(year) = s[0..4].parse::<i64>() else { return 0.0 };
    let Ok(month) = s[5..7].parse::<i64>() else { return 0.0 };
    let Ok(day) = s[8..10].parse::<i64>() else { return 0.0 };
    let Ok(hour) = s[11..13].parse::<i64>() else { return 0.0 };
    let Ok(min) = s[14..16].parse::<i64>() else { return 0.0 };
    let Ok(sec) = s[17..19].parse::<i64>() else { return 0.0 };
    if !(1970..=2200).contains(&year)
        || !(1..=12).contains(&month)
        || !(1..=31).contains(&day)
        || !(0..=23).contains(&hour)
        || !(0..=59).contains(&min)
        || !(0..=60).contains(&sec)
    {
        return 0.0;
    }
    // Optional timezone offset (+HH:MM / -HH:MM) after fractional seconds
    let mut tz_offset_sec = 0i64;
    let tail = &s[19..];
    if let Some(pos) = tail.find(['+', '-']) {
        let sign = if tail.as_bytes()[pos] == b'-' { -1i64 } else { 1i64 };
        let off = &tail[pos + 1..];
        let (oh, om) = if off.len() >= 5 && off.as_bytes()[2] == b':' {
            (off[0..2].parse::<i64>().unwrap_or(0), off[3..5].parse::<i64>().unwrap_or(0))
        } else if off.len() >= 4 {
            (off[0..2].parse::<i64>().unwrap_or(0), off[2..4].parse::<i64>().unwrap_or(0))
        } else {
            (0, 0)
        };
        tz_offset_sec = sign * (oh * 3600 + om * 60);
    }
    // Howard Hinnant civil-from-days inverse (exact Gregorian days since 1970-01-01)
    let y = year - if month <= 2 { 1 } else { 0 };
    let era = y.div_euclid(400);
    let yoe = y - era * 400;
    let m = month;
    let doy = (153 * (m + if m > 2 { -3 } else { 9 }) + 2) / 5 + day - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    let days = era * 146097 + doe - 719468;
    let secs = days * 86400 + hour * 3600 + min * 60 + sec - tz_offset_sec;
    secs as f64
}

pub fn format_status(status: &str, ip: &str) -> String {
    match status {
        "connected" => tr_fmt("st_connected", &[("{ip}", ip)]),
        "offline" => tr_fmt("st_offline", &[("{ip}", ip)]),
        "searching" => tr("st_searching").to_string(),
        _ => tr("st_unpaired").to_string(),
    }
}

pub fn format_game(kind: &str, score: Option<(i32, i32)>) -> String {
    if kind == "match" {
        if let Some((a, e)) = score {
            return tr_fmt("game_match", &[("{a}", &a.to_string()), ("{e}", &e.to_string())]);
        }
    }
    match kind {
        "menu" => tr("game_menu").to_string(),
        "pregame" => tr("game_pregame").to_string(),
        _ => tr("game_none").to_string(),
    }
}

pub fn open_url_safe(url: &str) -> bool {
    let url = url.trim();
    let lower = url.to_ascii_lowercase();
    if !(lower.starts_with("http://") || lower.starts_with("https://")) {
        return false;
    }
    // Reject whitespace and ASCII control chars before ShellExecute / open
    if url.bytes().any(|b| b <= 0x20 || b == 0x7F) {
        return false;
    }
    let after_scheme = &url[url.find("://").unwrap() + 3..];
    let host = after_scheme.split('/').next().unwrap_or("");
    if host.is_empty() {
        return false;
    }
    open_shell_target(url)
}

pub fn open_board_panel(ip: &str) -> bool {
    let host = normalize_host(ip);
    if host.is_empty() {
        return false;
    }
    open_url_safe(&format!("http://{host}/"))
}

pub fn open_folder(path: &Path) {
    if let Some(s) = path.to_str() {
        let _ = open_shell_target(s);
    }
}

fn open_shell_target(target: &str) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        use windows::core::PCWSTR;
        use windows::Win32::UI::Shell::ShellExecuteW;
        use windows::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;

        let op: Vec<u16> = "open\0".encode_utf16().collect();
        let file: Vec<u16> = std::ffi::OsStr::new(target)
            .encode_wide()
            .chain(std::iter::once(0))
            .collect();
        let h = unsafe {
            ShellExecuteW(None, PCWSTR(op.as_ptr()), PCWSTR(file.as_ptr()), PCWSTR::null(), PCWSTR::null(), SW_SHOWNORMAL)
        };
        return (h.0 as isize) > 32;
    }
    #[cfg(target_os = "macos")]
    {
        std::process::Command::new("open").arg(target).spawn().is_ok()
    }
    #[cfg(all(unix, not(target_os = "macos")))]
    {
        std::process::Command::new("xdg-open").arg(target).spawn().is_ok()
    }
}

#[cfg(windows)]
pub fn to_wide(s: &str) -> Vec<u16> {
    use std::os::windows::ffi::OsStrExt;
    std::ffi::OsStr::new(s)
        .encode_wide()
        .chain(std::iter::once(0))
        .collect()
}

/// RAII COM apartment guard — ensures COM objects declared after it drop BEFORE `CoUninitialize`.
#[cfg(windows)]
pub struct ComGuard {
    should_uninit: bool,
}

#[cfg(windows)]
impl ComGuard {
    pub fn init_mta() -> Self {
        use windows::Win32::System::Com::{CoInitializeEx, COINIT_MULTITHREADED};
        let hr = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
        Self { should_uninit: hr.0 == 0 || hr.0 == 1 }
    }
}

#[cfg(windows)]
impl Drop for ComGuard {
    fn drop(&mut self) {
        if self.should_uninit {
            unsafe { windows::Win32::System::Com::CoUninitialize() };
        }
    }
}

pub fn pc_hostname() -> String {
    let name = std::env::var("COMPUTERNAME")
        .or_else(|_| std::env::var("HOSTNAME"))
        .unwrap_or_else(|_| "Windows-PC".to_string());
    let clean = board_text(&name, MAX_PC_NAME_LEN);
    if clean.is_empty() { "Windows-PC".to_string() } else { clean }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_normalize_host() {
        assert_eq!(normalize_host("http://192.168.0.105/api"), "192.168.0.105");
        assert_eq!(normalize_host("https://cyd-desktop-hub.local/"), "cyd-desktop-hub.local");
        assert_eq!(normalize_host("my-board"), "my-board");
        assert_eq!(normalize_host("user@192.168.0.1"), "");
        assert_eq!(normalize_host("192.168.0.1:8080"), "");
        assert_eq!(normalize_host("evil.com"), "");
        assert_eq!(normalize_host("8.8.8.8"), "");
        assert_eq!(normalize_host("-bad.local"), "");
    }

    #[test]
    fn test_is_lan_ipv4() {
        assert!(is_lan_ipv4("192.168.1.5"));
        assert!(is_lan_ipv4("10.0.0.1"));
        assert!(is_lan_ipv4("172.16.5.9"));
        assert!(!is_lan_ipv4("0.0.0.0"));
        assert!(!is_lan_ipv4("127.0.0.1"));
        assert!(!is_lan_ipv4("169.254.1.1"));
        assert!(!is_lan_ipv4("224.0.0.1"));
        assert!(!is_lan_ipv4("240.0.0.1"));
        assert!(!is_lan_ipv4("8.8.8.8"));
    }

    #[test]
    fn test_board_text_utf8_bounds() {
        assert_eq!(board_text("  Hello 🎵Світ!  ", 10), "Hello Св");
        assert_eq!(board_text("Їжак Ґудзик", 8), "Їжак");
    }

    #[test]
    fn test_parse_iso_ts() {
        assert_eq!(parse_iso_ts("1970-01-01T00:00:00Z") as i64, 0);
        assert_eq!(parse_iso_ts("2022-06-22T00:00:00Z") as i64, 1655856000);
        assert_eq!(parse_iso_ts("2022-06-22T02:00:00+02:00") as i64, 1655856000);
        assert_eq!(parse_iso_ts("garbage") as i64, 0);
    }
}
