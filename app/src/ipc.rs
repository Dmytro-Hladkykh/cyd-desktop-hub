//! Authenticated localhost IPC between the headless tray daemon and the on-demand `--ui` process.

use std::io::{BufRead, BufReader, Read, Write};
use std::net::{Shutdown, TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc::{self, Receiver};
use std::sync::{Arc, Mutex};
use std::thread::JoinHandle;
use std::time::Duration;

use base64::engine::general_purpose::STANDARD as B64;
use base64::Engine;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};

use crate::agent::{Agent, AgentSnapshot};
use crate::autostart;
use crate::i18n::{current_lang, Lang};
use crate::protocol_gen::BoardSettings;
use crate::updater::UpdateSnapshot;

const MAX_AUTH_LINE: usize = 512;
const MAX_IPC_LINE: usize = 256 * 1024;
const STATE_PUSH_MS: u64 = 1000;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct UiSnapshot {
    pub agent: AgentSnapshot,
    pub paired: bool,
    pub autostart: bool,
    pub lang: String,
    pub riot_region: String,
    pub riot_name: String,
    pub riot_tag: String,
    pub has_henrik_key: bool,
    pub discord_id: String,
    pub discord_secret: String,
    pub discord_configured: bool,
    pub eco_sn: String,
    pub has_eco_keys: bool,
    pub slideshow: bool,
    pub slide_secs: i64,
    pub board_variant: String,
    pub updates: UpdateSnapshot,
}

