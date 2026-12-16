//! v3 binary WebSocket coordinator bridging Windows sensors/media/audio/Discord/VALORANT/feeds to the CYD display.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};
use serde_json::Value;

use crate::audio;
use crate::autostart;
use crate::config::SharedConfig;
use crate::discord::{DiscordLink, DiscordSnapshot};
use crate::feeds::FeedClient;
use crate::i18n::set_lang;
use crate::macros::{execute_action, execute_media_cmd};
use crate::media::{MediaPayload, MediaWatcher};
use crate::protocol_gen as proto;
use crate::telemetry::{PcTelemetry, Telemetry};
use crate::utils::normalize_host;
use crate::valorant::{GameWatcher, LiveMatch, LivePayload};
use crate::ws::{WsClient, WsError, WsFrame};

pub const SCR_WEATHER: u8 = 0;
pub const SCR_PC: u8 = 1;
pub const SCR_VALORANT: u8 = 2;
pub const SCR_LIVE: u8 = 3;
pub const SCR_MEDIA: u8 = 4;
pub const SCR_DECK: u8 = 5;
pub const SCR_TICKER: u8 = 6;
pub const SCR_MASCOT: u8 = 7;

const BIT_PC: u8 = 1 << SCR_PC;
const BIT_WEATHER: u8 = 1 << SCR_WEATHER;
const BIT_VALORANT: u8 = 1 << SCR_VALORANT;
const BIT_LIVE: u8 = 1 << SCR_LIVE;
const BIT_MEDIA: u8 = 1 << SCR_MEDIA;
const BIT_DECK: u8 = 1 << SCR_DECK;
const BIT_TICKER: u8 = 1 << SCR_TICKER;
const BIT_MASCOT: u8 = 1 << SCR_MASCOT;

