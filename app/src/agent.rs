//! v3 binary WebSocket coordinator bridging Windows sensors/media/audio/Discord/VALORANT/feeds to the CYD display.

use std::collections::VecDeque;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};

use crate::audio;
use crate::autostart;
use crate::config::{feeds_cache_path, SharedConfig, SLIDE_SECS};
use crate::discord::{DiscordLink, DiscordSnapshot};
use crate::feeds::{FeedCache, FeedClient};
use crate::i18n::set_lang;
use crate::macros::{execute_action, execute_media_cmd};
use crate::media::MediaWatcher;
use crate::protocol_gen::{self as proto, BoardSettings};
use crate::telemetry::{PcTelemetry, Telemetry};
use crate::updater::Updater;
use crate::utils::normalize_host;
use crate::valorant::{GameWatcher, LiveMatch};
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
const ECOFLOW_EVERY: Duration = Duration::from_secs(30);
const FEED_RETRY: Duration = Duration::from_secs(60);
const MAX_OUTBOX: usize = 32;

impl BoardSettings {
    pub fn screen_mask(&self) -> u8 {
        let mask = self.screens.iter().filter(|s| s.on && s.id < 8).fold(0u8, |m, s| m | 1 << s.id);
        if mask == 0 { 1 } else { mask }
    }
}

/// `supported` = the firmware has the screen; `on` is the board's own state.
#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct EcoflowSnapshot {
    pub supported: bool,
    pub on: bool,
    pub online: bool,
    /// Last reading: charge, watts in, watts out.
    pub reading: Option<(u8, u16, u16)>,
    pub error: String,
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
    pub ecoflow: EcoflowSnapshot,
    pub settings: Option<BoardSettings>,
    pub settings_rev: u64,
    pub settings_rejects: u64,
}

#[derive(Default)]
struct FeedTrigger {
    connected: bool,
    conn_gen: u64,
    force_weather: bool,
    force_tickers: bool,
    force_val: bool,
    force_eco: bool,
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
    ecoflow: EcoflowSnapshot,
    game_running: bool,
    outbox: VecDeque<Vec<u8>>,
    on_change: Vec<Arc<dyn Fn() + Send + Sync>>,
}

impl AgentInner {
    /// Queues a frame for the board; the oldest one is dropped when the board is away for long.
    fn enqueue(&mut self, msg: Vec<u8>) {
        if self.outbox.len() >= MAX_OUTBOX {
            self.outbox.pop_front();
        }
        self.outbox.push_back(msg);
    }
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
    pub updater: Updater,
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
            ecoflow: EcoflowSnapshot::default(),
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

        let inner_upd = inner.clone();
        let updater = Updater::new(Arc::new(move || {
            let cbs = inner_upd.lock().unwrap_or_else(|e| e.into_inner()).on_change.clone();
            for cb in cbs {
                cb();
            }
        }));

        Self {
            cfg,
            inner,
            feed_sig: Default::default(),
            stop: Arc::new(AtomicBool::new(false)),
            discord,
            live,
            media,
            updater,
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
            if lv.pregame {
                ("pregame".into(), None)
            } else {
                ("match".into(), Some((lv.ally.into(), lv.enemy.into())))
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
            ecoflow: g.ecoflow.clone(),
            settings: g.settings.clone(),
            settings_rev: g.settings_rev,
            settings_rejects: g.settings_rejects,
        }
    }

    fn push_outbox(&self, msg: Vec<u8>) {
        self.inner.lock().unwrap_or_else(|e| e.into_inner()).enqueue(msg);
    }

    pub fn set_live_enabled(&self, enabled: bool) {
        self.live.set_enabled(enabled);
        self.cfg.update_and_save(|c| c.live = enabled);
        self.fire_change();
    }

    pub fn set_slideshow(&self, on: bool, secs: i64) {
        self.cfg.update_and_save(|c| {
            c.slideshow = on;
            c.slide_secs = secs.clamp(*SLIDE_SECS.start(), *SLIDE_SECS.end());
        });
        self.push_slideshow();
        self.fire_change();
    }