impl UiSnapshot {
    pub fn from_agent(agent: &Agent) -> Self {
        let cfg = agent.cfg.snapshot();
        let autostart = autostart::is_enabled();
        Self {
            agent: agent.snapshot(),
            paired: cfg.paired(),
            autostart,
            lang: if current_lang() == Lang::Uk { "uk" } else { "en" }.into(),
            riot_region: cfg.riot_region.clone(),
            riot_name: cfg.riot_name.clone(),
            riot_tag: cfg.riot_tag.clone(),
            has_henrik_key: !cfg.henrik_key.is_empty(),
            discord_id: cfg.discord_id.clone(),
            discord_secret: cfg.discord_secret.clone(),
            discord_configured: cfg.discord_configured(),
            eco_sn: cfg.eco_sn.clone(),
            has_eco_keys: cfg.ecoflow_configured(),
            slideshow: cfg.slideshow,
            slide_secs: cfg.slide_secs,
            board_variant: cfg.board_variant.clone(),
            updates: agent.updater.snapshot(),
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub enum DaemonEvent {
    State(Box<UiSnapshot>),
    Focus { pairing: bool },
    QuitRequested,
    SettingsPushed { ok: bool },
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub enum UiCmd {
    SetAutostart(bool),
    SetBoard { ip: String, token: String, id: String },
    PushSettings { settings: Box<BoardSettings>, preview: bool, notify: bool },
    PushMacroIcon { slot: u8, rgb565_b64: Option<String> },
    SetLang(String),
    RefreshAllFeeds,
    TriggerTouchCal,
    SaveRiotConfig { region: String, name: String, tag: String, key: String },
    ClearRiotKey,
    SetLiveEnabled(bool),
    SetSlideshow { on: bool, secs: i64 },
    DiscordAuth { id: String, secret: String },
    DiscordDisconnect,
    SaveEcoflow { access: String, secret: String, sn: String },
    ClearEcoflow,
    SetEcoflowScreen(bool),
    CheckUpdates,
    UpdateApp,
    UpdateFirmware { variant: String },
    SetBoardVariant(String),
    QuitDaemon,
}

struct ClientSlot {
    id: u64,
    stream: TcpStream,
}

pub struct IpcServer {
    port: u16,
    token: String,
    client: Arc<Mutex<Option<ClientSlot>>>,
    stop: Arc<AtomicBool>,
    handle: Mutex<Option<JoinHandle<()>>>,
}

impl IpcServer {
    pub fn start<F>(agent: Agent, on_quit: F) -> std::io::Result<Self>
    where
        F: Fn() + Send + Sync + 'static,
    {
        let listener = TcpListener::bind(("127.0.0.1", 0))?;
        let port = listener.local_addr()?.port();
        let token = uuid::Uuid::new_v4().simple().to_string();
        let client: Arc<Mutex<Option<ClientSlot>>> = Arc::new(Mutex::new(None));
        let stop = Arc::new(AtomicBool::new(false));
        let next_id = Arc::new(AtomicU64::new(1));
        let on_quit: Arc<dyn Fn() + Send + Sync> = Arc::new(on_quit);

        let token_c = token.clone();
        let client_c = client.clone();
        let stop_c = stop.clone();

        let handle = std::thread::Builder::new()
            .name("ipc-accept".into())
            .spawn(move || {
                for incoming in listener.incoming() {
                    if stop_c.load(Ordering::Acquire) {
                        break;
                    }
                    let Ok(stream) = incoming else { continue };
                    let _ = stream.set_nodelay(true);
                    let id = next_id.fetch_add(1, Ordering::Relaxed);
                    let ag = agent.clone();
                    let tok = token_c.clone();
                    let slot = client_c.clone();
                    let st = stop_c.clone();
                    let q = on_quit.clone();
                    std::thread::Builder::new()
                        .name("ipc-conn".into())
                        .spawn(move || handle_client(stream, id, ag, &tok, slot, st, q))
                        .ok();
                }
            })?;

        Ok(Self {
            port,
            token,
            client,
            stop,
            handle: Mutex::new(Some(handle)),
        })
    }

    pub fn port(&self) -> u16 {
        self.port
    }

    pub fn token(&self) -> &str {
        &self.token
    }

    pub fn is_connected(&self) -> bool {
        self.client.lock().unwrap_or_else(|e| e.into_inner()).is_some()
    }

    pub fn send_event(&self, ev: DaemonEvent) -> bool {
        send_to_slot(&self.client, None, &ev)
    }

    pub fn push_state(&self, agent: &Agent) {
        if self.is_connected() {
            let _ = self.send_event(DaemonEvent::State(Box::new(UiSnapshot::from_agent(agent))));
        }
    }

    pub fn shutdown(&self) {
        self.stop.store(true, Ordering::Release);
        if let Some(slot) = self.client.lock().unwrap_or_else(|e| e.into_inner()).take() {
            let _ = slot.stream.shutdown(Shutdown::Both);
        }
        if TcpStream::connect(("127.0.0.1", self.port)).is_ok() {
            if let Some(h) = self.handle.lock().unwrap_or_else(|e| e.into_inner()).take() {
                let _ = h.join();
            }
        }
    }
}

impl Drop for IpcServer {
    fn drop(&mut self) {
        self.shutdown();
    }
}

fn handle_client(
    stream: TcpStream,
    id: u64,
    agent: Agent,
    expected_token: &str,
    slot: Arc<Mutex<Option<ClientSlot>>>,
    stop: Arc<AtomicBool>,
    on_quit: Arc<dyn Fn() + Send + Sync>,
) {
    let _ = stream.set_read_timeout(Some(Duration::from_secs(5)));
    let Ok(writer) = stream.try_clone() else { return };
    let mut reader = BufReader::new(stream);

    let Ok(Some(auth_line)) = read_line_capped(&mut reader, MAX_AUTH_LINE) else { return };
    let Ok(hello) = serde_json::from_str::<Value>(&auth_line) else { return };
    let Some(got) = hello["auth"].as_str() else { return };
    if !ct_eq(got.as_bytes(), expected_token.as_bytes()) {
        return;
    }

    let _ = reader.get_ref().set_read_timeout(None);
    {
        let mut g = slot.lock().unwrap_or_else(|e| e.into_inner());
        if let Some(prev) = g.replace(ClientSlot { id, stream: writer }) {
            let _ = prev.stream.shutdown(Shutdown::Both);
        }
    }

    if !send_to_slot(&slot, Some(id), &DaemonEvent::State(Box::new(UiSnapshot::from_agent(&agent)))) {
        return;
    }

    let tick_stop = Arc::new(AtomicBool::new(false));
    let ts_c = tick_stop.clone();
    let stop_c = stop.clone();
    let slot_c = slot.clone();
    let ag_c = agent.clone();
    let tick_handle = std::thread::Builder::new()
        .name("ipc-tick".into())
        .spawn(move || {
            while !ts_c.load(Ordering::Relaxed) && !stop_c.load(Ordering::Relaxed) {
                std::thread::sleep(Duration::from_millis(STATE_PUSH_MS));
                if ts_c.load(Ordering::Relaxed) || stop_c.load(Ordering::Relaxed) {
                    break;
                }
                if !send_to_slot(&slot_c, Some(id), &DaemonEvent::State(Box::new(UiSnapshot::from_agent(&ag_c)))) {
                    break;
                }
            }
        })
        .ok();

    while !stop.load(Ordering::Relaxed) {
        let Ok(Some(line)) = read_line_capped(&mut reader, MAX_IPC_LINE) else { break };
        if line.is_empty() {
            continue;
        }
        let Ok(cmd) = serde_json::from_str::<UiCmd>(&line) else {
            log::warn!("ipc: malformed UiCmd");
            continue;
        };
        dispatch_cmd(&agent, &slot, id, cmd, &on_quit);
    }

    tick_stop.store(true, Ordering::Relaxed);
    {
        let mut g = slot.lock().unwrap_or_else(|e| e.into_inner());
        if g.as_ref().is_some_and(|c| c.id == id) {
            g.take();
        }
    }
    if let Some(h) = tick_handle {
        let _ = h.join();
    }
}

fn dispatch_cmd(
    agent: &Agent,
    slot: &Arc<Mutex<Option<ClientSlot>>>,
    id: u64,
    cmd: UiCmd,
    on_quit: &Arc<dyn Fn() + Send + Sync>,
) {
    match cmd {
        UiCmd::SetAutostart(on) => agent.set_autostart(on),
        UiCmd::SetBoard { ip, token, id: bid } => agent.set_board(ip, token, bid),
        UiCmd::PushSettings { settings, preview, notify } => {
            let ok = agent.push_settings(*settings, preview);
            if !preview && notify {
                let _ = send_to_slot(slot, Some(id), &DaemonEvent::SettingsPushed { ok });
            }
        }
        UiCmd::PushMacroIcon { slot: s, rgb565_b64 } => {
            let bytes = rgb565_b64.and_then(|b| B64.decode(b).ok());
            agent.push_macro_icon(s, bytes.as_deref());
        }
        UiCmd::SetLang(code) => agent.set_lang_choice(&code),
        UiCmd::RefreshAllFeeds => agent.refresh_all_feeds(),
        UiCmd::TriggerTouchCal => agent.trigger_touch_cal(),
        UiCmd::SaveRiotConfig { region, name, tag, key } => agent.save_riot_config(region, name, tag, key),
        UiCmd::ClearRiotKey => agent.clear_riot_key(),
        UiCmd::SetLiveEnabled(on) => agent.set_live_enabled(on),
        UiCmd::SetSlideshow { on, secs } => agent.set_slideshow(on, secs),
        UiCmd::DiscordAuth { id: did, secret } => agent.discord.request_auth(did, secret),
        UiCmd::DiscordDisconnect => agent.discord.disconnect(),
        UiCmd::SaveEcoflow { access, secret, sn } => agent.save_ecoflow(access, secret, sn),
        UiCmd::ClearEcoflow => agent.clear_ecoflow(),
        UiCmd::SetEcoflowScreen(on) => agent.set_ecoflow_screen(on),
        UiCmd::CheckUpdates => agent.updater.check_async(),
        UiCmd::UpdateApp => agent.updater.start_app_update(Arc::clone(on_quit)),
        UiCmd::UpdateFirmware { variant } => {
            let snap = agent.snapshot();
            if snap.status == "connected" && !snap.ip.is_empty() {
                agent.updater.start_fw_update(snap.ip, variant);
            }
        }
        UiCmd::SetBoardVariant(v) => agent.set_board_variant(&v),
        UiCmd::QuitDaemon => on_quit(),
    }
}

type OnEventCb = Arc<Mutex<Option<Box<dyn Fn() + Send>>>>;

pub struct IpcClient {
    writer: Arc<Mutex<TcpStream>>,
    on_event: OnEventCb,
}

impl IpcClient {
    pub fn connect(port: u16, token: &str) -> Result<(Self, UiSnapshot, Receiver<DaemonEvent>), String> {
        let mut stream = TcpStream::connect(("127.0.0.1", port)).map_err(|e| format!("IPC connect failed: {e}"))?;
        let _ = stream.set_nodelay(true);
        let _ = stream.set_read_timeout(Some(Duration::from_secs(5)));

        let auth = format!("{}\n", json!({ "auth": token }));
        stream.write_all(auth.as_bytes()).map_err(|e| format!("IPC auth write failed: {e}"))?;
        let _ = stream.flush();

        let writer_stream = stream.try_clone().map_err(|e| format!("IPC clone failed: {e}"))?;
        let mut reader = BufReader::new(stream);
        let line = read_line_capped(&mut reader, MAX_IPC_LINE)
            .map_err(|e| format!("IPC handshake failed: {e}"))?
            .ok_or_else(|| "IPC closed before initial state".to_string())?;
        let initial = match serde_json::from_str::<DaemonEvent>(&line) {
            Ok(DaemonEvent::State(s)) => *s,
            other => return Err(format!("Unexpected IPC greeting: {other:?}")),
        };
        let _ = reader.get_ref().set_read_timeout(None);

        let on_event: OnEventCb = Arc::new(Mutex::new(None));
        let on_ev_c = on_event.clone();
        let (tx, rx) = mpsc::channel();

        std::thread::Builder::new()
            .name("ipc-rx".into())
            .spawn(move || {
                while let Ok(Some(line)) = read_line_capped(&mut reader, MAX_IPC_LINE) {
                    if line.is_empty() {
                        continue;
                    }
                    let Ok(ev) = serde_json::from_str::<DaemonEvent>(&line) else { continue };
                    if tx.send(ev).is_err() {
                        break;
                    }
                    if let Some(ref cb) = *on_ev_c.lock().unwrap_or_else(|e| e.into_inner()) {
                        cb();
                    }
                }
                drop(tx);
                // Wake UI after dropping `tx` so rx.try_recv() deterministically sees Disconnected.
                if let Some(ref cb) = *on_ev_c.lock().unwrap_or_else(|e| e.into_inner()) {
                    cb();
                }
            })
            .ok();

        Ok((
            Self {
                writer: Arc::new(Mutex::new(writer_stream)),
                on_event,
            },
            initial,
            rx,
        ))
    }

    pub fn set_on_event(&self, cb: impl Fn() + Send + 'static) {
        *self.on_event.lock().unwrap_or_else(|e| e.into_inner()) = Some(Box::new(cb));
    }

    pub fn send(&self, cmd: UiCmd) -> bool {
        let Ok(mut line) = serde_json::to_string(&cmd) else { return false };
        line.push('\n');
        let mut w = self.writer.lock().unwrap_or_else(|e| e.into_inner());
        w.write_all(line.as_bytes()).is_ok() && w.flush().is_ok()
    }

    pub fn push_macro_icon(&self, slot: u8, rgb565: Option<&[u8]>) {
        let rgb565_b64 = rgb565.map(|b| B64.encode(b));
        let _ = self.send(UiCmd::PushMacroIcon { slot, rgb565_b64 });
    }
}

/// `only`: send only if that client still owns the slot.
fn send_to_slot(slot: &Mutex<Option<ClientSlot>>, only: Option<u64>, ev: &DaemonEvent) -> bool {
    let Ok(mut line) = serde_json::to_string(ev) else { return false };
    line.push('\n');
    let mut g = slot.lock().unwrap_or_else(|e| e.into_inner());
    let Some(ref mut c) = *g else { return false };
    if only.is_some_and(|id| c.id != id) {
        return false;
    }
    if c.stream.write_all(line.as_bytes()).is_err() || c.stream.flush().is_err() {
        g.take();
        return false;
    }
    true
}

fn read_line_capped(reader: &mut BufReader<TcpStream>, max_len: usize) -> std::io::Result<Option<String>> {
    let mut buf = Vec::new();
    let n = reader.take(max_len as u64 + 1).read_until(b'\n', &mut buf)?;
    if n == 0 {
        return Ok(None);
    }
    if buf.len() > max_len {
        return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "IPC line too long"));
    }
    while buf.last().is_some_and(|&b| b == b'\n' || b == b'\r') {
        buf.pop();
    }
    String::from_utf8(buf)
        .map(Some)
        .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))
}

