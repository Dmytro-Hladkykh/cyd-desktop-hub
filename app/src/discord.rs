//! Optional Discord local IPC (`\\.\pipe\discord-ipc-0..9`) for Dock mute/deafen sync.
//! Stays completely idle (0 pipes opened) when Discord credentials are not configured.
#![cfg_attr(not(windows), allow(dead_code))]

use std::collections::VecDeque;
use std::io::Read;
#[cfg(windows)]
use std::io::Write;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::Duration;
#[cfg(windows)]
use std::time::{Instant, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
#[cfg(any(windows, test))]
use serde_json::json;
use serde_json::Value;

use crate::config::SharedConfig;
#[cfg(windows)]
use crate::utils::USER_AGENT;

#[cfg(windows)]
const OP_HANDSHAKE: u32 = 0;
#[cfg(any(windows, test))]
const OP_FRAME: u32 = 1;
#[cfg(windows)]
const OP_CLOSE: u32 = 2;
#[cfg(windows)]
const OP_PING: u32 = 3;
#[cfg(windows)]
const OP_PONG: u32 = 4;

const MAX_FRAME_LEN: usize = 1 << 20; // 1 MiB cap against corrupted pipe headers
#[cfg(windows)]
const TOKEN_URL: &str = "https://discord.com/api/oauth2/token";
#[cfg(windows)]
const REDIRECT_URI: &str = "http://localhost";
const RECONNECT_SEC: u64 = 5;
#[cfg(windows)]
const HANDSHAKE_TIMEOUT_SEC: u64 = 5;
#[cfg(windows)]
const AUTHORIZE_TIMEOUT_SEC: u64 = 120;
#[cfg(windows)]
const REFRESH_EARLY_SEC: i64 = 3600; // refresh 1h before expiry

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DiscordCmd {
    Mute,
    Deafen,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct DiscordSnapshot {
    pub status: String, // off | no_discord | need_auth | authorizing | ok | error
    pub error: String,
    pub mute: Option<bool>,
    pub deaf: Option<bool>,
}

impl Default for DiscordSnapshot {
    fn default() -> Self {
        Self {
            status: "off".to_string(),
            error: String::new(),
            mute: None,
            deaf: None,
        }
    }
}

/// Pure-Rust Discord IPC framing helpers (little-endian `[op: u32][len: u32][json]`).
pub fn encode_frame(op: u32, payload: &Value) -> std::io::Result<Vec<u8>> {
    let data = serde_json::to_vec(payload)
        .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;
    let mut out = Vec::with_capacity(8 + data.len());
    out.extend_from_slice(&op.to_le_bytes());
    out.extend_from_slice(&(data.len() as u32).to_le_bytes());
    out.extend_from_slice(&data);
    Ok(out)
}

pub fn decode_frame<R: Read>(reader: &mut R) -> std::io::Result<(u32, Value)> {
    let mut hdr = [0u8; 8];
    reader.read_exact(&mut hdr)?;
    let op = u32::from_le_bytes(hdr[0..4].try_into().unwrap());
    let len = u32::from_le_bytes(hdr[4..8].try_into().unwrap()) as usize;
    if len > MAX_FRAME_LEN {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            format!("Discord IPC frame too large ({len} bytes)"),
        ));
    }
    let mut buf = vec![0u8; len];
    reader.read_exact(&mut buf)?;
    let val: Value = serde_json::from_slice(&buf)
        .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;
    if !val.is_object() {
        return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "non-object Discord frame"));
    }
    Ok((op, val))
}

#[cfg(windows)]
mod win_pipe {
    use super::*;
    use std::fs::{File, OpenOptions};
    use std::os::windows::io::AsRawHandle;
    use windows::Win32::Foundation::HANDLE;
    use windows::Win32::System::Pipes::PeekNamedPipe;

    pub struct DiscordPipe {
        file: File,
    }

    impl DiscordPipe {
        pub fn connect() -> std::io::Result<Self> {
            // shortcut: scans Windows discord-ipc-0..9 pipes only
            for n in 0..10 {
                let path = format!(r"\\.\pipe\discord-ipc-{n}");
                if let Ok(file) = OpenOptions::new().read(true).write(true).open(&path) {
                    return Ok(Self { file });
                }
            }
            Err(std::io::Error::new(std::io::ErrorKind::NotFound, "Discord is not running"))
        }