    /// The board keeps this only while connected, so it is sent again after every hello.
    fn push_slideshow(&self) {
        let c = self.cfg.snapshot();
        let msg = proto::Slideshow { on: c.slideshow, secs: c.slide_secs as u16 };
        self.push_outbox(proto::encode_frame(&proto::ToBoard::Slideshow(msg)));
    }

    pub fn set_autostart(&self, enabled: bool) {
        if let Err(e) = autostart::set_enabled(enabled) {
            log::warn!("autostart failed: {e}");
        }
        self.fire_change();
    }

    pub fn set_lang_choice(&self, lang: &str) {
        set_lang(lang);
        self.cfg.update_and_save(|c| c.lang = lang.to_string());
        self.fire_change();
    }

    pub fn set_board_variant(&self, variant: &str) {
        if variant != "cyd2usb" && variant != "cyd" {
            return;
        }
        self.cfg.update_and_save(|c| c.board_variant = variant.to_string());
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

    /// Empty `access` or `secret` keep the saved key. The station itself is looked up by the feeds thread.
    pub fn save_ecoflow(&self, access: String, secret: String, sn: String) {
        self.cfg.update_and_save(|c| {
            if !access.is_empty() {
                c.eco_access = access;
            }
            if !secret.is_empty() {
                c.eco_secret = secret;
            }
            c.eco_sn = sn;
            c.eco_host = -1;
        });
        self.reset_ecoflow_reading();
        self.trigger_ecoflow();
        self.fire_change();
    }

    pub fn clear_ecoflow(&self) {
        self.cfg.update_and_save(|c| {
            c.eco_access.clear();
            c.eco_secret.clear();
            c.eco_sn.clear();
            c.eco_host = -1;
            c.eco_pending = true;
        });
        self.reset_ecoflow_reading();
        self.push_ecoflow_keys();
        self.fire_change();
    }

    pub fn set_ecoflow_screen(&self, on: bool) {
        let msg = proto::EcoflowSettings { on, ..Default::default() };
        self.push_outbox(proto::encode_frame(&proto::ToBoard::EcoflowSettings(msg)));
        self.trigger_ecoflow();
    }

    fn reset_ecoflow_reading(&self) {
        let e = &mut self.inner.lock().unwrap_or_else(|e| e.into_inner()).ecoflow;
        e.reading = None;
        e.error.clear();
    }

    /// Hands the keys (or their removal) to a connected board; otherwise they wait for its next hello.
    fn push_ecoflow_keys(&self) {
        let c = self.cfg.snapshot();
        {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            if g.status != "connected" || !g.ecoflow.supported {
                return;
            }
            let msg = proto::EcoflowSettings {
                on: c.ecoflow_configured(),
                set_keys: true,
                host: c.eco_host.max(0) as u8,
                access: c.eco_access,
                secret: c.eco_secret,
                sn: c.eco_sn,
            };
            g.enqueue(proto::encode_frame(&proto::ToBoard::EcoflowSettings(msg)));
        }
        self.cfg.update_and_save(|c| c.eco_pending = false);
    }

    fn trigger_ecoflow(&self) {
        let (l, cv) = &*self.feed_sig;
        l.lock().unwrap_or_else(|e| e.into_inner()).force_eco = true;
        cv.notify_all();
    }

    /// Reads the station and passes it to the board. Looks the station up first when that was not done yet.
    fn update_ecoflow(&self, feeds: &FeedClient) {
        let mut c = self.cfg.snapshot();
        let up = if c.eco_host < 0 || c.eco_sn.is_empty() {
            match feeds.find_ecoflow(&c.eco_access, &c.eco_secret, &c.eco_sn) {
                Ok((host, sn)) => {
                    let mut stale = false;
                    self.cfg.update_and_save(|cur| {
                        // The keys may have been changed during the lookup.
                        stale = cur.eco_access != c.eco_access || cur.eco_secret != c.eco_secret || cur.eco_sn != c.eco_sn;
                        if !stale {
                            cur.eco_host = host;
                            cur.eco_sn = sn.clone();
                            cur.eco_pending = true;
                        }
                    });
                    if stale {
                        return;
                    }
                    (c.eco_host, c.eco_sn) = (host, sn);
                    self.push_ecoflow_keys();
                    feeds.fetch_ecoflow(c.eco_host, &c.eco_access, &c.eco_secret, &c.eco_sn)
                }
                Err(error) => proto::EcoflowUpdate { error, ..Default::default() },
            }
        } else {
            feeds.fetch_ecoflow(c.eco_host, &c.eco_access, &c.eco_secret, &c.eco_sn)
        };
        let now = self.cfg.snapshot();
        if now.eco_access != c.eco_access || now.eco_secret != c.eco_secret || now.eco_sn != c.eco_sn {
            return;
        }
        if !up.error.is_empty() {
            log::warn!("ecoflow: {}", up.error);
        }
        {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            g.ecoflow.error = up.error.clone();
            if up.valid {
                g.ecoflow.reading = Some((up.soc, up.in_w, up.out_w));
                g.ecoflow.online = up.online;
            }
            g.enqueue(proto::encode_frame(&proto::ToBoard::EcoflowUpdate(up)));
        }
        self.fire_change();
    }

    pub fn push_settings(&self, s: BoardSettings, preview: bool) -> bool {
        let payload = proto::encode_frame(&proto::ToBoard::SettingsPush(proto::SettingsPush {
            preview,
            settings: s.clone(),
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
            g.enqueue(payload);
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
            g.enqueue(frame);
        }
        self.fire_change();
    }

    pub fn trigger_touch_cal(&self) {
        self.push_outbox(proto::encode_frame(&proto::ToBoard::TriggerTouchCal));
    }

    pub fn refresh_all_feeds(&self) {
        self.trigger_feeds(true, true, true);
        self.trigger_ecoflow();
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
            g.conn_gen += 1;
            g.force_weather = true;
            g.force_tickers = true;
            g.force_val = true;
            g.force_eco = true;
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
            g.ecoflow = EcoflowSnapshot::default();
            g.outbox.clear();
            g.status = "searching".into();
        }
        self.live.set_game_running(false);
        self.updater.clear_detected_variant();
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

    fn spawn_startup_update_check(&self) {
        let me = self.clone();
        std::thread::Builder::new()
            .name("update-startup".into())
            .spawn(move || {
                for _ in 0..30 {
                    if me.stop.load(Ordering::Relaxed) {
                        return;
                    }
                    std::thread::sleep(Duration::from_millis(100));
                }
                if !me.stop.load(Ordering::Relaxed) {
                    me.updater.check_async();
                }
            })
            .ok();
    }

    fn feeds_loop(&self) {
        let feeds = FeedClient::new();
        let cache_file = feeds_cache_path();
        let mut cache = FeedCache::load(&cache_file);
        let mut pushed_gen = 0u64;
        let mut next_wx: Option<Instant> = None;
        let mut next_tk: Option<Instant> = None;
        let mut next_val: Option<Instant> = None;
        let mut next_eco: Option<Instant> = None;

        while !self.stop.load(Ordering::Relaxed) {
            let (connected, conn_gen, fw, ft, fv, fe) = {
                let (l, cv) = &*self.feed_sig;
                let mut g = l.lock().unwrap_or_else(|e| e.into_inner());
                if !g.connected && !self.stop.load(Ordering::Relaxed) {
                    let _ = cv.wait_timeout(g, Duration::from_secs(2));
                    continue;
                }
                let res = (g.connected, g.conn_gen, g.force_weather, g.force_tickers, g.force_val, g.force_eco);
                g.force_weather = false;
                g.force_tickers = false;
                g.force_val = false;
                g.force_eco = false;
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
            let need_wx = mask & BIT_WEATHER != 0 || s.night_clock || s.pc_off_clock;

            if conn_gen != pushed_gen {
                pushed_gen = conn_gen;
                if need_wx {
                    if let Some(wx) = cache.weather_for(s.lat, s.lon) {
                        self.push_outbox(proto::encode_frame(&proto::ToBoard::WeatherUpdate(wx)));
                    }
                }
                if mask & BIT_TICKER != 0 {
                    if let Some(tk) = cache.tickers_for(&s.tickers) {
                        self.push_outbox(proto::encode_frame(&proto::ToBoard::TickersUpdate(tk)));
                    }
                }
                if mask & BIT_VALORANT != 0 {
                    let c = self.cfg.snapshot();
                    if c.valorant_configured() {
                        if let Some(val) = cache.val_for(&c.riot_region, &c.riot_name, &c.riot_tag) {
                            self.push_outbox(proto::encode_frame(&proto::ToBoard::ValorantUpdate(val)));
                        }
                    }
                }
            }

            let now = Instant::now();

            if need_wx && (fw || next_wx.is_none_or(|t| now >= t)) {
                let wx = feeds.fetch_weather(s.lat, s.lon);
                let ok = wx.valid;
                if ok {
                    cache.put_weather(s.lat, s.lon, &wx);
                    cache.save(&cache_file);
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::WeatherUpdate(wx)));
                } else if cache.weather_for(s.lat, s.lon).is_none() {
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::WeatherUpdate(wx)));
                }
                next_wx = Some(Instant::now() + if ok { WEATHER_EVERY } else { FEED_RETRY });
            }

            if self.stop.load(Ordering::Relaxed) {
                break;
            }

            if (mask & BIT_TICKER != 0) && (ft || next_tk.is_none_or(|t| Instant::now() >= t)) {
                let mut tk = feeds.fetch_tickers(&s.tickers);
                let had_cached = cache.tickers_for(&s.tickers).is_some();
                let got_live = cache.merge_tickers(&mut tk);
                if got_live {
                    cache.save(&cache_file);
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::TickersUpdate(tk)));
                } else if !had_cached || ft {
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::TickersUpdate(tk)));
                }
                next_tk = Some(Instant::now() + if got_live { TICKERS_EVERY } else { FEED_RETRY });
            }

            if self.stop.load(Ordering::Relaxed) {
                break;
            }

            if (mask & BIT_VALORANT != 0) && (fv || next_val.is_none_or(|t| Instant::now() >= t)) {
                let c = self.cfg.snapshot();
                let cached_val = if c.valorant_configured() {
                    cache.val_for(&c.riot_region, &c.riot_name, &c.riot_tag)
                } else {
                    None
                };
                if c.valorant_configured() && (fv || cached_val.is_none()) {
                    let busy = proto::ValorantUpdate { busy: true, ..Default::default() };
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::ValorantUpdate(busy)));
                }
                let val = feeds.fetch_valorant(&c.riot_region, &c.riot_name, &c.riot_tag, &c.henrik_key);
                let ok = val.valid || !val.configured;
                if val.valid {
                    cache.put_val(&c.riot_region, &c.riot_name, &c.riot_tag, &val);
                    cache.save(&cache_file);
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::ValorantUpdate(val)));
                } else if let Some(mut cached) = cached_val.filter(|_| val.configured) {
                    cached.error = val.error;
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::ValorantUpdate(cached)));
                } else {
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::ValorantUpdate(val)));
                }
                next_val = Some(Instant::now() + if ok { VAL_EVERY } else { FEED_RETRY });
            }

            if self.stop.load(Ordering::Relaxed) {
                break;
            }

            let eco = self.inner.lock().unwrap_or_else(|e| e.into_inner()).ecoflow.clone();
            let c = self.cfg.snapshot();
            // A lookup runs with the screen off too: the board turns it on when it gets the keys.
            let eco_wanted = eco.supported && c.ecoflow_configured() && (eco.on || c.eco_host < 0 || c.eco_pending);
            if eco_wanted && (fe || next_eco.is_none_or(|t| Instant::now() >= t)) {
                self.update_ecoflow(&feeds);
                next_eco = Some(Instant::now() + ECOFLOW_EVERY);
            }

            let (l, cv) = &*self.feed_sig;
            let g = l.lock().unwrap_or_else(|e| e.into_inner());
            if !g.force_weather && !g.force_tickers && !g.force_val && !g.force_eco && !self.stop.load(Ordering::Relaxed) {
                let _ = cv.wait_timeout(g, Duration::from_secs(5));
            }
        }
    }

    fn handle_ws_binary(&self, data: &[u8], gen: u64, fast_sync: &mut bool) {
        let Some(frame) = proto::decode_frame(data) else { return };
        match frame {
            proto::ToPc::BoardHello(h) => {
                if h.proto != proto::PROTO_VERSION {
                    log::warn!("board protocol v{} != PC v{}", h.proto, proto::PROTO_VERSION);
                }
                let (ip, fw) = {
                    let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                    if g.board_gen != gen {
                        return;
                    }
                    if !h.fw.is_empty() { g.board_fw = h.fw; }
                    g.settings = Some(h.settings);
                    // Older firmware sends no EcoflowInfo after this.
                    g.ecoflow.supported = false;
                    g.settings_rev += 1;
                    (g.board_ip.clone(), g.board_fw.clone())
                };
                if !h.id.is_empty() {
                    self.cfg.update_and_save(|c| {
                        if c.id.is_empty() { c.id = h.id; }
                    });
                }
                self.sync_media_watcher();
                self.sync_live_config();
                self.push_slideshow();
                self.set_feeds_connected(true);
                self.updater.on_board_fw_updated(&fw);
                self.updater.detect_board_variant(ip);
                self.fire_change();
            }
            proto::ToPc::SettingsAck(a) => {
                if !a.ok {
                    log::warn!("board rejected settings update; re-syncing from board");
                    self.inner.lock().unwrap_or_else(|e| e.into_inner()).settings_rejects += 1;
                    self.push_outbox(proto::encode_frame(&proto::ToBoard::GetSettings));
                    self.fire_change();
                }
            }
            proto::ToPc::EcoflowInfo(i) => {
                {
                    let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                    if g.board_gen != gen {
                        return;
                    }
                    g.ecoflow.supported = true;
                    g.ecoflow.on = i.on;
                }
                let c = self.cfg.snapshot();
                let ready = c.ecoflow_configured() && c.eco_host >= 0;
                if ready && (c.eco_pending || !i.configured) || c.eco_pending && !c.ecoflow_configured() {
                    self.push_ecoflow_keys();
                }
                self.trigger_ecoflow();
                self.fire_change();
            }
            proto::ToPc::BoardCmd(c) => {
                let cmd = c.cmd.as_str();
                if cmd == "refresh:val" {
                    self.trigger_feeds(false, false, true);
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
        }
    }

    fn run_loop(&self) {
        let live_h = self.live.start();
        let media_h = self.media.start();
        let discord_h = self.discord.start();
        let feeds_h = self.spawn_feeds_thread();
        self.spawn_startup_update_check();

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
                                    None => (0xF7, Default::default()),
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

                            let pc_frame = proto::encode_frame(&proto::ToBoard::PcUpdate(proto::PcUpdate {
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
                                live: self.live.latest(),
                                media: self.media.latest(),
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_ecoflow_keys_reach_the_board_once() {
        let path = std::env::temp_dir().join(format!("cyd_eco_test_{}.json", uuid::Uuid::new_v4().as_simple()));
        let cfg = SharedConfig::load_from(path.clone());
        cfg.update_and_save(|c| {
            (c.eco_access, c.eco_secret, c.eco_sn) = ("a".into(), "s".into(), "R331A".into());
            c.eco_host = 1;
        });
        let agent = Agent::new(cfg);
        agent.inner.lock().unwrap().status = "connected".into();
        let info = |configured: bool| {
            agent.handle_ws_binary(&[proto::OP_ECOFLOW_INFO, 1, u8::from(configured)], 1, &mut false);
            agent.inner.lock().unwrap().outbox.drain(..).collect::<Vec<_>>()
        };
        let keys = |on, host, access: &str, secret: &str, sn: &str| {
            let msg = proto::EcoflowSettings { on, set_keys: true, host, access: access.into(), secret: secret.into(), sn: sn.into() };
            vec![proto::encode_frame(&proto::ToBoard::EcoflowSettings(msg))]
        };
        assert_eq!(info(false), keys(true, 1, "a", "s", "R331A"), "a board without keys gets them");
        assert!(info(true).is_empty(), "and only once");

        // Removed while the board was away: it hears about it when it is back.
        agent.inner.lock().unwrap().status = "offline".into();
        agent.clear_ecoflow();
        agent.inner.lock().unwrap().status = "connected".into();
        assert_eq!(info(true), keys(false, 0, "", "", ""));
        assert!(info(false).is_empty());
        let _ = std::fs::remove_file(path);
    }
}
