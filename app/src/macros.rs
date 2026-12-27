//! Hardened desktop shortcut & action runner for the CYD Macro Pad and Media screen.
//!
//! Anti-cheat & security invariants:
//! - Requires a system modifier (Ctrl/Alt/Win) PLUS at least one non-modifier key,
//!   OR exclusively standalone safe desktop keys (PrintScreen / F13-F24).
//!   Bare modifier keys (e.g. `ctrl` alone = crouch) are rejected.
//! - Blocks Ctrl+Alt+Del (including L/R modifier variants) and Win+R (Run dialog over LAN).
//! - Uses native CoreAudio COM for mute/mic_mute and LockWorkStation for L/R Win+L.
//! - Uses SendInput with KEYEVENTF_EXTENDEDKEY for extended virtual keys (no deprecated keybd_event).

use std::sync::Mutex;
use std::time::{Duration, Instant};

use crate::audio;
use crate::discord::DiscordLink;
use crate::utils::open_url_safe;

const MAX_COMBO_KEYS: usize = 4;
const HOTKEY_COOLDOWN: Duration = Duration::from_millis(250);

const VK_SHIFT: u16 = 0x10;
const VK_CTRL: u16 = 0x11;
const VK_ALT: u16 = 0x12;
const VK_LSHIFT: u16 = 0xA0;
const VK_RSHIFT: u16 = 0xA1;
const VK_LCTRL: u16 = 0xA2;
const VK_RCTRL: u16 = 0xA3;
const VK_LALT: u16 = 0xA4;
const VK_RALT: u16 = 0xA5;
const VK_LWIN: u16 = 0x5B;
const VK_RWIN: u16 = 0x5C;
const VK_DELETE: u16 = 0x2E;

static LAST_HOTKEY: Mutex<Option<Instant>> = Mutex::new(None);

fn lookup_vk(token: &str) -> Option<u16> {
    if token.len() == 1 {
        let b = token.as_bytes()[0];
        if b.is_ascii_lowercase() {
            return Some((b - b'a' + b'A') as u16);
        }
        if b.is_ascii_digit() {
            return Some(b as u16);
        }
    }
    if let Some(num) = token.strip_prefix('f') {
        if let Ok(n) = num.parse::<u16>() {
            if (1..=24).contains(&n) {
                return Some(0x6F + n);
            }
        }
    }
    Some(match token {
        "ctrl" | "control" => VK_CTRL,
        "lctrl" => VK_LCTRL,
        "rctrl" => VK_RCTRL,
        "shift" => VK_SHIFT,
        "lshift" => VK_LSHIFT,
        "rshift" => VK_RSHIFT,
        "alt" => VK_ALT,
        "lalt" => VK_LALT,
        "ralt" => VK_RALT,
        "win" | "lwin" | "super" => VK_LWIN,
        "rwin" => VK_RWIN,
        "tab" => 0x09,
        "enter" | "return" => 0x0D,
        "esc" | "escape" => 0x1B,
        "space" => 0x20,
        "pgup" | "pageup" => 0x21,
        "pgdn" | "pagedown" => 0x22,
        "end" => 0x23,
        "home" => 0x24,
        "left" => 0x25,
        "up" => 0x26,
        "right" => 0x27,
        "down" => 0x28,
        "prtsc" | "printscreen" => 0x2C,
        "ins" | "insert" => 0x2D,
        "del" | "delete" => VK_DELETE,
        "backspace" | "bs" => 0x08,
        ";" | "semicolon" => 0xBA,
        "=" | "equal" => 0xBB,
        "," | "comma" => 0xBC,
        "-" | "minus" => 0xBD,
        "." | "period" => 0xBE,
        "/" | "slash" => 0xBF,
        "`" | "grave" => 0xC0,
        "[" | "lbracket" => 0xDB,
        "\\" | "backslash" => 0xDC,
        "]" | "rbracket" => 0xDD,
        "'" | "quote" => 0xDE,
        _ => return None,
    })
}

fn is_sys_modifier(vk: u16) -> bool {
    matches!(vk, VK_CTRL | VK_LCTRL | VK_RCTRL | VK_ALT | VK_LALT | VK_RALT | VK_LWIN | VK_RWIN)
}