        pub fn send(&mut self, op: u32, payload: &Value) -> std::io::Result<()> {
            let bytes = encode_frame(op, payload)?;
            self.file.write_all(&bytes)?;
            self.file.flush()
        }

        pub fn available(&self) -> std::io::Result<u32> {
            let mut avail = 0u32;
            let h = HANDLE(self.file.as_raw_handle());
            unsafe { PeekNamedPipe(h, None, 0, None, Some(&mut avail), None) }
                .map_err(|e| std::io::Error::new(std::io::ErrorKind::BrokenPipe, e.to_string()))?;
            Ok(avail)
        }

        pub fn recv(&mut self) -> std::io::Result<(u32, Value)> {
            decode_frame(&mut self.file)
        }
    }
}

struct SharedState {
    snap: DiscordSnapshot,
    cmds: VecDeque<DiscordCmd>,
    auth_requested: bool,
    reset: bool,
}

#[derive(Clone)]
pub struct DiscordLink {
    cfg: SharedConfig,
    state: Arc<Mutex<SharedState>>,
    wake: Arc<Condvar>,
    stop: Arc<AtomicBool>,
    on_change: Arc<dyn Fn() + Send + Sync>,
}

impl DiscordLink {
    pub fn new(cfg: SharedConfig, on_change: Arc<dyn Fn() + Send + Sync>) -> Self {
        Self {
            cfg,
            state: Arc::new(Mutex::new(SharedState {
                snap: DiscordSnapshot::default(),
                cmds: VecDeque::new(),
                auth_requested: false,
                reset: false,
            })),
            wake: Arc::new(Condvar::new()),
            stop: Arc::new(AtomicBool::new(false)),
            on_change,
        }
    }

    pub fn snapshot(&self) -> DiscordSnapshot {
        self.state.lock().unwrap_or_else(|e| e.into_inner()).snap.clone()
    }

    pub fn wire_state(&self) -> Option<(bool, bool)> {
        let g = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if g.snap.status == "ok" {
            Some((g.snap.mute?, g.snap.deaf.unwrap_or(false)))
        } else {
            None
        }
    }

    pub fn request_auth(&self, client_id: String, client_secret: String) {
        self.cfg.update_and_save(|c| {
            c.discord_id = client_id;
            c.discord_secret = client_secret;
            c.discord_token.clear();
            c.discord_refresh.clear();
            c.discord_expires = 0;
        });
        let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
        g.auth_requested = true;
        g.reset = true;
        self.wake.notify_all();
    }

    pub fn disconnect(&self) {
        self.cfg.update_and_save(|c| {
            c.discord_id.clear();
            c.discord_secret.clear();
            c.discord_token.clear();
            c.discord_refresh.clear();
            c.discord_expires = 0;
        });
        {
            let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
            g.auth_requested = false;
            g.cmds.clear();
            g.reset = true;
            g.snap = DiscordSnapshot::default();
        }
        self.wake.notify_all();
        (self.on_change)();
    }

    pub fn toggle(&self, what: &str) -> bool {
        let cmd = if what == "deafen" { DiscordCmd::Deafen } else { DiscordCmd::Mute };
        let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if g.snap.status != "ok" {
            return false;
        }
        g.cmds.push_back(cmd);
        self.wake.notify_all();
        true
    }

    pub fn stop(&self) {
        self.stop.store(true, Ordering::Relaxed);
        let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
        g.reset = true;
        self.wake.notify_all();
    }

    pub fn start(&self) -> std::thread::JoinHandle<()> {
        let me = self.clone();
        std::thread::Builder::new()
            .name("discord".into())
            .spawn(move || me.run_loop())
            .expect("spawn discord thread")
    }

    #[cfg(windows)]
    fn set_status(&self, status: &str, error: &str) {
        let changed = {
            let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
            let ch = g.snap.status != status || g.snap.error != error;
            g.snap.status = status.to_string();
            g.snap.error = error.to_string();
            if status != "ok" {
                g.snap.mute = None;
                g.snap.deaf = None;
            }
            ch
        };
        if changed {
            if error.is_empty() {
                log::info!("discord: {status}");
            } else {
                log::info!("discord: {status} ({error})");
            }
            (self.on_change)();
        }
    }

