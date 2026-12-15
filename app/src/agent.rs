//! Main background coordinator bridging Windows sensors/media/audio/Discord/VALORANT to the CYD display.

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};

use serde_json::json;

use crate::audio;
use crate::autostart;
use crate::board::{discover_boards, spawn_wake_listener, BoardClient, BoardError};
use crate::config::SharedConfig;
use crate::discord::{DiscordLink, DiscordSnapshot};
use crate::i18n::set_lang;
use crate::macros::{execute_action, execute_media_cmd};
use crate::media::MediaWatcher;
use crate::telemetry::{PcTelemetry, Telemetry};
use crate::utils::normalize_host;
use crate::valorant::{GameWatcher, LiveMatch};

const SCR_PC: u8 = 1 << 1;
const SCR_VALORANT: u8 = 1 << 2;
const SCR_LIVE: u8 = 1 << 3;
const SCR_MEDIA: u8 = 1 << 4;
const SCR_DECK: u8 = 1 << 5;
const SCR_MASCOT: u8 = 1 << 7;
// shortcut: 8-bit screen mask matching ESP32 firmware; widen to u16 if adding a 9th screen
const SCR_MASK_DEFAULT: u8 = 0xF7;

const POLL_INTERVAL: Duration = Duration::from_millis(1500);
const FAST_SYNC_INTERVAL: Duration = Duration::from_millis(350);
const CONFIG_EVERY: Duration = Duration::from_secs(120);
const OFFLINE_THRESHOLD: u32 = 3;
const RETRY_BACKOFF: Duration = Duration::from_secs(3);
const ART_STALE_GAP: Duration = Duration::from_secs(4);

#[derive(Debug, Clone)]
pub struct AgentSnapshot {
    pub status: String, // unpaired | searching | connected | offline
    pub ip: String,
    pub telemetry: PcTelemetry,
    pub cpu_temp_source: String,
    pub game_kind: String,
    pub game_score: Option<(i32, i32)>,
    pub live_enabled: bool,
    pub board_live_enabled: bool,
    pub discord: DiscordSnapshot,
}

struct AgentInner {
    status: String,
    board_gen: u64,
    board_ip: String,
    board_token: String,
    board_lang: String,
    macros: Vec<String>,
    screen_mask: u8,
    telemetry: PcTelemetry,
    cpu_temp_source: String,
    game_running: bool,
    reconfigured: bool,
}

#[derive(Clone)]
pub struct Agent {
    pub cfg: SharedConfig,
    inner: Arc<Mutex<AgentInner>>,
    wake: Arc<(Mutex<bool>, Condvar)>,
    stop: Arc<AtomicBool>,
    pub discord: DiscordLink,
    pub live: LiveMatch,
    media: MediaWatcher,
    on_change: Arc<dyn Fn() + Send + Sync>,
}

impl Agent {
    pub fn new(cfg: SharedConfig, on_change: Arc<dyn Fn() + Send + Sync>) -> Self {
        let snap = cfg.snapshot();
        let initial_status = if snap.paired() { "searching" } else { "unpaired" }.to_string();
        let wake = Arc::new((Mutex::new(false), Condvar::new()));

        let wake_dc = wake.clone();
        let on_ch_dc = on_change.clone();
        let discord = DiscordLink::new(
            cfg.clone(),
            Arc::new(move || {
                let (l, cv) = &*wake_dc;
                *l.lock().unwrap_or_else(|e| e.into_inner()) = true;
                cv.notify_all();
                on_ch_dc();
            }),
        );

        let live = LiveMatch::new(snap.live);
        let media = MediaWatcher::new();

        Self {
            cfg,
            inner: Arc::new(Mutex::new(AgentInner {
                status: initial_status,
                board_gen: 1,
                board_ip: snap.ip,
                board_token: snap.token,
                board_lang: String::new(),
                macros: Vec::new(),
                screen_mask: SCR_MASK_DEFAULT,
                telemetry: PcTelemetry::default(),
                cpu_temp_source: "none".into(),
                game_running: false,
                reconfigured: false,
            })),
            wake,
            stop: Arc::new(AtomicBool::new(false)),
            discord,
            live,
            media,
            on_change,
        }
    }

    pub fn nudge(&self) {
        let (l, cv) = &*self.wake;
        *l.lock().unwrap_or_else(|e| e.into_inner()) = true;
        cv.notify_all();
    }