fn is_any_modifier(vk: u16) -> bool {
    is_sys_modifier(vk) || matches!(vk, VK_SHIFT | VK_LSHIFT | VK_RSHIFT)
}

fn is_standalone_safe(vk: u16) -> bool {
    vk == 0x2C || (0x7C..=0x87).contains(&vk) // PrintScreen or F13-F24
}

fn is_ctrl(vk: u16) -> bool {
    matches!(vk, VK_CTRL | VK_LCTRL | VK_RCTRL)
}

fn is_alt(vk: u16) -> bool {
    matches!(vk, VK_ALT | VK_LALT | VK_RALT)
}

fn is_win(vk: u16) -> bool {
    matches!(vk, VK_LWIN | VK_RWIN)
}

#[cfg(windows)]
fn is_extended_vk(vk: u16) -> bool {
    matches!(
        vk,
        VK_LWIN | VK_RWIN | VK_RCTRL | VK_RALT | 0x21..=0x28 | 0x2C | 0x2D | VK_DELETE
    )
}

pub fn parse_hotkey(spec: &str) -> Vec<u16> {
    let parts: Vec<String> = spec
        .split('+')
        .map(|p| p.trim().to_ascii_lowercase())
        .filter(|p| !p.is_empty())
        .collect();
    if parts.is_empty() || parts.len() > MAX_COMBO_KEYS {
        return Vec::new();
    }
    let mut vks = Vec::with_capacity(parts.len());
    for p in parts {
        let Some(vk) = lookup_vk(&p) else { return Vec::new() };
        if !vks.contains(&vk) {
            vks.push(vk);
        }
    }
    // Block Ctrl+Alt+Del (all L/R modifier variants)
    if vks.iter().any(|&v| is_ctrl(v)) && vks.iter().any(|&v| is_alt(v)) && vks.contains(&VK_DELETE) {
        return Vec::new();
    }
    // Block Win+R (Run dialog) regardless of extra modifier variants (e.g. lwin+rwin+r)
    if vks.iter().any(|&v| is_win(v)) && vks.contains(&(b'R' as u16)) {
        return Vec::new();
    }
    let has_sys_mod = vks.iter().any(|&v| is_sys_modifier(v));
    let has_non_mod = vks.iter().any(|&v| !is_any_modifier(v));
    let all_standalone_safe = vks.iter().all(|&v| is_standalone_safe(v));

    if (has_sys_mod && has_non_mod) || all_standalone_safe {
        vks
    } else {
        Vec::new()
    }
}