    #[cfg(windows)]
    fn update_voice(&self, data: &Value) {
        let Some(obj) = data.as_object() else { return };
        let changed = {
            let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
            let old = (g.snap.mute, g.snap.deaf);
            if let Some(m) = obj.get("mute").and_then(|v| v.as_bool()) {
                g.snap.mute = Some(m);
            }
            if let Some(d) = obj.get("deaf").and_then(|v| v.as_bool()) {
                g.snap.deaf = Some(d);
            }
            (g.snap.mute, g.snap.deaf) != old
        };
        if changed {
            (self.on_change)();
        }
    }

    fn wait_reset(&self, dur: Duration) {
        let g = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if g.reset || self.stop.load(Ordering::Relaxed) {
            return;
        }
        let _ = self.wake.wait_timeout(g, dur);
    }

    #[cfg(windows)]
    fn is_reset_or_stopped(&self) -> bool {
        self.stop.load(Ordering::Relaxed) || self.state.lock().unwrap_or_else(|e| e.into_inner()).reset
    }

    #[cfg(not(windows))]
    fn run_loop(&self) {
        while !self.stop.load(Ordering::Relaxed) {
            self.wait_reset(Duration::from_secs(RECONNECT_SEC));
            let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
            g.reset = false;
        }
    }

    #[cfg(windows)]
    fn run_loop(&self) {
        let http = ureq::AgentBuilder::new()
            .timeout_connect(Duration::from_secs(5))
            .timeout_read(Duration::from_secs(10))
            .user_agent(USER_AGENT)
            .build();

        while !self.stop.load(Ordering::Relaxed) {
            {
                let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
                g.reset = false;
            }
            let c = self.cfg.snapshot();
            if !c.discord_configured() {
                self.set_status("off", "");
                self.wait_reset(Duration::from_secs(RECONNECT_SEC));
                continue;
            }
            let has_auth_req = self.state.lock().unwrap_or_else(|e| e.into_inner()).auth_requested;
            if c.discord_token.is_empty() && c.discord_refresh.is_empty() && !has_auth_req {
                self.set_status("need_auth", "");
                self.wait_reset(Duration::from_secs(RECONNECT_SEC));
                continue;
            }
            match self.run_session(&http) {
                Ok(()) => {}
                Err(e) => {
                    if e.contains("Discord is not running") {
                        self.set_status("no_discord", "");
                    } else {
                        self.set_status("error", &e);
                    }
                }
            }
            if !self.stop.load(Ordering::Relaxed) {
                self.wait_reset(Duration::from_secs(RECONNECT_SEC));
            }
        }
    }

    #[cfg(windows)]
    fn rpc_call(
        &self,
        pipe: &mut win_pipe::DiscordPipe,
        cmd: &str,
        args: Value,
        evt: Option<&str>,
        timeout_sec: u64,
    ) -> Result<Value, String> {
        let nonce = uuid::Uuid::new_v4().to_string();
        let mut msg = json!({ "cmd": cmd, "args": args, "nonce": nonce });
        if let Some(ev) = evt {
            msg["evt"] = json!(ev);
        }
        pipe.send(OP_FRAME, &msg).map_err(|e| e.to_string())?;
        let deadline = Instant::now() + Duration::from_secs(timeout_sec);
        while Instant::now() < deadline && !self.is_reset_or_stopped() {
            if pipe.available().map_err(|e| e.to_string())? == 0 {
                std::thread::sleep(Duration::from_millis(50));
                continue;
            }
            let (op, data) = pipe.recv().map_err(|e| e.to_string())?;
            if op == OP_CLOSE {
                let m = data.get("message").and_then(|v| v.as_str()).unwrap_or("closed");
                return Err(format!("Discord closed connection: {m}"));
            }
            if op == OP_PING {
                let _ = pipe.send(OP_PONG, &data);
                continue;
            }
            if data.get("nonce").and_then(|v| v.as_str()) == Some(nonce.as_str()) {
                if data.get("evt").and_then(|v| v.as_str()) == Some("ERROR") {
                    let m = data
                        .get("data")
                        .and_then(|d| d.get("message"))
                        .and_then(|v| v.as_str())
                        .unwrap_or("error");
                    return Err(format!("{cmd}: {m}"));
                }
                return Ok(data.get("data").cloned().unwrap_or_else(|| json!({})));
            }
            self.dispatch(&data);
        }
        Err(format!("{cmd} timed out"))
    }