fn ct_eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff = 0u8;
    for (&x, &y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    diff == 0
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::config::SharedConfig;

    fn test_agent() -> Agent {
        let dir = std::env::temp_dir().join(format!("cyd_ipc_test_{}", uuid::Uuid::new_v4().simple()));
        std::fs::create_dir_all(&dir).unwrap();
        let cfg = SharedConfig::load_from(dir.join("cfg.json"));
        Agent::new(cfg)
    }

    #[test]
    fn test_ipc_rejects_bad_token() {
        let agent = test_agent();
        let srv = IpcServer::start(agent, || {}).unwrap();
        let err = IpcClient::connect(srv.port(), "wrong-token").err().expect("bad token must fail");
        assert!(
            err.contains("IPC closed") || err.contains("handshake") || err.contains("Unexpected"),
            "unexpected err: {err}"
        );
        assert!(!srv.is_connected());
        srv.shutdown();
    }

    #[test]
    fn test_ipc_roundtrip_state_and_commands() {
        let agent = test_agent();
        let quit_hit = Arc::new(AtomicBool::new(false));
        let q_c = quit_hit.clone();
        let srv = IpcServer::start(agent.clone(), move || q_c.store(true, Ordering::Relaxed)).unwrap();
        let tok = srv.token().to_string();

        let (cli, init, rx) = IpcClient::connect(srv.port(), &tok).unwrap();
        assert!(!init.paired);
        assert!(srv.is_connected());

        assert!(cli.send(UiCmd::SetLiveEnabled(true)));
        assert!(srv.send_event(DaemonEvent::Focus { pairing: true }));
        srv.push_state(&agent);

        let mut got_focus = false;
        let mut got_live = false;
        let deadline = std::time::Instant::now() + Duration::from_secs(2);
        while std::time::Instant::now() < deadline && (!got_focus || !got_live) {
            if let Ok(ev) = rx.recv_timeout(Duration::from_millis(100)) {
                match ev {
                    DaemonEvent::Focus { pairing } if pairing => got_focus = true,
                    DaemonEvent::State(s) if s.agent.live_enabled => got_live = true,
                    _ => {}
                }
            }
        }
        assert!(got_focus);
        assert!(got_live);

        assert!(cli.send(UiCmd::QuitDaemon));
        std::thread::sleep(Duration::from_millis(50));
        assert!(quit_hit.load(Ordering::Relaxed));
        drop(cli);
        srv.shutdown();
    }
}