const TELEMETRY_INTERVAL: Duration = Duration::from_millis(1500);
const FAST_SYNC_INTERVAL: Duration = Duration::from_millis(300);
const WS_POLL_SLICE: Duration = Duration::from_millis(40);
const WEATHER_EVERY: Duration = Duration::from_secs(20 * 60);
const TICKERS_EVERY: Duration = Duration::from_secs(5 * 60);
const VAL_EVERY: Duration = Duration::from_secs(3 * 60);
const FEED_RETRY: Duration = Duration::from_secs(60);
const MAX_OUTBOX: usize = 32;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct ScreenEntry {
    pub id: u8,
    pub on: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct MacroEntry {
    pub action: String,
    pub icon: u8,
    pub color: u8,
    pub toggle: bool,
    #[serde(default)]
    pub has_icon: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct BoardSettings {
    pub city: String,
    pub lat: f64,
    pub lon: f64,
    pub tz: String,
    pub brightness: u8,
    pub autodim: bool,
    pub autoswitch: bool,
    pub lang: String,
    pub enemy_stats: bool,
    pub rotation: u8,
    pub night_clock: bool,
    pub pc_off_clock: bool,
    pub night_brightness: u8,
    pub theme: u8,
    pub custom_colors: Vec<String>,
    pub screens: Vec<ScreenEntry>,
    pub tickers: Vec<String>,
    pub macros: Vec<MacroEntry>,
}

impl Default for BoardSettings {
    fn default() -> Self {
        Self {
            city: "Kyiv".into(),
            lat: 50.4501,
            lon: 30.5234,
            tz: "EET-2EEST,M3.5.0/3,M10.5.0/4".into(),
            brightness: 80,
            autodim: false,
            autoswitch: true,
            lang: "en".into(),
            enemy_stats: false,
            rotation: 0,
            night_clock: false,
            pc_off_clock: true,
            night_brightness: 8,
            theme: 0,
            custom_colors: vec![
                "#11111b".into(),
                "#1e1e2e".into(),
                "#cdd6f4".into(),
                "#89b4fa".into(),
                "#f38ba8".into(),
            ],
            screens: (0..8u8).map(|id| ScreenEntry { id, on: id != SCR_LIVE }).collect(),
            tickers: vec!["BTC".into(), "ETH".into(), "USD/UAH".into(), "EUR/UAH".into()],
            macros: vec![
                MacroEntry { action: "sys:mic_mute".into(), icon: 0, color: 2, toggle: true, has_icon: false },
                MacroEntry { action: "hotkey:win+shift+s".into(), icon: 1, color: 0, toggle: false, has_icon: false },
                MacroEntry { action: "hotkey:alt+f10".into(), icon: 2, color: 1, toggle: false, has_icon: false },
                MacroEntry { action: "media:play_pause".into(), icon: 4, color: 3, toggle: true, has_icon: false },
                MacroEntry { action: "media:mute".into(), icon: 6, color: 4, toggle: true, has_icon: false },
                MacroEntry { action: "hotkey:win+l".into(), icon: 3, color: 5, toggle: false, has_icon: false },
            ],
        }
    }
}

impl BoardSettings {
    pub fn screen_mask(&self) -> u8 {
        let mut mask = 0u8;
        for s in &self.screens {
            if s.on && s.id < 8 {
                mask |= 1u8 << s.id;
            }
        }
        if mask == 0 { 1 } else { mask }
    }

    pub fn from_proto(p: &proto::BoardSettings) -> Self {
        let mut d = Self::default();
        d.city = p.city.clone();
        d.lat = f64::from(p.lat);
        d.lon = f64::from(p.lon);
        d.tz = p.tz.clone();
        d.brightness = p.brightness.clamp(10, 100);
        d.autodim = p.autodim;
        d.autoswitch = p.autoswitch;
        d.lang = if p.lang == 1 { "uk" } else { "en" }.into();
        d.enemy_stats = p.enemy_stats;
        d.rotation = p.rotation & 3;
        d.night_clock = p.night_clock;
        d.pc_off_clock = p.pc_off_clock;
        d.night_brightness = p.night_brightness.clamp(1, 50);
        d.theme = p.theme.min(4);
        d.custom_colors = p.custom_colors.iter().map(|c| format!("#{:06x}", c & 0xFFFFFF)).collect();
        d.screens = p.screens.iter().map(|s| ScreenEntry { id: s.id, on: s.on }).collect();
        d.tickers = p.tickers.to_vec();
        d.macros = p
            .macros
            .iter()
            .map(|m| MacroEntry {
                action: m.action.clone(),
                icon: m.icon,
                color: m.color,
                toggle: m.toggle,
                has_icon: m.has_icon,
            })
            .collect();
        d
    }

    pub fn to_proto(&self) -> proto::BoardSettings {
        let mut out = proto::BoardSettings {
            city: self.city.clone(),
            lat: self.lat as f32,
            lon: self.lon as f32,
            tz: self.tz.clone(),
            brightness: self.brightness.clamp(10, 100),
            autodim: self.autodim,
            autoswitch: self.autoswitch,
            lang: u8::from(self.lang == "uk"),
            enemy_stats: self.enemy_stats,
            rotation: self.rotation & 3,
            night_clock: self.night_clock,
            pc_off_clock: self.pc_off_clock,
            night_brightness: self.night_brightness.clamp(1, 50),
            theme: self.theme.min(4),
            ..Default::default()
        };
        for (i, hex) in self.custom_colors.iter().take(5).enumerate() {
            if let Ok(v) = u32::from_str_radix(hex.trim().trim_start_matches('#'), 16) {
                out.custom_colors[i] = v & 0xFFFFFF;
            }
        }
        for (i, s) in self.screens.iter().take(8).enumerate() {
            out.screens[i] = proto::ScreenEntry { id: s.id, on: s.on };
        }
        for (i, tk) in self.tickers.iter().take(4).enumerate() {
            out.tickers[i] = tk.clone();
        }
        for (i, m) in self.macros.iter().take(6).enumerate() {
            out.macros[i] = proto::MacroSlot {
                action: m.action.clone(),
                icon: m.icon,
                color: m.color,
                toggle: m.toggle,
                has_icon: m.has_icon,
            };
        }
        out
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct AgentSnapshot {
    pub status: String, // unpaired | searching | connected | offline
    pub ip: String,
    pub fw: String,
    pub telemetry: PcTelemetry,
    pub game_kind: String,
    pub game_score: Option<(i32, i32)>,
    pub live_enabled: bool,
    pub board_live_enabled: bool,
    pub discord: DiscordSnapshot,
    pub settings: Option<BoardSettings>,
    pub settings_rev: u64,
    pub settings_rejects: u64,
}

struct FeedTrigger {
    connected: bool,
    force_weather: bool,
    force_tickers: bool,
    force_val: bool,
}

struct AgentInner {
    status: String,
    board_gen: u64,
    board_ip: String,
    board_token: String,
    board_fw: String,
    settings: Option<BoardSettings>,
    settings_rev: u64,
    settings_rejects: u64,
    telemetry: PcTelemetry,
    game_running: bool,
    outbox: VecDeque<Vec<u8>>,
    on_change: Vec<Arc<dyn Fn() + Send + Sync>>,
}

#[derive(Clone)]
pub struct Agent {
    pub cfg: SharedConfig,
    inner: Arc<Mutex<AgentInner>>,
    feed_sig: Arc<(Mutex<FeedTrigger>, Condvar)>,
    stop: Arc<AtomicBool>,
    pub discord: DiscordLink,
    pub live: LiveMatch,
    media: MediaWatcher,
}

impl Agent {
    pub fn new(cfg: SharedConfig) -> Self {
        let snap = cfg.snapshot();
        let initial_status = if snap.paired() { "searching" } else { "unpaired" }.to_string();
        let inner = Arc::new(Mutex::new(AgentInner {
            status: initial_status,
            board_gen: 1,
            board_ip: snap.ip,
            board_token: snap.token,
            board_fw: String::new(),
            settings: None,
            settings_rev: 0,
            settings_rejects: 0,
            telemetry: PcTelemetry::default(),
            game_running: false,
            outbox: VecDeque::new(),
            on_change: Vec::new(),
        }));

        let inner_dc = inner.clone();
        let discord = DiscordLink::new(
            cfg.clone(),
            Arc::new(move || {
                let cbs = inner_dc.lock().unwrap_or_else(|e| e.into_inner()).on_change.clone();
                for cb in cbs {
                    cb();
                }
            }),
        );

        let live = LiveMatch::new(snap.live);
        let media = MediaWatcher::new();

        Self {
            cfg,
            inner,
            feed_sig: Arc::new((
                Mutex::new(FeedTrigger {
                    connected: false,
                    force_weather: false,
                    force_tickers: false,
                    force_val: false,
                }),
                Condvar::new(),
            )),
            stop: Arc::new(AtomicBool::new(false)),
            discord,
            live,
            media,
        }
    }

    pub fn add_on_change(&self, cb: Arc<dyn Fn() + Send + Sync>) {
        self.inner.lock().unwrap_or_else(|e| e.into_inner()).on_change.push(cb);
    }

    fn fire_change(&self) {
        let cbs = self.inner.lock().unwrap_or_else(|e| e.into_inner()).on_change.clone();
        for cb in cbs {
            cb();
        }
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
            fw: g.board_fw.clone(),
            telemetry: g.telemetry.clone(),
            game_kind,
            game_score,
            live_enabled: self.live.is_enabled(),
            board_live_enabled: self.live.is_board_enabled(),
            discord: self.discord.snapshot(),
            settings: g.settings.clone(),
            settings_rev: g.settings_rev,
            settings_rejects: g.settings_rejects,
        }
    }

    fn push_outbox(&self, msg: Vec<u8>) {
        let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        if g.outbox.len() >= MAX_OUTBOX {
            g.outbox.pop_front();
        }
        g.outbox.push_back(msg);
    }

    pub fn set_live_enabled(&self, enabled: bool) {
        self.live.set_enabled(enabled);
        self.cfg.update_and_save(|c| c.live = enabled);
        self.fire_change();
    }

    pub fn set_autostart(&self, enabled: bool) {
        if let Err(e) = autostart::set_enabled(enabled) {
            log::warn!("autostart failed: {e}");
        }
        let actual = autostart::is_enabled();
        self.cfg.update_and_save(|c| c.autostart = actual);
        self.fire_change();
    }

    pub fn set_lang_choice(&self, lang: &str) {
        set_lang(lang);
        self.cfg.update_and_save(|c| c.lang = lang.to_string());
        self.fire_change();
    }

    pub fn save_riot_config(&self, region: String, name: String, tag: String, key: String) {
        self.cfg.update_and_save(|c| {
            c.riot_region = region;
            c.riot_name = name;
            c.riot_tag = tag;
            if !key.is_empty() {
                c.henrik_key = key;
            }
        });
        self.sync_live_config();
        self.trigger_feeds(false, false, true);
        self.fire_change();
    }

    pub fn clear_riot_key(&self) {
        self.cfg.update_and_save(|c| c.henrik_key.clear());
        self.sync_live_config();
        self.trigger_feeds(false, false, true);
        self.fire_change();
    }

    pub fn push_settings(&self, s: BoardSettings, preview: bool) -> bool {
        let payload = proto::encode_frame(&proto::Frame::SettingsPush(proto::SettingsPush {
            preview,
            settings: s.to_proto(),
        }));
        let (loc_ch, tk_ch, val_ch) = {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.status != "connected" {
                return false;
            }
            let (lc, tc, vc) = if let Some(ref prev) = g.settings {
                let pm = prev.screen_mask();
                let nm = s.screen_mask();
                (
                    !preview && ((prev.lat - s.lat).abs() > 1e-5 || (prev.lon - s.lon).abs() > 1e-5 || (pm & BIT_WEATHER == 0 && nm & BIT_WEATHER != 0)),
                    !preview && (prev.tickers != s.tickers || (pm & BIT_TICKER == 0 && nm & BIT_TICKER != 0)),
                    !preview && (pm & BIT_VALORANT == 0 && nm & BIT_VALORANT != 0),
                )
            } else {
                (!preview, !preview, !preview)
            };
            if !preview {
                g.settings = Some(s);
                g.settings_rev += 1;
            }
            if g.outbox.len() >= MAX_OUTBOX {
                g.outbox.pop_front();
            }
            g.outbox.push_back(payload);
            (lc, tc, vc)
        };
        if !preview {
            self.sync_media_watcher();
            self.sync_live_config();
            if loc_ch || tk_ch || val_ch {
                self.trigger_feeds(loc_ch, tk_ch, val_ch);
            }
            self.fire_change();
        }
        true
    }

    pub fn push_macro_icon(&self, slot: u8, rgb565: Option<&[u8]>) {
        if slot >= 6 {
            return;
        }
        let mut frame = Vec::with_capacity(2 + rgb565.map_or(0, |b| b.len()));
        frame.push(proto::OP_MACRO_ICON);
        frame.push(slot);
        if let Some(bytes) = rgb565 {
            frame.extend_from_slice(bytes);
        }
        {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if let Some(ref mut s) = g.settings {
                if let Some(m) = s.macros.get_mut(slot as usize) {
                    m.has_icon = rgb565.is_some();
                    g.settings_rev += 1;
                }
            }
            if g.outbox.len() >= MAX_OUTBOX {
                g.outbox.pop_front();
            }
            g.outbox.push_back(frame);
        }
        self.fire_change();
    }

    pub fn trigger_touch_cal(&self) {
        self.push_outbox(proto::encode_frame(&proto::Frame::TriggerTouchCal));
    }

    pub fn refresh_all_feeds(&self) {
        self.trigger_feeds(true, true, true);
    }

    fn trigger_feeds(&self, weather: bool, tickers: bool, val: bool) {
        let (l, cv) = &*self.feed_sig;
        let mut g = l.lock().unwrap_or_else(|e| e.into_inner());
        g.force_weather |= weather;
        g.force_tickers |= tickers;
        g.force_val |= val;
        cv.notify_all();
    }

    fn set_feeds_connected(&self, on: bool) {
        let (l, cv) = &*self.feed_sig;
        let mut g = l.lock().unwrap_or_else(|e| e.into_inner());
        g.connected = on;
        if on {
            g.force_weather = true;
            g.force_tickers = true;
            g.force_val = true;
        }
        cv.notify_all();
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
            g.settings = None;
            g.outbox.clear();
            g.status = "searching".into();
        }
        self.live.set_game_running(false);
        self.fire_change();
    }

    pub fn stop(&self) {
        self.stop.store(true, Ordering::Relaxed);
        self.live.stop();
        self.media.stop();
        self.discord.stop();
        let (_, cv) = &*self.feed_sig;
        cv.notify_all();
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
            self.fire_change();
        }
    }

    fn sync_media_watcher(&self) {
        let need = {
            let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            let paired = !g.board_ip.is_empty() && !g.board_token.is_empty();
            let (mask, has_play) = match g.settings {
                Some(ref s) => (s.screen_mask(), s.macros.iter().any(|m| m.action == "media:play_pause")),
                None => (0xF7, true),
            };
            paired && ((mask & (BIT_MEDIA | BIT_MASCOT)) != 0 || ((mask & BIT_DECK) != 0 && has_play))
        };
        self.media.set_enabled(need);
    }

    fn sync_live_config(&self) {
        let c = self.cfg.snapshot();
        let (enemy, live_en) = {
            let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            match g.settings {
                Some(ref s) => (s.enemy_stats, (s.screen_mask() & BIT_LIVE) != 0),
                None => (false, false),
            }
        };
        self.live.configure(c.henrik_key, c.riot_region, enemy, live_en);
    }

    pub fn start(&self) -> std::thread::JoinHandle<()> {
        let me = self.clone();
        std::thread::Builder::new()
            .name("agent".into())
            .spawn(move || me.run_loop())
            .expect("spawn agent thread")
    }

    fn spawn_feeds_thread(&self) -> std::thread::JoinHandle<()> {
        let me = self.clone();
        std::thread::Builder::new()
            .name("feeds".into())
            .spawn(move || me.feeds_loop())
            .expect("spawn feeds thread")
    }

    fn feeds_loop(&self) {
        let feeds = FeedClient::new();
        let mut next_wx: Option<Instant> = None;
        let mut next_tk: Option<Instant> = None;
        let mut next_val: Option<Instant> = None;

        while !self.stop.load(Ordering::Relaxed) {
            let (connected, fw, ft, fv) = {
                let (l, cv) = &*self.feed_sig;
                let mut g = l.lock().unwrap_or_else(|e| e.into_inner());
                if !g.connected && !self.stop.load(Ordering::Relaxed) {
                    let _ = cv.wait_timeout(g, Duration::from_secs(2));
                    continue;
                }
                let res = (g.connected, g.force_weather, g.force_tickers, g.force_val);
                g.force_weather = false;
                g.force_tickers = false;
                g.force_val = false;
                res
            };
            if !connected || self.stop.load(Ordering::Relaxed) {
                continue;
            }

            let settings = self.inner.lock().unwrap_or_else(|e| e.into_inner()).settings.clone();
            let Some(s) = settings else {
                std::thread::sleep(Duration::from_millis(250));
                continue;
            };
            let mask = s.screen_mask();
            let now = Instant::now();

            if (mask & BIT_WEATHER != 0 || s.night_clock || s.pc_off_clock) && (fw || next_wx.map_or(true, |t| now >= t)) {
                let doc = feeds.fetch_weather(s.lat, s.lon);
                let wx = weather_json_to_proto(&doc);
                self.push_outbox(proto::encode_frame(&proto::Frame::WeatherUpdate(wx.clone())));
                next_wx = Some(Instant::now() + if wx.valid { WEATHER_EVERY } else { FEED_RETRY });
            }

            if self.stop.load(Ordering::Relaxed) {
                break;
            }

            if (mask & BIT_TICKER != 0) && (ft || next_tk.map_or(true, |t| Instant::now() >= t)) {
                let doc = feeds.fetch_tickers(&s.tickers);
                let tk = tickers_json_to_proto(&doc);
                let ok = tk.items.iter().any(|it| it.valid);
                self.push_outbox(proto::encode_frame(&proto::Frame::TickersUpdate(tk)));
                next_tk = Some(Instant::now() + if ok { TICKERS_EVERY } else { FEED_RETRY });
            }

            if self.stop.load(Ordering::Relaxed) {
                break;
            }

            if (mask & BIT_VALORANT != 0) && (fv || next_val.map_or(true, |t| Instant::now() >= t)) {
                let c = self.cfg.snapshot();
                if c.valorant_configured() {
                    let busy = proto::ValorantUpdate { busy: true, ..Default::default() };
                    self.push_outbox(proto::encode_frame(&proto::Frame::ValorantUpdate(busy)));
                }
                let doc = feeds.fetch_valorant(&c.riot_region, &c.riot_name, &c.riot_tag, &c.henrik_key);
                let val = valorant_json_to_proto(&doc);
                let ok = val.valid || !val.configured;
                self.push_outbox(proto::encode_frame(&proto::Frame::ValorantUpdate(val)));
                next_val = Some(Instant::now() + if ok { VAL_EVERY } else { FEED_RETRY });
            }

            let (l, cv) = &*self.feed_sig;
            let g = l.lock().unwrap_or_else(|e| e.into_inner());
            if !g.force_weather && !g.force_tickers && !g.force_val && !self.stop.load(Ordering::Relaxed) {
                let _ = cv.wait_timeout(g, Duration::from_secs(5));
            }
        }
    }

    fn handle_ws_binary(&self, data: &[u8], gen: u64, fast_sync: &mut bool) {
        let Some(frame) = proto::decode_frame(data) else { return };
        match frame {
            proto::Frame::BoardHello(h) => {
                if h.proto != proto::PROTO_VERSION {
                    log::warn!("board protocol v{} != PC v{}", h.proto, proto::PROTO_VERSION);
                }
                let parsed = BoardSettings::from_proto(&h.settings);
                {
                    let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                    if g.board_gen != gen {
                        return;
                    }
                    if !h.fw.is_empty() { g.board_fw = h.fw; }
                    g.settings = Some(parsed);
                    g.settings_rev += 1;
                }
                if !h.id.is_empty() {
                    self.cfg.update_and_save(|c| {
                        if c.id.is_empty() { c.id = h.id; }
                    });
                }
                self.sync_media_watcher();
                self.sync_live_config();
                self.set_feeds_connected(true);
                self.fire_change();
            }
            proto::Frame::SettingsAck(a) => {
                if !a.ok {
                    log::warn!("board rejected settings update; re-syncing from board");
                    self.inner.lock().unwrap_or_else(|e| e.into_inner()).settings_rejects += 1;
                    self.push_outbox(proto::encode_frame(&proto::Frame::GetSettings));
                    self.fire_change();
                }
            }
            proto::Frame::BoardCmd(c) => {
                let cmd = c.cmd.as_str();
                if cmd == "refresh:val" {
                    self.trigger_feeds(false, false, true);
                } else if cmd == "refresh:all" {
                    self.trigger_feeds(true, true, true);
                } else if let Some(idx_s) = cmd.strip_prefix("macro:") {
                    if let Ok(idx) = idx_s.parse::<usize>() {
                        let act = self
                            .inner
                            .lock()
                            .unwrap_or_else(|e| e.into_inner())
                            .settings
                            .as_ref()
                            .and_then(|s| s.macros.get(idx))
                            .map(|m| m.action.clone())
                            .unwrap_or_default();
                        if !act.is_empty() && execute_action(&act, &self.discord) {
                            *fast_sync = true;
                            if act.starts_with("media:") {
                                self.media.nudge();
                            }
                        }
                    }
                } else if execute_media_cmd(cmd) {
                    *fast_sync = true;
                    self.media.nudge();
                }
            }
            _ => {}
        }
    }

    fn run_loop(&self) {
        let live_h = self.live.start();
        let media_h = self.media.start();
        let discord_h = self.discord.start();
        let feeds_h = self.spawn_feeds_thread();

        let mut telemetry = Telemetry::new();
        let mut game = GameWatcher::new();
        let mut fails = 0u32;

        while !self.stop.load(Ordering::Relaxed) {
            let (gen, ip, token) = {
                let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                (g.board_gen, g.board_ip.clone(), g.board_token.clone())
            };

            if ip.is_empty() || token.is_empty() {
                self.set_feeds_connected(false);
                self.live.set_game_running(false);
                self.media.set_enabled(false);
                self.set_status("unpaired");
                std::thread::sleep(Duration::from_millis(400));
                continue;
            }

            match WsClient::connect(&ip, &token, Duration::from_secs(3)) {
                Ok(mut ws) => {
                    fails = 0;
                    self.set_status("connected");
                    let mut next_tel = Instant::now();
                    let mut last_ping = Instant::now();
                    let mut sent_art: Option<(Option<(String, String)>, bool)> = None;
                    let mut fast_sync = false;

                    while !self.stop.load(Ordering::Relaxed) {
                        if self.inner.lock().unwrap_or_else(|e| e.into_inner()).board_gen != gen {
                            break;
                        }

                        // 1. Drain outbound UI/Feed binary frames (re-queue front on transient send error)
                        let mut io_err = false;
                        loop {
                            let msg = self.inner.lock().unwrap_or_else(|e| e.into_inner()).outbox.pop_front();
                            let Some(m) = msg else { break };
                            if let Err(e) = ws.send_binary(&m) {
                                log::info!("ws send failed: {e}");
                                self.inner.lock().unwrap_or_else(|e| e.into_inner()).outbox.push_front(m);
                                io_err = true;
                                break;
                            }
                        }
                        if io_err {
                            break;
                        }

                        // 2. Poll incoming WS frames (instant <10 ms button response!)
                        match ws.poll_frame(WS_POLL_SLICE) {
                            Ok(Some(WsFrame::Binary(bin))) => {
                                self.handle_ws_binary(&bin, gen, &mut fast_sync);
                                if fast_sync {
                                    next_tel = Instant::now() + FAST_SYNC_INTERVAL;
                                }
                            }
                            Ok(Some(_)) | Ok(None) => {}
                            Err(WsError::Unauthorized) => {
                                self.clear_token_if_gen(gen);
                                break;
                            }
                            Err(e) => {
                                log::info!("ws closed: {e}");
                                break;
                            }
                        }

                        // 3. Push PC telemetry + binary album art on schedule
                        let now = Instant::now();
                        if now >= next_tel {
                            fast_sync = false;
                            next_tel = now + TELEMETRY_INTERVAL;
                            let (mask, macros) = {
                                let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                                match g.settings {
                                    Some(ref s) => (s.screen_mask(), s.macros.clone()),
                                    None => (0xF7, Vec::new()),
                                }
                            };
                            let need_tel = (mask & (BIT_PC | BIT_MASCOT)) != 0;
                            let need_game = (mask & (BIT_VALORANT | BIT_LIVE)) != 0;
                            let need_art = (mask & BIT_MEDIA) != 0;
                            let need_audio = (mask & BIT_DECK) != 0
                                && macros.iter().any(|m| m.action == "media:mute" || m.action == "sys:mic_mute");
                            let need_discord = (mask & BIT_DECK) != 0
                                && macros.iter().any(|m| m.action.starts_with("discord:"));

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

                            let mut flags = 0u8;
                            if game_running {
                                flags |= proto::PC_FLAG_GAME_VAL;
                            }
                            if need_audio {
                                let ms = audio::get_mute_states();
                                if let Some(a) = ms.audio_muted {
                                    flags |= proto::PC_FLAG_HAS_AUDIO;
                                    if a { flags |= proto::PC_FLAG_AUDIO_MUTED; }
                                }
                                if let Some(m) = ms.mic_muted {
                                    flags |= proto::PC_FLAG_HAS_MIC;
                                    if m { flags |= proto::PC_FLAG_MIC_MUTED; }
                                }
                            }
                            if need_discord {
                                if let Some((dm, dd)) = self.discord.wire_state() {
                                    flags |= proto::PC_FLAG_HAS_DISCORD;
                                    if dm { flags |= proto::PC_FLAG_DISCORD_MUTE; }
                                    if dd { flags |= proto::PC_FLAG_DISCORD_DEAF; }
                                }
                            }

                            let pc_frame = proto::encode_frame(&proto::Frame::PcUpdate(proto::PcUpdate {
                                cpu: tel.cpu as f32,
                                cpu_t: tel.cpu_t as f32,
                                cpu_t_approx: tel.cpu_t_approx == Some(true),
                                gpu: tel.gpu as f32,
                                gpu_t: tel.gpu_t as f32,
                                ram: tel.ram as f32,
                                ram_gb: tel.ram_gb.clone(),
                                net_up: tel.net_up as f32,
                                net_down: tel.net_down as f32,
                                flags,
                                live: self.live.latest().as_ref().map(live_payload_to_proto),
                                media: self.media.latest().as_ref().map(media_payload_to_proto),
                            }));

                            if let Err(e) = ws.send_binary(&pc_frame) {
                                log::info!("ws pc push failed: {e}");
                                break;
                            }

                            if need_art {
                                let (art_key, art_bytes) = self.media.art_snapshot();
                                let sig = (art_key.clone(), !art_bytes.is_empty());
                                if sent_art.as_ref() != Some(&sig) {
                                    if art_bytes.is_empty() && art_key.is_none() && sent_art.is_none() {
                                        sent_art = Some(sig);
                                    } else {
                                        let mut bin = Vec::with_capacity(1 + art_bytes.len());
                                        bin.push(proto::OP_MEDIA_ART);
                                        bin.extend_from_slice(&art_bytes);
                                        if ws.send_binary(&bin).is_ok() {
                                            sent_art = Some(sig);
                                        }
                                    }
                                }
                            }

                            {
                                let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                                if g.board_gen == gen {
                                    g.telemetry = tel;
                                    g.game_running = game_running;
                                }
                            }
                        }

                        if last_ping.elapsed() >= Duration::from_secs(15) {
                            last_ping = Instant::now();
                            if ws.send_ping().is_err() {
                                break;
                            }
                        }
                    }

                    ws.close();
                    self.set_feeds_connected(false);
                    if self.inner.lock().unwrap_or_else(|e| e.into_inner()).status == "connected" {
                        self.set_status("searching");
                    }
                }
                Err(WsError::Unauthorized) => {
                    self.clear_token_if_gen(gen);
                    continue;
                }
                Err(e) => {
                    fails += 1;
                    if fails == 1 {
                        log::info!("board ws unreachable: {e}");
                    }
                    if fails >= 2 {
                        self.set_status("offline");
                    }
                }
            }

            // Interruptible reconnect sleep (1.5 s first retry, 4 s afterwards; no LAN auto-roaming)
            let wait_ms = if fails <= 1 { 1500 } else { 4000 };
            for _ in 0..(wait_ms / 100) {
                if self.stop.load(Ordering::Relaxed)
                    || self.inner.lock().unwrap_or_else(|e| e.into_inner()).board_gen != gen
                {
                    break;
                }
                std::thread::sleep(Duration::from_millis(100));
            }
        }

        self.live.stop();
        self.media.stop();
        self.discord.stop();
        let (_, cv) = &*self.feed_sig;
        cv.notify_all();
        let _ = live_h.join();
        let _ = media_h.join();
        let _ = discord_h.join();
        let _ = feeds_h.join();
    }

    fn clear_token_if_gen(&self, gen: u64) {
        log::warn!("board rejected the token: unpaired");
        let mut was_cur = false;
        {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.board_gen == gen {
                g.board_token.clear();
                g.board_gen += 1;
                g.settings = None;
                was_cur = true;
            }
        }
        if was_cur {
            self.cfg.update_and_save(|c| c.token.clear());
            self.live.set_game_running(false);
            self.set_status("unpaired");
        }
    }
}

fn live_payload_to_proto(lv: &LivePayload) -> proto::LiveData {
    proto::LiveData {
        pregame: lv.state == "PREGAME",
        map: lv.map.clone(),
        mode: lv.mode.clone(),
        ally: lv.ally.clamp(0, 99) as u8,
        enemy: lv.enemy.clamp(0, 99) as u8,
        players: lv
            .players
            .iter()
            .take(10)
            .map(|p| proto::LivePlayer {
                agent: p.a.clone(),
                kd: p.k as f32,
                tier: p.r.clamp(0, 27) as u8,
                peak: p.p.clamp(0, 27) as u8,
                ally: p.t == 0,
                me: p.me != 0,
            })
            .collect(),
    }
}

fn media_payload_to_proto(md: &MediaPayload) -> proto::MediaData {
    proto::MediaData {
        playing: md.playing,
        title: md.title.clone(),
        artist: md.artist.clone(),
        pos: md.pos.min(36_000) as u16,
        dur: md.dur.min(36_000) as u16,
    }
}

fn weather_json_to_proto(doc: &Value) -> proto::WeatherUpdate {
    let mut w = proto::WeatherUpdate {
        valid: doc.get("valid").and_then(|v| v.as_bool()).unwrap_or(false),
        temp: doc.get("temp").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32,
        feels: doc.get("feels").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32,
        humidity: doc.get("humidity").and_then(|v| v.as_i64()).unwrap_or(0).clamp(0, 100) as u8,
        wind: doc.get("wind").and_then(|v| v.as_f64()).unwrap_or(0.0).max(0.0) as f32,
        code: doc.get("code").and_then(|v| v.as_i64()).unwrap_or(0).clamp(i16::MIN as i64, i16::MAX as i64) as i16,
        is_day: doc.get("is_day").and_then(|v| v.as_bool()).unwrap_or(true),
        error: doc.get("error").and_then(|v| v.as_str()).unwrap_or("").into(),
        ..Default::default()
    };
    if let Some(days) = doc.get("days").and_then(|v| v.as_array()) {
        for (i, d) in days.iter().take(3).enumerate() {
            w.days[i] = proto::ForecastDay {
                wday: d.get("wday").and_then(|v| v.as_i64()).unwrap_or(-1).clamp(-1, 6) as i8,
                code: d.get("code").and_then(|v| v.as_i64()).unwrap_or(0).clamp(i16::MIN as i64, i16::MAX as i64) as i16,
                tmin: d.get("tmin").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32,
                tmax: d.get("tmax").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32,
            };
        }
    }
    w
}

fn tickers_json_to_proto(doc: &Value) -> proto::TickersUpdate {
    let mut items = Vec::new();
    if let Some(arr) = doc.get("items").and_then(|v| v.as_array()) {
        for o in arr.iter().take(4) {
            let price = o.get("price").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32;
            let hist = o
                .get("hist")
                .and_then(|v| v.as_array())
                .map(|a| {
                    a.iter()
                        .take(24)
                        .map(|x| x.as_f64().unwrap_or(price as f64) as f32)
                        .collect()
                })
                .unwrap_or_default();
            items.push(proto::TickerItem {
                id: o.get("id").and_then(|v| v.as_str()).unwrap_or("").into(),
                valid: o.get("valid").and_then(|v| v.as_bool()).unwrap_or(false),
                is_fiat: o.get("fiat").and_then(|v| v.as_bool()).unwrap_or(false),
                price,
                chg: o.get("chg").and_then(|v| v.as_f64()).unwrap_or(0.0) as f32,
                has_chg: o.get("has_chg").and_then(|v| v.as_bool()).unwrap_or(false),
                hist,
            });
        }
    }
    proto::TickersUpdate { items }
}

fn valorant_json_to_proto(doc: &Value) -> proto::ValorantUpdate {
    let mut v = proto::ValorantUpdate {
        busy: false,
        configured: doc.get("cfg").and_then(|x| x.as_bool()).unwrap_or(false),
        valid: doc.get("valid").and_then(|x| x.as_bool()).unwrap_or(false),
        rank: doc.get("rank").and_then(|x| x.as_str()).unwrap_or("UNRATED").into(),
        tier: doc.get("tier").and_then(|x| x.as_i64()).unwrap_or(0).clamp(0, 27) as u8,
        rr: doc.get("rr").and_then(|x| x.as_i64()).unwrap_or(0).clamp(0, 2000) as u16,
        last_change: doc.get("last_change").and_then(|x| x.as_i64()).unwrap_or(0).clamp(-200, 200) as i16,
        has_matches: doc.get("has_matches").and_then(|x| x.as_bool()).unwrap_or(false),
        kd: doc.get("kd").and_then(|x| x.as_f64()).unwrap_or(0.0) as f32,
        hs: doc.get("hs").and_then(|x| x.as_f64()).unwrap_or(0.0) as f32,
        winrate: doc.get("wr").and_then(|x| x.as_i64()).unwrap_or(0).clamp(0, 100) as u8,
        sess_w: doc.get("sw").and_then(|x| x.as_i64()).unwrap_or(0).clamp(0, 99) as u8,
        sess_l: doc.get("sl").and_then(|x| x.as_i64()).unwrap_or(0).clamp(0, 99) as u8,
        sess_valid: doc.get("svalid").and_then(|x| x.as_bool()).unwrap_or(false),
        sess_rr: doc.get("srr").and_then(|x| x.as_i64()).unwrap_or(0).clamp(-9999, 9999) as i16,
        sess_rr_valid: doc.get("srr_valid").and_then(|x| x.as_bool()).unwrap_or(false),
        act_delta: doc.get("act_delta").and_then(|x| x.as_i64()).unwrap_or(0).clamp(-9999, 9999) as i16,
        last5: [-1; 5],
        rr_hist: doc
            .get("rr_hist")
            .and_then(|x| x.as_array())
            .map(|a| a.iter().take(20).map(|n| n.as_i64().unwrap_or(0).clamp(0, 30000) as i16).collect())
            .unwrap_or_default(),
        error: doc.get("error").and_then(|x| x.as_str()).unwrap_or("").into(),
    };
    if let Some(arr) = doc.get("last5").and_then(|x| x.as_array()) {
        for (i, slot) in v.last5.iter_mut().enumerate() {
            if let Some(val) = arr.get(i).and_then(|x| x.as_i64()) {
                *slot = val.clamp(-1, 2) as i8;
            }
        }
    }
    v
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_board_settings_proto_roundtrip() {
        let mut s = BoardSettings::default();
        s.lang = "uk".into();
        s.city = "Київ".into();
        s.custom_colors[0] = "#abcdef".into();
        let p = s.to_proto();
        let back = BoardSettings::from_proto(&p);
        assert_eq!(back.lang, "uk");
        assert_eq!(back.city, "Київ");
        assert_eq!(back.custom_colors[0], "#abcdef");
        assert_eq!(back.macros.len(), 6);
        assert_eq!(back.screens.len(), 8);
    }
}