    #[cfg(windows)]
    fn dispatch(&self, data: &Value) {
        if data.get("cmd").and_then(|v| v.as_str()) == Some("DISPATCH")
            && data.get("evt").and_then(|v| v.as_str()) == Some("VOICE_SETTINGS_UPDATE")
        {
            if let Some(d) = data.get("data") {
                self.update_voice(d);
            }
        }
    }

    #[cfg(windows)]
    fn token_request(&self, http: &ureq::Agent, form: &[(&str, &str)]) -> Result<String, String> {
        let c = self.cfg.snapshot();
        let mut params: Vec<(&str, &str)> = form.to_vec();
        params.push(("client_id", &c.discord_id));
        params.push(("client_secret", &c.discord_secret));

        let resp = http.post(TOKEN_URL).send_form(&params);
        let tok: Value = match resp {
            Ok(r) => r.into_json().map_err(|e| e.to_string())?,
            Err(ureq::Error::Status(code, r)) => {
                let body: Value = r.into_json().unwrap_or_default();
                let why = body
                    .get("error_description")
                    .or_else(|| body.get("error"))
                    .and_then(|v| v.as_str())
                    .map(|s| s.to_string())
                    .unwrap_or_else(|| code.to_string());
                return Err(format!("token exchange failed ({code}): {why}"));
            }
            Err(e) => return Err(format!("token request failed: {e}")),
        };
        let access = tok
            .get("access_token")
            .and_then(|v| v.as_str())
            .ok_or_else(|| "missing access_token".to_string())?
            .to_string();
        let new_refresh = tok.get("refresh_token").and_then(|v| v.as_str()).unwrap_or("");
        let expires_in = tok.get("expires_in").and_then(|v| v.as_i64()).unwrap_or(0);
        let now = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0);
        self.cfg.update_and_save(|cfg| {
            cfg.discord_token = access.clone();
            // Preserve existing refresh_token if Discord omits it during refresh
            if !new_refresh.is_empty() {
                cfg.discord_refresh = new_refresh.to_string();
            }
            cfg.discord_expires = now + expires_in;
        });
        Ok(access)
    }

    #[cfg(windows)]
    fn access_token(&self, http: &ureq::Agent, pipe: &mut win_pipe::DiscordPipe) -> Result<String, String> {
        let c = self.cfg.snapshot();
        let now = SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0);
        if !c.discord_token.is_empty() && now < c.discord_expires - REFRESH_EARLY_SEC {
            return Ok(c.discord_token);
        }
        if !c.discord_refresh.is_empty() {
            match self.token_request(http, &[("grant_type", "refresh_token"), ("refresh_token", &c.discord_refresh)]) {
                Ok(t) => return Ok(t),
                Err(e) => {
                    log::info!("discord token refresh failed: {e}");
                    // Clear revoked/invalid refresh token so run_loop does not hammer Discord OAuth every 5s.
                    if e.contains("400") || e.contains("401") || e.contains("403") {
                        self.cfg.update_and_save(|cfg| {
                            cfg.discord_token.clear();
                            cfg.discord_refresh.clear();
                            cfg.discord_expires = 0;
                        });
                    }
                }
            }
        }
        let want_auth = {
            let mut g = self.state.lock().unwrap_or_else(|e| e.into_inner());
            let w = g.auth_requested;
            g.auth_requested = false;
            w
        };
        if !want_auth {
            self.set_status("need_auth", "");
            return Ok(String::new());
        }
        self.set_status("authorizing", "");
        let data = self.rpc_call(
            pipe,
            "AUTHORIZE",
            json!({ "client_id": c.discord_id, "scopes": ["rpc", "rpc.voice.read", "rpc.voice.write"] }),
            None,
            AUTHORIZE_TIMEOUT_SEC,
        )?;
        let code = data
            .get("code")
            .and_then(|v| v.as_str())
            .ok_or_else(|| "missing OAuth code".to_string())?;
        self.token_request(
            http,
            &[("grant_type", "authorization_code"), ("code", code), ("redirect_uri", REDIRECT_URI)],
        )
    }

    #[cfg(windows)]
    fn run_session(&self, http: &ureq::Agent) -> Result<(), String> {
        // Drain stale commands from any previous session
        self.state.lock().unwrap_or_else(|e| e.into_inner()).cmds.clear();

        let mut pipe = win_pipe::DiscordPipe::connect().map_err(|e| e.to_string())?;
        let cid = self.cfg.snapshot().discord_id;
        pipe.send(OP_HANDSHAKE, &json!({ "v": 1, "client_id": cid }))
            .map_err(|e| e.to_string())?;

        // Non-blocking handshake wait with 5s timeout respecting stop/reset
        let hs_deadline = Instant::now() + Duration::from_secs(HANDSHAKE_TIMEOUT_SEC);
        loop {
            if self.is_reset_or_stopped() {
                return Ok(());
            }
            if Instant::now() >= hs_deadline {
                return Err("handshake timed out".to_string());
            }
            if pipe.available().map_err(|e| e.to_string())? > 0 {
                let (op, data) = pipe.recv().map_err(|e| e.to_string())?;
                if op == OP_CLOSE {
                    let m = data.get("message").and_then(|v| v.as_str()).unwrap_or("handshake refused");
                    return Err(m.to_string());
                }
                break;
            }
            std::thread::sleep(Duration::from_millis(50));
        }

        let token = self.access_token(http, &mut pipe)?;
        if token.is_empty() {
            // Return immediately so pipe closes BEFORE run_loop sleeps (no double wait)
            return Ok(());
        }

        if let Err(e) = self.rpc_call(&mut pipe, "AUTHENTICATE", json!({ "access_token": token }), None, 10) {
            self.cfg.update_and_save(|c| {
                c.discord_token.clear();
                c.discord_expires = 0;
            });
            return Err(e);
        }

        let voice = self.rpc_call(&mut pipe, "GET_VOICE_SETTINGS", json!({}), None, 10)?;
        self.update_voice(&voice);
        self.rpc_call(&mut pipe, "SUBSCRIBE", json!({}), Some("VOICE_SETTINGS_UPDATE"), 10)?;
        self.set_status("ok", "");

        while !self.is_reset_or_stopped() {
            let next_cmd = self.state.lock().unwrap_or_else(|e| e.into_inner()).cmds.pop_front();
            if let Some(cmd) = next_cmd {
                // Compute flipped state right before RPC call (fixes rapid double-tap race)
                let args = {
                    let g = self.state.lock().unwrap_or_else(|e| e.into_inner());
                    match cmd {
                        DiscordCmd::Mute => json!({ "mute": !g.snap.mute.unwrap_or(false) }),
                        DiscordCmd::Deafen => json!({ "deaf": !g.snap.deaf.unwrap_or(false) }),
                    }
                };
                let res = self.rpc_call(&mut pipe, "SET_VOICE_SETTINGS", args, None, 10)?;
                self.update_voice(&res);
                continue;
            }
            if pipe.available().map_err(|e| e.to_string())? > 0 {
                let (op, data) = pipe.recv().map_err(|e| e.to_string())?;
                if op == OP_CLOSE {
                    return Err("Discord closed the connection".to_string());
                }
                if op == OP_PING {
                    let _ = pipe.send(OP_PONG, &data);
                } else {
                    self.dispatch(&data);
                }
            } else {
                let g = self.state.lock().unwrap_or_else(|e| e.into_inner());
                if g.cmds.is_empty() && !g.reset && !self.stop.load(Ordering::Relaxed) {
                    let _ = self.wake.wait_timeout(g, Duration::from_millis(50));
                }
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_ipc_framing_roundtrip_and_cap() {
        let payload = json!({"cmd": "PING", "v": 1});
        let bytes = encode_frame(OP_FRAME, &payload).unwrap();
        let (op, dec) = decode_frame(&mut &bytes[..]).unwrap();
        assert_eq!(op, OP_FRAME);
        assert_eq!(dec["v"], 1);

        // Reject oversized header (>1 MiB)
        let mut bad = Vec::new();
        bad.extend_from_slice(&OP_FRAME.to_le_bytes());
        bad.extend_from_slice(&((MAX_FRAME_LEN as u32) + 1).to_le_bytes());
        assert!(decode_frame(&mut &bad[..]).is_err());

        // Reject non-object JSON
        let non_obj = encode_frame(OP_FRAME, &json!([1, 2, 3])).unwrap();
        assert!(decode_frame(&mut &non_obj[..]).is_err());
    }
}