    pub fn snapshot(&self) -> AgentSnapshot {
        let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        let live_latest = self.live.latest();
        let (game_kind, game_score) = if !g.game_running {
            ("none".into(), None)
        } else if let Some(ref lv) = live_latest {
            if lv.state == "PREGAME" {
                ("pregame".into(), None)
            } else {
                ("match".into(), Some((lv.ally, lv.enemy)))
            }
        } else {
            ("menu".into(), None)
        };
        AgentSnapshot {
            status: g.status.clone(),
            ip: g.board_ip.clone(),
            telemetry: g.telemetry.clone(),
            cpu_temp_source: g.cpu_temp_source.clone(),
            game_kind,
            game_score,
            live_enabled: self.live.is_enabled(),
            board_live_enabled: self.live.is_board_enabled(),
            discord: self.discord.snapshot(),
        }
    }

    pub fn set_live_enabled(&self, enabled: bool) {
        self.live.set_enabled(enabled);
        self.cfg.update_and_save(|c| c.live = enabled);
        (self.on_change)();
    }

    pub fn set_autostart(&self, enabled: bool) {
        if let Err(e) = autostart::set_enabled(enabled) {
            log::warn!("autostart failed: {e}");
        }
        let actual = autostart::is_enabled();
        self.cfg.update_and_save(|c| c.autostart = actual);
        (self.on_change)();
    }

    pub fn set_lang_choice(&self, lang: &str) {
        set_lang(lang);
        self.cfg.update_and_save(|c| c.lang = lang.to_string());
        (self.on_change)();
    }

    pub fn set_board(&self, ip: String, token: String, board_id: String) {
        let norm_ip = normalize_host(&ip);
        self.cfg.update_and_save(|c| {
            c.ip = norm_ip.clone();
            c.token = token.clone();
            c.id = board_id;
        });
        {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            g.board_gen += 1;
            g.board_ip = norm_ip;
            g.board_token = token;
            g.reconfigured = true;
            g.status = "searching".into();
        }
        self.live.set_game_running(false);
        self.live.configure(String::new(), String::new(), false, false);
        self.nudge();
        (self.on_change)();
    }

    pub fn stop(&self) {
        self.stop.store(true, Ordering::Relaxed);
        self.live.stop();
        self.media.stop();
        self.discord.stop();
        self.nudge();
    }

    fn set_status(&self, st: &str) {
        let changed = {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.status != st {
                log::info!("status {} -> {st}", g.status);
                g.status = st.to_string();
                true
            } else {
                false
            }
        };
        if changed {
            (self.on_change)();
        }
    }

    fn sync_media_watcher(&self) {
        let need = {
            let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            let paired = !g.board_ip.is_empty() && !g.board_token.is_empty();
            paired
                && ((g.screen_mask & (SCR_MEDIA | SCR_MASCOT)) != 0
                    || ((g.screen_mask & SCR_DECK) != 0 && g.macros.iter().any(|m| m == "media:play_pause")))
        };
        self.media.set_enabled(need);
    }

    pub fn start(&self) -> std::thread::JoinHandle<()> {
        let me = self.clone();
        std::thread::Builder::new()
            .name("agent".into())
            .spawn(move || me.run_loop())
            .expect("spawn agent thread")
    }

    fn wait_for_wake(&self, dur: Duration) {
        let (l, cv) = &*self.wake;
        let w = l.lock().unwrap_or_else(|e| e.into_inner());
        if *w || self.stop.load(Ordering::Relaxed) {
            return;
        }
        let _ = cv.wait_timeout(w, dur);
    }

    fn clear_wake(&self) {
        let (l, _) = &*self.wake;
        *l.lock().unwrap_or_else(|e| e.into_inner()) = false;
    }