pub fn send_vks(vks: &[u16]) -> bool {
    if vks.is_empty() {
        return false;
    }
    #[cfg(windows)]
    {
        use windows::Win32::UI::Input::KeyboardAndMouse::{
            MapVirtualKeyW, SendInput, INPUT, INPUT_0, INPUT_KEYBOARD, KEYBDINPUT, KEYEVENTF_EXTENDEDKEY,
            KEYEVENTF_KEYUP, MAP_VIRTUAL_KEY_TYPE, VIRTUAL_KEY,
        };
        let key = |&vk: &u16, up: bool| {
            let mut flags = if up { KEYEVENTF_KEYUP } else { Default::default() };
            if is_extended_vk(vk) {
                flags |= KEYEVENTF_EXTENDEDKEY;
            }
            let scan = unsafe { MapVirtualKeyW(vk as u32, MAP_VIRTUAL_KEY_TYPE(0)) } as u16;
            let ki = KEYBDINPUT { wVk: VIRTUAL_KEY(vk), wScan: scan, dwFlags: flags, time: 0, dwExtraInfo: 0 };
            INPUT { r#type: INPUT_KEYBOARD, Anonymous: INPUT_0 { ki } }
        };
        let downs: Vec<INPUT> = vks.iter().map(|vk| key(vk, false)).collect();
        let ups: Vec<INPUT> = vks.iter().rev().map(|vk| key(vk, true)).collect();
        let sz = std::mem::size_of::<INPUT>() as i32;
        let s1 = unsafe { SendInput(&downs, sz) } as usize;
        std::thread::sleep(Duration::from_millis(15));
        let s2 = unsafe { SendInput(&ups, sz) } as usize;
        return s1 == downs.len() && s2 == ups.len();
    }
    #[cfg(not(windows))]
    {
        false
    }
}

fn send_hotkey(vks: &[u16]) -> bool {
    if vks.is_empty() {
        return false;
    }
    let now = Instant::now();
    {
        let mut guard = LAST_HOTKEY.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(prev) = *guard {
            if now.duration_since(prev) < HOTKEY_COOLDOWN {
                return false;
            }
        }
        *guard = Some(now);
    }
    // Windows ignores synthetic Win+L; call LockWorkStation directly (for any Win+L variant).
    if vks.iter().any(|&v| is_win(v)) && vks.contains(&(b'L' as u16)) {
        #[cfg(windows)]
        {
            return unsafe { windows::Win32::System::Shutdown::LockWorkStation() }.is_ok();
        }
        #[cfg(not(windows))]
        {
            return false;
        }
    }
    send_vks(vks)
}

pub fn execute_media_cmd(cmd: &str) -> bool {
    if cmd == "mute" && audio::toggle_audio_mute() {
        log::info!("media command via CoreAudio: mute");
        return true;
    }
    let vk = match cmd {
        "play_pause" => 0xB3, // VK_MEDIA_PLAY_PAUSE
        "next" => 0xB0,       // VK_MEDIA_NEXT_TRACK
        "prev" => 0xB1,       // VK_MEDIA_PREV_TRACK
        "mute" => 0xAD,       // VK_VOLUME_MUTE
        "vol_down" => 0xAE,   // VK_VOLUME_DOWN
        "vol_up" => 0xAF,     // VK_VOLUME_UP
        _ => return false,
    };
    let ok = send_vks(&[vk]);
    if ok {
        log::info!("media command executed: {cmd}");
    }
    ok
}

/// What the board accepts (validMacroAction() in firmware/main/net_portal.cpp) and this PC can run.
pub fn valid_action(action: &str) -> bool {
    if action.len() > 47 {
        return false; // the board stores 47 bytes
    }
    if let Some(keys) = action.strip_prefix("hotkey:") {
        return !parse_hotkey(keys).is_empty();
    }
    matches!(action, "" | "sys:mic_mute" | "discord:mute" | "discord:deafen")
        || ["media:", "url:https://", "url:http://"].iter().any(|p| action.strip_prefix(p).is_some_and(|rest| !rest.is_empty()))
}

fn is_discord_exe(path: &str) -> bool {
    let name = path.rsplit(['\\', '/']).next().unwrap_or("").to_ascii_lowercase();
    matches!(name.as_str(), "discord.exe" | "discordptb.exe" | "discordcanary.exe" | "vesktop.exe")
}

#[cfg(windows)]
fn discord_is_foreground() -> bool {
    use windows::core::PWSTR;
    use windows::Win32::Foundation::CloseHandle;
    use windows::Win32::System::Threading::{
        OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_WIN32, PROCESS_QUERY_LIMITED_INFORMATION,
    };
    use windows::Win32::UI::WindowsAndMessaging::{GetForegroundWindow, GetWindowThreadProcessId};
    let mut buf = [0u16; 1024];
    let mut len = buf.len() as u32;
    unsafe {
        let mut pid = 0u32;
        GetWindowThreadProcessId(GetForegroundWindow(), Some(&mut pid));
        if pid == 0 {
            return false;
        }
        let Ok(h) = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid) else { return false };
        let ok = QueryFullProcessImageNameW(h, PROCESS_NAME_WIN32, PWSTR(buf.as_mut_ptr()), &mut len).is_ok();
        let _ = CloseHandle(h);
        ok && is_discord_exe(&String::from_utf16_lossy(&buf[..len as usize]))
    }
}

#[cfg(not(windows))]
fn discord_is_foreground() -> bool {
    false
}