    fn run_loop(&self) {
        let live_h = self.live.start();
        let media_h = self.media.start();
        let discord_h = self.discord.start();

        let inner_w = self.inner.clone();
        let me_w = self.clone();
        let wake_h = spawn_wake_listener(
            move || {
                let g = inner_w.lock().unwrap_or_else(|e| e.into_inner());
                if !g.board_ip.is_empty() && !g.board_token.is_empty() {
                    Some(g.board_ip.clone())
                } else {
                    None
                }
            },
            move || me_w.nudge(),
            self.stop.clone(),
        );

        let mut telemetry = Telemetry::new();
        let mut game = GameWatcher::new();
        let mut client: Option<BoardClient> = None;
        let mut cur_gen = 0u64;
        let mut config_at = Instant::now() - CONFIG_EVERY;
        let mut last_ok_at: Option<Instant> = None;
        let mut sent_art: Option<(Option<(String, String)>, bool)> = None;
        let mut fails = 0u32;
        let mut down_since = Instant::now();

        while !self.stop.load(Ordering::Relaxed) {
            let started = Instant::now();
            let (gen, ip, token) = {
                let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                g.reconfigured = false;
                (g.board_gen, g.board_ip.clone(), g.board_token.clone())
            };

            if ip.is_empty() || token.is_empty() {
                client = None;
                self.live.set_game_running(false);
                self.live.configure(String::new(), String::new(), false, false);
                self.media.set_enabled(false);
                self.set_status("unpaired");
                self.clear_wake();
                self.wait_for_wake(Duration::from_secs(1));
                continue;
            }

            if gen != cur_gen || client.is_none() {
                match BoardClient::new(&ip, token.clone()) {
                    Ok(c) => {
                        client = Some(c);
                        cur_gen = gen;
                        config_at = Instant::now() - CONFIG_EVERY;
                        last_ok_at = None;
                        sent_art = None;
                        fails = 0;
                    }
                    Err(e) => {
                        log::warn!("invalid board host: {e}");
                        self.set_status("unpaired");
                        std::thread::sleep(Duration::from_secs(1));
                        continue;
                    }
                }
            }

            let board = client.as_mut().unwrap();

            // Clear wake right before polling so any UDP nudge arriving during HTTP POST isn't dropped
            self.clear_wake();

            let poll_res: Result<bool, BoardError> = (|| {
                if config_at.elapsed() >= CONFIG_EVERY {
                    let conf = board.agent_config()?;
                    if self.inner.lock().unwrap_or_else(|e| e.into_inner()).board_gen != gen {
                        return Ok(false);
                    }
                    let hkey = conf.get("henrik_key").and_then(|v| v.as_str()).unwrap_or("").to_string();
                    let reg = conf.get("region").and_then(|v| v.as_str()).unwrap_or("").to_string();
                    let enemy = conf.get("enemy_stats").and_then(|v| v.as_bool()).unwrap_or(false);
                    let live_en = conf.get("live_enabled").and_then(|v| v.as_bool()).unwrap_or(false);
                    self.live.configure(hkey, reg, enemy, live_en);

                    let mut lang_changed = false;
                    {
                        let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                        if let Some(arr) = conf.get("macros").and_then(|v| v.as_array()) {
                            g.macros = arr
                                .iter()
                                .map(|v| v.as_str().unwrap_or("").to_string())
                                .collect();
                        }
                        if let Some(m) = conf.get("screen_mask").and_then(|v| v.as_u64()) {
                            g.screen_mask = (m & 0xFF) as u8;
                        }
                        if let Some(l) = conf.get("lang").and_then(|v| v.as_str()) {
                            if !l.is_empty() && l != g.board_lang {
                                g.board_lang = l.to_string();
                                set_lang(l);
                                lang_changed = true;
                            }
                        }
                    }
                    self.sync_media_watcher();
                    let cfg_id = conf.get("id").and_then(|v| v.as_str()).unwrap_or("");
                    let cfg_lang = conf.get("lang").and_then(|v| v.as_str()).unwrap_or("");
                    if !cfg_id.is_empty() || lang_changed {
                        self.cfg.update_and_save(|c| {
                            if c.id.is_empty() && !cfg_id.is_empty() {
                                c.id = cfg_id.to_string();
                            }
                            if lang_changed && !cfg_lang.is_empty() {
                                c.lang = cfg_lang.to_string();
                            }
                        });
                        if lang_changed {
                            (self.on_change)();
                        }
                    }
                    config_at = Instant::now();
                }

                let (mask, macros) = {
                    let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                    (g.screen_mask, g.macros.clone())
                };
                let need_tel = (mask & (SCR_PC | SCR_MASCOT)) != 0;
                let need_game = (mask & (SCR_VALORANT | SCR_LIVE)) != 0;
                let need_art = (mask & SCR_MEDIA) != 0;
                let need_audio = (mask & SCR_DECK) != 0
                    && macros.iter().any(|a| a == "media:mute" || a == "sys:mic_mute");
                let need_discord = (mask & SCR_DECK) != 0
                    && macros.iter().any(|a| a.starts_with("discord:"));

                let tel = if need_tel { telemetry.sample() } else { PcTelemetry::default() };
                let game_running = if need_game {
                    let r = game.is_running();
                    self.live.set_game_running(r);
                    r
                } else {
                    game.running = false;
                    self.live.set_game_running(false);
                    false
                };

                let mut payload = serde_json::to_value(&tel).unwrap_or_else(|_| json!({"cpu":0.0,"ram":0.0}));
                payload["game"] = json!(if game_running { "valorant" } else { "" });
                if let Some(lv) = self.live.latest() {
                    if let Ok(v) = serde_json::to_value(&lv) {
                        payload["live"] = v;
                    }
                }
                if let Some(md) = self.media.latest() {
                    if let Ok(v) = serde_json::to_value(&md) {
                        payload["media"] = v;
                    }
                }
                if need_audio {
                    let ms = audio::get_mute_states();
                    if let Some(a) = ms.audio_muted {
                        payload["audio_muted"] = json!(a);
                    }
                    if let Some(m) = ms.mic_muted {
                        payload["mic_muted"] = json!(m);
                    }
                }
                if need_discord {
                    if let Some((dm, dd)) = self.discord.wire_state() {
                        payload["discord_mute"] = json!(dm);
                        payload["discord_deaf"] = json!(dd);
                    }
                }

                let resp = board.post_pc(&payload)?;
                // Verify board wasn't switched mid-request
                if self.inner.lock().unwrap_or_else(|e| e.into_inner()).board_gen != gen {
                    return Ok(false);
                }

                let now = Instant::now();
                if last_ok_at.map_or(false, |t| now.duration_since(t) > ART_STALE_GAP) {
                    sent_art = None;
                }
                last_ok_at = Some(now);

                let mut ran_cmd = false;
                if let Some(cmd) = resp.get("cmd").and_then(|v| v.as_str()) {
                    if let Some(idx_s) = cmd.strip_prefix("macro:") {
                        if let Ok(idx) = idx_s.parse::<usize>() {
                            if let Some(act) = macros.get(idx) {
                                if !act.is_empty() && execute_action(act, &self.discord) {
                                    ran_cmd = true;
                                    if act.starts_with("media:") {
                                        self.media.nudge();
                                    }
                                }
                            }
                        }
                    } else if execute_media_cmd(cmd) {
                        ran_cmd = true;
                        self.media.nudge();
                    }
                }
                if resp.get("sync").and_then(|v| v.as_bool()) == Some(true) {
                    config_at = Instant::now() - CONFIG_EVERY;
                }

                if need_art {
                    let (art_key, art_bytes) = self.media.art_snapshot();
                    let sig = (art_key.clone(), !art_bytes.is_empty());
                    if sent_art.as_ref() != Some(&sig) {
                        if art_bytes.is_empty() && art_key.is_none() && sent_art.is_none() {
                            sent_art = Some(sig);
                        } else {
                            match board.post_media_art(&art_bytes) {
                                Ok(_) => sent_art = Some(sig),
                                Err(BoardError::Unauthorized) => return Err(BoardError::Unauthorized),
                                Err(e) => log::debug!("media art upload skipped: {e}"),
                            }
                        }
                    }
                }

                {
                    let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                    if g.board_gen == gen {
                        g.telemetry = tel;
                        g.cpu_temp_source = telemetry.cpu_temp_source.to_string();
                        g.game_running = game_running;
                    }
                }
                Ok(ran_cmd)
            })();

            match poll_res {
                Ok(fast_sync) => {
                    if fails > 0 {
                        log::info!("board reachable again after {fails} failed attempts ({:.0}s)", down_since.elapsed().as_secs_f64());
                    }
                    fails = 0;
                    self.set_status("connected");
                    let delay = if fast_sync {
                        FAST_SYNC_INTERVAL
                    } else {
                        POLL_INTERVAL.saturating_sub(started.elapsed()).max(Duration::from_millis(50))
                    };
                    self.wait_for_wake(delay);
                }
                Err(BoardError::Unauthorized) => {
                    log::warn!("board rejected the token: unpaired");
                    let mut was_cur = false;
                    {
                        let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                        if g.board_gen == gen {
                            g.board_token.clear();
                            g.board_gen += 1;
                            was_cur = true;
                        }
                    }
                    if was_cur {
                        self.cfg.update_and_save(|c| c.token.clear());
                        self.live.set_game_running(false);
                        self.set_status("unpaired");
                    }
                    client = None;
                }
                Err(e) => {
                    if self.inner.lock().unwrap_or_else(|e| e.into_inner()).board_gen != gen {
                        continue;
                    }
                    fails += 1;
                    if fails == 1 {
                        down_since = Instant::now();
                        log::info!("board not reachable: {e}");
                    }
                    sent_art = None;
                    if fails >= OFFLINE_THRESHOLD {
                        self.set_status("offline");
                        // Only reset fails if the board actually moved to a NEW IP
                        let saved_id = self.cfg.snapshot().id;
                        for info in discover_boards() {
                            if (saved_id.is_empty() || info.id == saved_id) && info.ip != board.ip {
                                log::info!("board moved {} -> {}", board.ip, info.ip);
                                board.ip = info.ip.clone();
                                self.cfg.update_and_save(|c| c.ip = info.ip.clone());
                                {
                                    let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                                    if g.board_gen == gen {
                                        g.board_ip = info.ip;
                                    }
                                }
                                config_at = Instant::now() - CONFIG_EVERY;
                                fails = 0;
                                (self.on_change)();
                                break;
                            }
                        }
                    }
                    let backoff = if fails == 1 { Duration::from_secs(1) } else { RETRY_BACKOFF };
                    self.wait_for_wake(backoff);
                }
            }
        }

        // Cleanly stop & join all child threads
        self.live.stop();
        self.media.stop();
        self.discord.stop();
        let _ = live_h.join();
        let _ = media_h.join();
        let _ = discord_h.join();
        let _ = wake_h.join();
    }
}