pub fn execute_action(action: &str, discord: &DiscordLink) -> bool {
    let act = action.trim();
    if act.is_empty() {
        return false;
    }
    if let Some(sub) = act.strip_prefix("media:") {
        return execute_media_cmd(sub);
    }
    if act == "sys:mic_mute" {
        let ok = audio::toggle_mic_mute();
        log::info!("macro mic_mute -> {ok}");
        return ok;
    }
    if let Some(sub) = act.strip_prefix("discord:") {
        if sub == "mute" || sub == "deafen" {
            if discord.toggle(sub) {
                log::info!("macro discord:{sub} via RPC");
                return true;
            }
            // Without RPC only Discord's own window understands these keys: in a browser
            // Ctrl+Shift+D bookmarks all tabs, so never type them into another program.
            if !discord_is_foreground() {
                log::warn!("macro discord:{sub} skipped: Discord is not connected in the app and its window is not active");
                return false;
            }
            let fallback = if sub == "mute" { "ctrl+shift+m" } else { "ctrl+shift+d" };
            let vks = parse_hotkey(fallback);
            let ok = send_hotkey(&vks);
            log::info!("macro discord:{sub} fallback ({fallback}) -> {ok}");
            return ok;
        }
        return false;
    }
    if let Some(url) = act.strip_prefix("url:") {
        let ok = open_url_safe(url);
        log::info!("macro url -> {ok}");
        return ok;
    }
    if let Some(spec) = act.strip_prefix("hotkey:") {
        let vks = parse_hotkey(spec);
        if vks.is_empty() {
            log::warn!("rejected invalid/unsafe hotkey: {spec:?}");
            return false;
        }
        let ok = send_hotkey(&vks);
        log::info!("macro hotkey '{spec}' -> {ok}");
        return ok;
    }
    false
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_valid_action() {
        for ok in ["", "sys:mic_mute", "media:mute", "hotkey:ctrl+shift+m", "url:https://example.com"] {
            assert!(valid_action(ok), "{ok}");
        }
        for bad in ["ctrl+m", "hotkey:", "hotkey:ctrl+nokey", "url:ftp://x", "media:", "sys:format"] {
            assert!(!valid_action(bad), "{bad}");
        }
    }

    #[test]
    fn test_discord_keys_only_go_to_discord() {
        assert!(is_discord_exe(r"C:\Users\me\AppData\Local\Discord\app-1.0.9\Discord.exe"));
        assert!(is_discord_exe("DiscordCanary.exe"));
        for other in [r"C:\Program Files\Google\Chrome\Application\chrome.exe", r"C:\Discord\notes.exe", ""] {
            assert!(!is_discord_exe(other), "{other}");
        }
        // No Discord on a test machine: the macro must not press anything.
        let cfg = crate::config::SharedConfig::load_from(std::env::temp_dir().join("cyd_no_such_config.json"));
        let link = DiscordLink::new(cfg, std::sync::Arc::new(|| {}));
        assert!(!execute_action("discord:deafen", &link));
        assert!(LAST_HOTKEY.lock().unwrap().is_none());
    }

    #[test]
    fn test_parse_hotkey_security_and_anticheat() {
        // Valid desktop shortcuts
        assert_eq!(parse_hotkey("ctrl+shift+m"), vec![0x11, 0x10, b'M' as u16]);
        assert_eq!(parse_hotkey("win+l"), vec![0x5B, b'L' as u16]);
        assert_eq!(parse_hotkey("rwin+l"), vec![0x5C, b'L' as u16]);
        assert_eq!(parse_hotkey("prtsc"), vec![0x2C]);
        assert_eq!(parse_hotkey("f13"), vec![0x7C]);

        // Rejected: bare modifiers & single-key game inputs
        assert!(parse_hotkey("ctrl").is_empty());
        assert!(parse_hotkey("ctrl+shift").is_empty());
        assert!(parse_hotkey("w").is_empty());
        assert!(parse_hotkey("shift+w").is_empty());

        // Rejected: Ctrl+Alt+Del (all modifier variants) and Win+R
        assert!(parse_hotkey("ctrl+alt+del").is_empty());
        assert!(parse_hotkey("lctrl+lalt+delete").is_empty());
        assert!(parse_hotkey("rctrl+ralt+del").is_empty());
        assert!(parse_hotkey("win+r").is_empty());
        assert!(parse_hotkey("rwin+r").is_empty());
    }
}
