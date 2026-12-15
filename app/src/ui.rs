//! Native dark egui Control Center v2:
//! - Status & Live Metrics + collapsible optional Integrations (Discord RPC, VALORANT Live)
//! - Full Display settings (Location/Weather, Brightness/Night Clock, Rotation 0-270, Themes/Palette, Screens order)
//! - Macro Pad (6 slots + custom 32x32 RGB565 icon upload over binary WS) & Tickers (4 slots)
//! - VALORANT Stats config (Riot ID & HenrikDev key kept strictly on PC, pushed over WS)
//! - Step-by-step Board Pairing

use std::collections::VecDeque;
use std::sync::mpsc::{self, Receiver};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use eframe::egui::{self, Color32, CornerRadius, Frame, Margin, RichText, Stroke, Vec2, ViewportCommand};
#[cfg(windows)]
use eframe::egui::{FontData, FontDefinitions, FontFamily};

use crate::agent::{Agent, AgentSnapshot, BoardSettings};
use crate::autostart;
use crate::board::{discover_boards, BoardClient, BoardError, DiscoveredBoard};
use crate::config::{log_path, APP_NAME, APP_VERSION};
use crate::i18n::{current_lang, tr, tr_fmt, Lang};
use crate::icon::render_rgba;
use crate::media::encode_album_art;
use crate::single_instance;
use crate::tray::{TrayAction, TrayController};
use crate::utils::{format_game, format_status, normalize_host, open_board_panel, open_folder, pc_hostname, PIN_LENGTH};

const BG: Color32 = Color32::from_rgb(0x0b, 0x0d, 0x12);
const CARD: Color32 = Color32::from_rgb(0x12, 0x15, 0x1e);
const ELEV: Color32 = Color32::from_rgb(0x19, 0x1d, 0x29);
const BORDER: Color32 = Color32::from_rgb(0x23, 0x28, 0x3a);
const TEXT: Color32 = Color32::from_rgb(0xee, 0xf1, 0xf8);
const SUB: Color32 = Color32::from_rgb(0x9a, 0xa3, 0xb8);
const MUTED: Color32 = Color32::from_rgb(0x67, 0x70, 0x89);
const ACCENT: Color32 = Color32::from_rgb(0x7c, 0x9c, 0xff);
const GREEN: Color32 = Color32::from_rgb(0x34, 0xd3, 0x99);
const AMBER: Color32 = Color32::from_rgb(0xfb, 0xbf, 0x24);
const RED: Color32 = Color32::from_rgb(0xf8, 0x71, 0x71);
const CPU_COL: Color32 = Color32::from_rgb(0x89, 0xdc, 0xeb);
const GPU_COL: Color32 = Color32::from_rgb(0xa7, 0x8b, 0xfa);
const RAM_COL: Color32 = Color32::from_rgb(0xfb, 0xbf, 0x24);

const CITY_PRESETS: &[(&str, f64, f64, &str)] = &[
    ("Kyiv", 50.4501, 30.5234, "EET-2EEST,M3.5.0/3,M10.5.0/4"),
    ("Lviv", 49.8397, 24.0297, "EET-2EEST,M3.5.0/3,M10.5.0/4"),
    ("Warsaw", 52.2297, 21.0122, "CET-1CEST,M3.5.0/2,M10.5.0/3"),
    ("Berlin", 52.5200, 13.4050, "CET-1CEST,M3.5.0/2,M10.5.0/3"),
    ("London", 51.5074, -0.1278, "GMT0BST,M3.5.0/1,M10.5.0/2"),
    ("New York", 40.7128, -74.0060, "EST5EDT,M3.2.0,M11.1.0"),
    ("Tokyo", 35.6762, 139.6503, "JST-9"),
];

const SCREEN_NAMES: &[&str] = &[
    "Weather", "PC Monitor", "Valorant", "Live Match", "Media", "Macro Deck", "Tickers", "Bongo Cat",
];

const THEME_NAMES: &[&str] = &["Catppuccin", "VALORANT", "Pure Black", "Nord", "Custom"];
const COLOR_LABELS: &[&str] = &["Bg", "Card", "Text", "Accent 1", "Accent 2"];
const MACRO_COLOR_NAMES: &[&str] = &["Blue", "Mauve", "Red", "Green", "Peach", "Teal"];
const MACRO_ICON_NAMES: &[&str] = &[
    "Microphone", "Screenshot", "Clip / Movie", "Lock", "Play / Pause", "Bell", "Volume", "Settings",
    "Refresh", "Keyboard", "Discord", "Spotify", "OBS", "YouTube", "Steam", "Browser",
    "Headphones", "Camera", "Video", "Next Track", "Prev Track", "Stop", "Desktop", "Broadcast",
    "Power", "Moon", "Bulb", "Sun", "Terminal", "Folder", "Calculator", "Clipboard",
    "Copy", "Search", "Home", "Mail", "Message", "Code", "Gamepad", "Eye",
    "Wi-Fi", "Bolt", "Star", "Heart", "Twitch", "Chrome", "Telegram", "GitHub", "VS Code",
];
const MAX_ICON_FILE_BYTES: u64 = 4 * 1024 * 1024;
const ACTION_PRESETS: &[(&str, &str)] = &[
    ("Mic Mute", "sys:mic_mute"),
    ("Audio Mute", "media:mute"),
    ("Play / Pause", "media:play_pause"),
    ("Next Track", "media:next"),
    ("Prev Track", "media:prev"),
    ("Discord Mute", "discord:mute"),
    ("Discord Deafen", "discord:deafen"),
    ("Screenshot", "hotkey:win+shift+s"),
    ("Save Clip", "hotkey:alt+f10"),
    ("Lock PC", "hotkey:win+l"),
];
const TICKER_PRESETS: &[&str] = &[
    "BTC", "ETH", "SOL", "TON", "BNB", "XRP", "DOGE", "LTC", "USD/UAH", "EUR/UAH", "EUR/USD", "USD/PLN",
];

#[derive(Clone, Copy, PartialEq, Eq)]
enum ViewMode {
    Dashboard,
    Pairing,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Tab {
    Status,
    Display,
    Deck,
    Valorant,
}

enum PairOpMsg {
    CodeShown(Result<(), String>),
    Paired(Result<(String, String, String), String>),
}

pub fn run_gui(agent: Agent, start_visible: bool) -> eframe::Result<()> {
    let icon_rgba = render_rgba(64, None);
    let viewport = egui::ViewportBuilder::default()
        .with_title(APP_NAME)
        .with_inner_size([520.0, 620.0])
        .with_min_inner_size([460.0, 500.0])
        .with_visible(start_visible)
        .with_icon(egui::IconData { rgba: icon_rgba, width: 64, height: 64 });

    eframe::run_native(
        APP_NAME,
        eframe::NativeOptions { viewport, ..Default::default() },
        Box::new(move |cc| {
            setup_fonts_and_style(&cc.egui_ctx);
            let hwnd = extract_hwnd(cc);
            enable_windows_dark_titlebar(hwnd);
            if !start_visible {
                set_window_cloaked(hwnd, true);
            }
            Ok(Box::new(ControlCenterApp::new(cc, agent, start_visible, hwnd)))
        }),
    )
}

fn setup_fonts_and_style(ctx: &egui::Context) {
    #[cfg(windows)]
    {
        if let Ok(bytes) = std::fs::read(r"C:\Windows\Fonts\segoeui.ttf") {
            let mut fonts = FontDefinitions::default();
            fonts.font_data.insert("segoeui".to_owned(), Arc::new(FontData::from_owned(bytes)));
            fonts.families.entry(FontFamily::Proportional).or_default().insert(0, "segoeui".to_owned());
            if let Ok(mono) = std::fs::read(r"C:\Windows\Fonts\consola.ttf") {
                fonts.font_data.insert("consola".to_owned(), Arc::new(FontData::from_owned(mono)));
                fonts.families.entry(FontFamily::Monospace).or_default().insert(0, "consola".to_owned());
            }
            ctx.set_fonts(fonts);
        }
    }

    let mut vis = egui::Visuals::dark();
    vis.panel_fill = BG;
    vis.window_fill = BG;
    vis.faint_bg_color = ELEV;
    vis.extreme_bg_color = ELEV;
    vis.widgets.noninteractive.bg_fill = CARD;
    vis.widgets.noninteractive.bg_stroke = Stroke::new(1.0, BORDER);
    vis.widgets.noninteractive.fg_stroke = Stroke::new(1.0, TEXT);
    vis.widgets.inactive.bg_fill = ELEV;
    vis.widgets.inactive.bg_stroke = Stroke::new(1.0, BORDER);
    vis.widgets.inactive.fg_stroke = Stroke::new(1.0, TEXT);
    vis.widgets.hovered.bg_fill = Color32::from_rgb(0x23, 0x28, 0x3a);
    vis.widgets.hovered.bg_stroke = Stroke::new(1.0, ACCENT);
    vis.widgets.active.bg_fill = ACCENT;
    vis.widgets.active.fg_stroke = Stroke::new(1.0, BG);
    vis.selection.bg_fill = ACCENT.linear_multiply(0.35);
    vis.selection.stroke = Stroke::new(1.0, ACCENT);
    ctx.set_visuals(vis);
}

fn extract_hwnd(_cc: &eframe::CreationContext<'_>) -> isize {
    #[cfg(windows)]
    {
        use raw_window_handle::{HasWindowHandle, RawWindowHandle};
        if let Ok(handle) = _cc.window_handle() {
            if let RawWindowHandle::Win32(h) = handle.as_raw() {
                return h.hwnd.get();
            }
        }
    }
    0
}

fn wake_win32_window(_hwnd: isize, _show_win: bool) {
    #[cfg(windows)]
    if _hwnd != 0 {
        use windows::Win32::Foundation::{HWND, LPARAM, WPARAM};
        use windows::Win32::UI::WindowsAndMessaging::{
            PostMessageW, SetForegroundWindow, ShowWindowAsync, SW_SHOWNORMAL, WM_PAINT,
        };
        let h = HWND(_hwnd as *mut _);
        unsafe {
            if _show_win {
                set_window_cloaked(_hwnd, false);
                let _ = ShowWindowAsync(h, SW_SHOWNORMAL);
                let _ = SetForegroundWindow(h);
            }
            // Win32 RedrawWindow skips WM_PAINT on SW_HIDE windows; posting WM_PAINT wakes winit even while hidden.
            let _ = PostMessageW(h, WM_PAINT, WPARAM(0), LPARAM(0));
        }
    }
}

fn set_window_cloaked(_hwnd: isize, _cloaked: bool) {
    #[cfg(windows)]
    if _hwnd != 0 {
        use windows::Win32::Foundation::HWND;
        use windows::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWA_CLOAK};
        let val: i32 = if _cloaked { 1 } else { 0 };
        unsafe {
            let _ = DwmSetWindowAttribute(
                HWND(_hwnd as *mut _),
                DWMWA_CLOAK,
                &val as *const _ as *const _,
                std::mem::size_of::<i32>() as u32,
            );
        }
    }
}

fn enable_windows_dark_titlebar(_hwnd: isize) {
    #[cfg(windows)]
    if _hwnd != 0 {
        use windows::Win32::Foundation::HWND;
        use windows::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWA_USE_IMMERSIVE_DARK_MODE};
        let hwnd = HWND(_hwnd as *mut _);
        let val: i32 = 1;
        unsafe {
            let _ = DwmSetWindowAttribute(
                hwnd,
                DWMWA_USE_IMMERSIVE_DARK_MODE,
                &val as *const _ as *const _,
                std::mem::size_of::<i32>() as u32,
            );
        }
    }
}

struct ControlCenterApp {
    agent: Agent,
    agent_thread: Option<std::thread::JoinHandle<()>>,
    tray: Option<TrayController>,
    tray_actions: Arc<Mutex<VecDeque<TrayAction>>>,
    logo_tex: egui::TextureHandle,

    visible: bool,
    hide_on_first_frame: bool,
    mode: ViewMode,
    tab: Tab,
    autostart_on: bool,
    integrations_open: bool,
    quitting: bool,

    // Draft board settings synced over WebSocket
    draft: BoardSettings,
    draft_rev: u64,
    last_rejects: u64,
    draft_dirty: bool,
    lat_str: String,
    lon_str: String,
    icon_paths: [String; 6],
    save_toast: Option<(String, bool, Instant)>,

    // PC-only VALORANT & Discord credentials
    riot_region: String,
    riot_name: String,
    riot_tag: String,
    henrik_key_input: String,
    dc_id: String,
    dc_secret: String,

    // Pairing state (separate channels so scan & connect never lock each other out)
    scanning: bool,
    scan_rx: Option<Receiver<Vec<DiscoveredBoard>>>,
    boards: Vec<DiscoveredBoard>,
    pair_ip: String,
    pair_pin: String,
    pair_autostart: bool,
    pair_msg: String,
    pair_err: bool,
    pair_busy: bool,
    pair_rx: Option<Receiver<PairOpMsg>>,
    last_preview: Option<Instant>,
}

impl ControlCenterApp {
    fn new(cc: &eframe::CreationContext<'_>, agent: Agent, start_visible: bool, hwnd: isize) -> Self {
        let cfg = agent.cfg.snapshot();
        let autostart_on = if cfg!(windows) { autostart::is_enabled() } else { cfg.autostart };

        let logo_rgba = render_rgba(48, None);
        let logo_img = egui::ColorImage::from_rgba_unmultiplied([48, 48], &logo_rgba);
        let logo_tex = cc.egui_ctx.load_texture("cyd_logo", logo_img, egui::TextureOptions::LINEAR);

        let tray_actions = Arc::new(Mutex::new(VecDeque::new()));
        let ctx_wake = cc.egui_ctx.clone();
        let wake_ui: Arc<dyn Fn(bool) + Send + Sync> = Arc::new(move |show_win| {
            if show_win {
                ctx_wake.send_viewport_cmd(ViewportCommand::Visible(true));
                ctx_wake.send_viewport_cmd(ViewportCommand::Minimized(false));
                ctx_wake.send_viewport_cmd(ViewportCommand::Focus);
            }
            ctx_wake.request_repaint();
            wake_win32_window(hwnd, show_win);
        });

        // Wire agent status/settings changes directly to UI wakeup (tray sync + live refresh, even while hidden)
        let wake_agent = wake_ui.clone();
        agent.add_on_change(Arc::new(move || wake_agent(false)));

        let act_s = tray_actions.clone();
        let wake_s = wake_ui.clone();
        single_instance::spawn_show_listener(move || {
            act_s.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::ShowDashboard);
            wake_s(true);
        });

        let tray = match TrayController::new(agent.clone(), autostart_on, tray_actions.clone(), wake_ui) {
            Ok(t) => Some(t),
            Err(e) => {
                log::warn!("tray init failed: {e}");
                None
            }
        };

        let agent_thread = Some(agent.start());
        let mode = if cfg.paired() { ViewMode::Dashboard } else { ViewMode::Pairing };
        let draft = BoardSettings::default();
        let lat_str = format!("{:.4}", draft.lat);
        let lon_str = format!("{:.4}", draft.lon);

        let mut app = Self {
            agent,
            agent_thread,
            tray,
            tray_actions,
            logo_tex,
            visible: start_visible,
            hide_on_first_frame: !start_visible,
            mode,
            tab: Tab::Status,
            autostart_on,
            integrations_open: false,
            quitting: false,
            draft,
            draft_rev: 0,
            last_rejects: 0,
            draft_dirty: false,
            lat_str,
            lon_str,
            icon_paths: Default::default(),
            save_toast: None,
            riot_region: cfg.riot_region,
            riot_name: cfg.riot_name,
            riot_tag: cfg.riot_tag,
            henrik_key_input: String::new(),
            dc_id: cfg.discord_id,
            dc_secret: cfg.discord_secret,
            scanning: false,
            scan_rx: None,
            boards: Vec::new(),
            pair_ip: cfg.ip,
            pair_pin: String::new(),
            pair_autostart: true,
            pair_msg: String::new(),
            pair_err: false,
            pair_busy: false,
            pair_rx: None,
            last_preview: None,
        };
        if mode == ViewMode::Pairing {
            app.start_scan(&cc.egui_ctx);
        }
        app
    }

    fn toast(&mut self, msg: impl Into<String>) {
        self.save_toast = Some((msg.into(), false, Instant::now() + Duration::from_secs(3)));
    }

    fn toast_err(&mut self, msg: impl Into<String>) {
        self.save_toast = Some((msg.into(), true, Instant::now() + Duration::from_secs(4)));
    }

    fn start_scan(&mut self, ctx: &egui::Context) {
        if self.scanning {
            return;
        }
        self.scanning = true;
        self.pair_msg = tr("d_searching").into();
        self.pair_err = false;
        let (tx, rx) = mpsc::channel();
        self.scan_rx = Some(rx);
        let ctx_c = ctx.clone();
        std::thread::spawn(move || {
            let found = discover_boards();
            let _ = tx.send(found);
            ctx_c.request_repaint();
        });
    }

    fn start_show_code(&mut self, ctx: &egui::Context) {
        if self.pair_busy {
            return;
        }
        let host = normalize_host(&self.pair_ip);
        if host.is_empty() {
            self.pair_msg = tr_fmt("d_unreach", &[("{ip}", self.pair_ip.trim())]);
            self.pair_err = true;
            return;
        }
        self.pair_ip = host.clone();
        self.pair_busy = true;
        self.pair_err = false;
        let (tx, rx) = mpsc::channel();
        self.pair_rx = Some(rx);
        let ctx_c = ctx.clone();
        std::thread::spawn(move || {
            let res = BoardClient::new(&host)
                .and_then(|b| b.pair_start().map(|_| ()))
                .map_err(|_| tr_fmt("d_unreach", &[("{ip}", &host)]));
            let _ = tx.send(PairOpMsg::CodeShown(res));
            ctx_c.request_repaint();
        });
    }

    fn start_pair(&mut self, ctx: &egui::Context) {
        if self.pair_busy {
            return;
        }
        let host = normalize_host(&self.pair_ip);
        let pin = self.pair_pin.trim().to_string();
        if host.is_empty() {
            self.pair_msg = tr_fmt("d_unreach", &[("{ip}", self.pair_ip.trim())]);
            self.pair_err = true;
            return;
        }
        if pin.len() != PIN_LENGTH || !pin.chars().all(|c| c.is_ascii_digit()) {
            self.pair_msg = tr("d_nocode").into();
            self.pair_err = true;
            return;
        }
        self.pair_ip = host.clone();
        self.pair_busy = true;
        self.pair_err = false;
        let (tx, rx) = mpsc::channel();
        self.pair_rx = Some(rx);
        let ctx_c = ctx.clone();
        std::thread::spawn(move || {
            let res = BoardClient::new(&host)
                .and_then(|b| b.pair(&pin, &pc_hostname()))
                .map(|data| {
                    let tok = data.get("token").and_then(|v| v.as_str()).unwrap_or("").to_string();
                    let id = data.get("id").and_then(|v| v.as_str()).unwrap_or("").to_string();
                    (host.clone(), tok, id)
                })
                .map_err(|e| match e {
                    BoardError::PairRejected(r) if r == "no_code" => tr("d_expired").into(),
                    BoardError::PairRejected(_) => tr("d_wrong").into(),
                    _ => tr_fmt("d_unreach", &[("{ip}", &host)]),
                });
            let _ = tx.send(PairOpMsg::Paired(res));
            ctx_c.request_repaint();
        });
    }

    fn poll_bg(&mut self) {
        if let Some(ref rx) = self.scan_rx {
            if let Ok(found) = rx.try_recv() {
                self.scanning = false;
                self.scan_rx = None;
                self.boards = found;
                if self.boards.is_empty() {
                    self.pair_msg = tr("d_none").into();
                    self.pair_err = false;
                } else {
                    if self.pair_ip.trim().is_empty() {
                        self.pair_ip = self.boards[0].ip.clone();
                    }
                    self.pair_msg = tr_fmt("d_found", &[("{n}", &self.boards.len().to_string())]);
                    self.pair_err = false;
                }
            }
        }
        if let Some(ref rx) = self.pair_rx {
            if let Ok(msg) = rx.try_recv() {
                self.pair_busy = false;
                self.pair_rx = None;
                match msg {
                    PairOpMsg::CodeShown(Ok(())) => {
                        self.pair_msg = tr("d_code_shown").into();
                        self.pair_err = false;
                    }
                    PairOpMsg::CodeShown(Err(e)) => {
                        self.pair_msg = e;
                        self.pair_err = true;
                    }
                    PairOpMsg::Paired(Ok((ip, token, id))) => {
                        if cfg!(windows) {
                            self.agent.set_autostart(self.pair_autostart);
                            self.autostart_on = self.agent.cfg.snapshot().autostart;
                        }
                        self.agent.set_board(ip, token, id);
                        self.pair_pin.clear();
                        self.pair_msg.clear();
                        self.mode = ViewMode::Dashboard;
                        self.tab = Tab::Status;
                    }
                    PairOpMsg::Paired(Err(e)) => {
                        self.pair_msg = e;
                        self.pair_err = true;
                    }
                }
            }
        }
    }

    fn drain_tray_actions(&mut self, ctx: &egui::Context) {
        let pending: Vec<TrayAction> = {
            let mut q = self.tray_actions.lock().unwrap_or_else(|e| e.into_inner());
            q.drain(..).collect()
        };
        for act in pending {
            match act {
                TrayAction::ShowDashboard => {
                    self.visible = true;
                    self.mode = if self.agent.cfg.snapshot().paired() {
                        ViewMode::Dashboard
                    } else {
                        ViewMode::Pairing
                    };
                    ctx.send_viewport_cmd(ViewportCommand::Visible(true));
                    ctx.send_viewport_cmd(ViewportCommand::Minimized(false));
                    ctx.send_viewport_cmd(ViewportCommand::Focus);
                }
                TrayAction::ShowPair => {
                    self.visible = true;
                    self.mode = ViewMode::Pairing;
                    self.pair_ip = self.agent.snapshot().ip;
                    self.start_scan(ctx);
                    ctx.send_viewport_cmd(ViewportCommand::Visible(true));
                    ctx.send_viewport_cmd(ViewportCommand::Focus);
                }
                TrayAction::Quit => {
                    self.quitting = true;
                    self.agent.stop();
                    ctx.send_viewport_cmd(ViewportCommand::Close);
                }
            }
        }
    }

    fn sync_draft_from_board(&mut self, snap: &AgentSnapshot) {
        if let Some(ref bs) = snap.settings {
            if snap.settings_rev != self.draft_rev && !self.draft_dirty {
                self.draft = bs.clone();
                self.draft_rev = snap.settings_rev;
                self.lat_str = format!("{:.4}", self.draft.lat);
                self.lon_str = format!("{:.4}", self.draft.lon);
            }
        }
    }

    fn send_preview_throttled(&mut self) {
        let now = Instant::now();
        if self.last_preview.map_or(true, |t| now.duration_since(t) >= Duration::from_millis(140)) {
            self.last_preview = Some(now);
            self.agent.push_settings(self.draft.clone(), true);
        }
    }

    fn commit_board_settings(&mut self) {
        if let Ok(lat) = self.lat_str.trim().parse::<f64>() {
            if (-90.0..=90.0).contains(&lat) {
                self.draft.lat = lat;
            }
        }
        if let Ok(lon) = self.lon_str.trim().parse::<f64>() {
            if (-180.0..=180.0).contains(&lon) {
                self.draft.lon = lon;
            }
        }
        if self.agent.push_settings(self.draft.clone(), false) {
            self.draft_dirty = false;
            self.toast("Saved & pushed to display");
        } else {
            self.toast_err("Display offline — connect to save settings");
        }
    }

    fn render_header(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        ui.horizontal(|ui| {
            ui.image((self.logo_tex.id(), Vec2::splat(30.0)));
            ui.vertical(|ui| {
                ui.label(RichText::new(APP_NAME).size(15.0).strong().color(TEXT));
                let fw_info = if snap.fw.is_empty() {
                    format!("v{APP_VERSION}")
                } else {
                    format!("v{APP_VERSION} · Board v{}", snap.fw.trim_start_matches('v'))
                };
                ui.label(RichText::new(fw_info).size(11.0).color(MUTED));
            });

            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                let lang = current_lang();
                if seg_btn(ui, "UA", lang == Lang::Uk).clicked() && lang != Lang::Uk {
                    self.agent.set_lang_choice("uk");
                }
                if seg_btn(ui, "EN", lang == Lang::En).clicked() && lang != Lang::En {
                    self.agent.set_lang_choice("en");
                }
            });
        });

        if self.mode == ViewMode::Dashboard {
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                if tab_btn(ui, "Status", self.tab == Tab::Status).clicked() { self.tab = Tab::Status; }
                if tab_btn(ui, "Display", self.tab == Tab::Display).clicked() { self.tab = Tab::Display; }
                if tab_btn(ui, "Deck & Tickers", self.tab == Tab::Deck).clicked() { self.tab = Tab::Deck; }
                if tab_btn(ui, "Valorant", self.tab == Tab::Valorant).clicked() { self.tab = Tab::Valorant; }
            });
        }
    }

    fn render_status_tab(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot, ctx: &egui::Context) {
        let dot_col = match snap.status.as_str() {
            "connected" => GREEN,
            "searching" => AMBER,
            "offline" => RED,
            _ => MUTED,
        };

        card_frame().show(ui, |ui| {
            ui.horizontal(|ui| {
                draw_dot(ui, dot_col);
                ui.vertical(|ui| {
                    ui.label(RichText::new(format_status(&snap.status, &snap.ip)).size(13.5).strong().color(TEXT));
                    let sub = if snap.status == "connected" { "WebSocket live (<10 ms)" } else { "Waiting for board" };
                    ui.label(RichText::new(sub).size(11.0).color(SUB));
                });
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ghost_btn(ui, tr("btn_switch")).clicked() {
                        self.pair_ip = snap.ip.clone();
                        self.mode = ViewMode::Pairing;
                        self.start_scan(ctx);
                    }
                    if !snap.ip.is_empty() && ghost_btn(ui, "Web / OTA").clicked() {
                        open_board_panel(&snap.ip);
                    }
                });
            });
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                if ghost_btn(ui, "Refresh Feeds").clicked() {
                    self.agent.refresh_all_feeds();
                    self.toast("Refreshing Weather, Tickers & Valorant...");
                }
                if ghost_btn(ui, "Calibrate Touch").clicked() {
                    self.agent.trigger_touch_cal();
                    self.toast("Touch calibration started on display");
                }
            });
        });

        ui.add_space(8.0);

        card_frame().show(ui, |ui| {
            ui.label(RichText::new(tr("sec_telemetry")).size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            let t = &snap.telemetry;
            let cpu_t = if t.cpu_t > 0.0 {
                format!("{}{:.0}°C", if t.cpu_t_approx == Some(true) { "~" } else { "" }, t.cpu_t)
            } else {
                "--°C".into()
            };
            metric_row(ui, "CPU", t.cpu, &format!("{:.0}%  {cpu_t}", t.cpu), CPU_COL);
            let gpu_pct = if t.gpu >= 0.0 { t.gpu } else { 0.0 };
            let gpu_txt = if t.gpu >= 0.0 {
                let gt = if t.gpu_t > 0.0 { format!("{:.0}°C", t.gpu_t) } else { "--°C".into() };
                format!("{:.0}%  {gt}", t.gpu)
            } else {
                "N/A".into()
            };
            metric_row(ui, "GPU", gpu_pct, &gpu_txt, GPU_COL);
            metric_row(ui, "RAM", t.ram, &format!("{:.0}%  {} GB", t.ram, t.ram_gb), RAM_COL);

            ui.add_space(4.0);
            let net_txt = format!("↓ {}   ↑ {}", fmt_rate(t.net_down), fmt_rate(t.net_up));
            ui.horizontal(|ui| {
                ui.label(RichText::new("NET").size(11.0).strong().color(SUB));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    ui.label(RichText::new(net_txt).size(11.5).monospace().color(SUB));
                });
            });
        });

        ui.add_space(8.0);

        card_frame().show(ui, |ui| {
            if cfg!(windows) {
                let mut auto = self.autostart_on;
                if ui.checkbox(&mut auto, RichText::new(tr("m_autostart")).color(TEXT)).changed() {
                    self.agent.set_autostart(auto);
                    self.autostart_on = self.agent.cfg.snapshot().autostart;
                }
            }
            ui.add_space(4.0);
            let arrow = if self.integrations_open { "v" } else { ">" };
            let has_active = snap.live_enabled || snap.discord.status == "ok";
            ui.horizontal(|ui| {
                let btn = egui::Button::new(RichText::new(format!("{arrow}  {}", tr("sec_integrations"))).size(12.5).strong().color(TEXT))
                    .fill(Color32::TRANSPARENT)
                    .stroke(Stroke::NONE);
                if ui.add(btn).clicked() {
                    self.integrations_open = !self.integrations_open;
                }
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    ui.label(
                        RichText::new(if has_active { tr("int_active") } else { tr("int_optional") })
                            .size(11.0)
                            .color(if has_active { GREEN } else { MUTED }),
                    );
                });
            });

            if self.integrations_open {
                ui.add_space(4.0);
                ui.separator();
                ui.add_space(6.0);

                ui.horizontal(|ui| {
                    ui.label(RichText::new("VALORANT LIVE").size(10.5).strong().color(MUTED));
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        ui.label(RichText::new(format_game(&snap.game_kind, snap.game_score)).size(11.5).color(SUB));
                    });
                });
                let mut live_on = snap.live_enabled;
                if ui.checkbox(&mut live_on, RichText::new(tr("m_live")).color(TEXT)).changed() {
                    self.agent.set_live_enabled(live_on);
                }
                if live_on && !snap.board_live_enabled {
                    ui.label(RichText::new(tr("live_disabled_board")).size(11.0).color(AMBER));
                }

                ui.add_space(6.0);
                ui.separator();
                ui.add_space(6.0);

                let (dc_txt, dc_col) = match snap.discord.status.as_str() {
                    "ok" => (
                        tr_fmt("dc_ok", &[
                            ("{mute}", if snap.discord.mute == Some(true) { tr("dc_on") } else { tr("dc_live") }),
                            ("{deaf}", if snap.discord.deaf == Some(true) { tr("dc_on") } else { tr("dc_live") }),
                        ]),
                        GREEN,
                    ),
                    "need_auth" => (tr("dc_need_auth").to_string(), AMBER),
                    "authorizing" => (tr("dc_authorizing").to_string(), AMBER),
                    "no_discord" => (tr("dc_no_discord").to_string(), SUB),
                    "error" => (tr_fmt("dc_error", &[("{err}", &snap.discord.error)]), RED),
                    _ => (tr("dc_off").to_string(), MUTED),
                };
                ui.horizontal_wrapped(|ui| {
                    ui.label(RichText::new("DISCORD RPC").size(10.5).strong().color(MUTED));
                    ui.label(RichText::new(dc_txt).size(11.5).color(dc_col));
                });
                ui.add_space(4.0);
                egui::Grid::new("dc_creds").num_columns(2).spacing([8.0, 4.0]).show(ui, |ui| {
                    ui.label(RichText::new(tr("dc_id")).size(11.5).color(SUB));
                    ui.add(egui::TextEdit::singleline(&mut self.dc_id).desired_width(240.0));
                    ui.end_row();
                    ui.label(RichText::new(tr("dc_secret")).size(11.5).color(SUB));
                    ui.add(egui::TextEdit::singleline(&mut self.dc_secret).password(true).desired_width(240.0));
                    ui.end_row();
                });
                ui.add_space(4.0);
                ui.horizontal(|ui| {
                    if accent_btn(ui, tr("dc_connect")).clicked() {
                        let id = self.dc_id.trim().to_string();
                        let sec = self.dc_secret.trim().to_string();
                        if id.chars().all(|c| c.is_ascii_digit()) && id.len() >= 15 && !sec.is_empty() {
                            self.agent.discord.request_auth(id, sec);
                        } else {
                            self.toast("Invalid Discord Client ID / Secret");
                        }
                    }
                    if self.agent.cfg.snapshot().discord_configured() && ghost_btn(ui, tr("dc_disconnect")).clicked() {
                        self.agent.discord.disconnect();
                        self.dc_id.clear();
                        self.dc_secret.clear();
                    }
                });
            }
        });
    }

    fn render_display_tab(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        if snap.settings.is_none() {
            card_frame().show(ui, |ui| {
                ui.label(RichText::new("Connect to display over Wi-Fi to load & edit board settings.").color(SUB));
            });
            return;
        }

        card_frame().show(ui, |ui| {
            ui.label(RichText::new("LOCATION & TIME").size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            ui.horizontal_wrapped(|ui| {
                for &(name, lat, lon, tz) in CITY_PRESETS {
                    if seg_btn(ui, name, self.draft.city == name).clicked() {
                        self.draft.city = name.into();
                        self.draft.lat = lat;
                        self.draft.lon = lon;
                        self.draft.tz = tz.into();
                        self.lat_str = format!("{lat:.4}");
                        self.lon_str = format!("{lon:.4}");
                        self.draft_dirty = true;
                    }
                }
            });
            ui.add_space(4.0);
            ui.horizontal_wrapped(|ui| {
                ui.label(RichText::new("City").size(11.5).color(SUB));
                if ui.add(egui::TextEdit::singleline(&mut self.draft.city).desired_width(110.0)).changed() {
                    self.draft_dirty = true;
                }
                ui.label(RichText::new("Lat").size(11.5).color(SUB));
                if ui.add(egui::TextEdit::singleline(&mut self.lat_str).desired_width(66.0)).changed() {
                    self.draft_dirty = true;
                }
                ui.label(RichText::new("Lon").size(11.5).color(SUB));
                if ui.add(egui::TextEdit::singleline(&mut self.lon_str).desired_width(66.0)).changed() {
                    self.draft_dirty = true;
                }
            });
            ui.horizontal(|ui| {
                ui.label(RichText::new("POSIX TZ").size(11.5).color(SUB));
                if ui.add(egui::TextEdit::singleline(&mut self.draft.tz).desired_width(250.0)).changed() {
                    self.draft_dirty = true;
                }
            });
        });

        ui.add_space(8.0);

        card_frame().show(ui, |ui| {
            ui.label(RichText::new("BRIGHTNESS, ROTATION & THEME").size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            let mut br = self.draft.brightness as i32;
            if ui.add(egui::Slider::new(&mut br, 10..=100).text("Brightness %")).changed() {
                self.draft.brightness = br as u8;
                self.draft_dirty = true;
                self.send_preview_throttled();
            }
            ui.horizontal_wrapped(|ui| {
                if ui.checkbox(&mut self.draft.autodim, "Auto-dim (LDR)").changed() { self.draft_dirty = true; }
                if ui.checkbox(&mut self.draft.night_clock, "Night Clock").changed() { self.draft_dirty = true; }
                ui.label(RichText::new("Board Lang:").size(11.5).color(SUB));
                if seg_btn(ui, "EN", self.draft.lang != "uk").clicked() { self.draft.lang = "en".into(); self.draft_dirty = true; }
                if seg_btn(ui, "UA", self.draft.lang == "uk").clicked() { self.draft.lang = "uk".into(); self.draft_dirty = true; }
            });
            if self.draft.night_clock || self.draft.autodim {
                let mut nbr = self.draft.night_brightness as i32;
                if ui.add(egui::Slider::new(&mut nbr, 1..=50).text("Night %")).changed() {
                    self.draft.night_brightness = nbr as u8;
                    self.draft_dirty = true;
                    self.send_preview_throttled();
                }
            }
            ui.add_space(4.0);
            ui.horizontal(|ui| {
                ui.label(RichText::new("Rotation:").size(11.5).color(SUB));
                for (r, lbl) in [(0u8, "0°"), (1, "90°"), (2, "180°"), (3, "270°")] {
                    if seg_btn(ui, lbl, self.draft.rotation == r).clicked() {
                        self.draft.rotation = r;
                        self.draft_dirty = true;
                    }
                }
            });
            ui.add_space(4.0);
            ui.horizontal_wrapped(|ui| {
                ui.label(RichText::new("Theme:").size(11.5).color(SUB));
                for (i, &name) in THEME_NAMES.iter().enumerate() {
                    if seg_btn(ui, name, self.draft.theme == i as u8).clicked() {
                        self.draft.theme = i as u8;
                        self.draft_dirty = true;
                    }
                }
            });
            if self.draft.theme == 4 && self.draft.custom_colors.len() == 5 {
                ui.add_space(4.0);
                ui.horizontal_wrapped(|ui| {
                    for i in 0..5 {
                        ui.label(RichText::new(COLOR_LABELS[i]).size(11.0).color(SUB));
                        if ui.add(egui::TextEdit::singleline(&mut self.draft.custom_colors[i]).desired_width(64.0)).changed() {
                            self.draft_dirty = true;
                        }
                    }
                });
            }
        });

        ui.add_space(8.0);

        card_frame().show(ui, |ui| {
            ui.label(RichText::new("SCREENS & ORDER").size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            let mut swap: Option<(usize, usize)> = None;
            let len = self.draft.screens.len();
            let on_count = self.draft.screens.iter().filter(|s| s.on).count();
            for i in 0..len {
                let id = self.draft.screens[i].id as usize;
                let name = SCREEN_NAMES.get(id).copied().unwrap_or("Screen");
                ui.horizontal(|ui| {
                    let mut on = self.draft.screens[i].on;
                    let can_toggle = !on || on_count > 1;
                    if ui.add_enabled(can_toggle, egui::Checkbox::new(&mut on, name)).changed() {
                        self.draft.screens[i].on = on;
                        self.draft_dirty = true;
                    }
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        if ui.add_enabled(i + 1 < len, egui::Button::new("v").min_size(Vec2::new(22.0, 20.0))).clicked() {
                            swap = Some((i, i + 1));
                        }
                        if ui.add_enabled(i > 0, egui::Button::new("^").min_size(Vec2::new(22.0, 20.0))).clicked() {
                            swap = Some((i, i - 1));
                        }
                    });
                });
            }
            if let Some((a, b)) = swap {
                self.draft.screens.swap(a, b);
                self.draft_dirty = true;
            }
        });

        ui.add_space(8.0);
        if accent_btn(ui, "Apply & Save to Display").clicked() {
            self.commit_board_settings();
        }
    }

    fn render_deck_tab(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        if snap.settings.is_none() {
            card_frame().show(ui, |ui| {
                ui.label(RichText::new("Connect to display to configure Macro Pad & Tickers.").color(SUB));
            });
            return;
        }

        card_frame().show(ui, |ui| {
            ui.label(RichText::new("CURRENCY & CRYPTO TICKERS (4 SLOTS)").size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            ui.horizontal_wrapped(|ui| {
                for i in 0..self.draft.tickers.len().min(4) {
                    if ui.add(egui::TextEdit::singleline(&mut self.draft.tickers[i]).desired_width(88.0)).changed() {
                        self.draft.tickers[i] = self.draft.tickers[i].to_ascii_uppercase();
                        self.draft_dirty = true;
                    }
                }
            });
            ui.label(RichText::new(format!("Examples: {}", TICKER_PRESETS.join(", "))).size(10.5).color(MUTED));
        });

        ui.add_space(8.0);

        card_frame().show(ui, |ui| {
            ui.label(RichText::new("MACRO PAD (6 BUTTONS)").size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            for i in 0..self.draft.macros.len().min(6) {
                ui.push_id(i, |ui| {
                    ui.horizontal(|ui| {
                        ui.label(RichText::new(format!("#{}", i + 1)).strong().color(ACCENT));
                        if ui.add(egui::TextEdit::singleline(&mut self.draft.macros[i].action).desired_width(175.0)).changed() {
                            self.draft_dirty = true;
                        }
                        egui::ComboBox::from_id_salt(("preset", i))
                            .width(82.0)
                            .selected_text("Preset")
                            .show_ui(ui, |ui| {
                                for &(lbl, act) in ACTION_PRESETS {
                                    if ui.selectable_label(self.draft.macros[i].action == act, lbl).clicked() {
                                        self.draft.macros[i].action = act.into();
                                        self.draft_dirty = true;
                                    }
                                }
                            });
                        if ui.checkbox(&mut self.draft.macros[i].toggle, "Toggle").changed() {
                            self.draft_dirty = true;
                        }
                    });
                    ui.horizontal(|ui| {
                        let ico_idx = (self.draft.macros[i].icon as usize).min(MACRO_ICON_NAMES.len() - 1);
                        let ico_name = MACRO_ICON_NAMES[ico_idx];
                        ui.label(RichText::new("Icon").size(11.0).color(SUB));
                        egui::ComboBox::from_id_salt(("ico", i))
                            .width(120.0)
                            .selected_text(ico_name)
                            .show_ui(ui, |ui| {
                                for (ii, &name) in MACRO_ICON_NAMES.iter().enumerate() {
                                    if ui.selectable_label(ico_idx == ii, name).clicked() {
                                        self.draft.macros[i].icon = ii as u8;
                                        self.draft_dirty = true;
                                    }
                                }
                            });
                        ui.label(RichText::new("Color").size(11.0).color(SUB));
                        let col_name = MACRO_COLOR_NAMES.get(self.draft.macros[i].color as usize).copied().unwrap_or("Blue");
                        egui::ComboBox::from_id_salt(("col", i))
                            .width(72.0)
                            .selected_text(col_name)
                            .show_ui(ui, |ui| {
                                for (ci, &cn) in MACRO_COLOR_NAMES.iter().enumerate() {
                                    if ui.selectable_label(self.draft.macros[i].color == ci as u8, cn).clicked() {
                                        self.draft.macros[i].color = ci as u8;
                                        self.draft_dirty = true;
                                    }
                                }
                            });
                    });
                    ui.horizontal(|ui| {
                        ui.add(egui::TextEdit::singleline(&mut self.icon_paths[i]).hint_text("Custom PNG/JPG path...").desired_width(210.0));
                        if ghost_btn(ui, "Upload 32px").clicked() {
                            let p = self.icon_paths[i].trim().trim_matches('"');
                            match std::fs::metadata(p) {
                                Ok(meta) if meta.len() > MAX_ICON_FILE_BYTES => {
                                    self.toast("Image too large (max 4 MB)");
                                }
                                Ok(_) => match std::fs::read(p) {
                                    Ok(raw) => {
                                        let rgb565 = encode_album_art(&raw, 32);
                                        if rgb565.len() == 32 * 32 * 2 {
                                            self.draft.macros[i].has_icon = true;
                                            self.agent.push_macro_icon(i as u8, Some(&rgb565));
                                            self.toast(format!("Uploaded custom icon #{}", i + 1));
                                        } else {
                                            self.toast("Could not decode image");
                                        }
                                    }
                                    Err(_) => self.toast("Could not read file"),
                                },
                                Err(_) => self.toast("File not found"),
                            }
                        }
                        if self.draft.macros[i].has_icon && ghost_btn(ui, "Clear").clicked() {
                            self.draft.macros[i].has_icon = false;
                            self.agent.push_macro_icon(i as u8, None);
                            self.toast(format!("Cleared custom icon #{}", i + 1));
                        }
                    });
                    ui.separator();
                });
            }
        });

        ui.add_space(8.0);
        if accent_btn(ui, "Apply & Save to Display").clicked() {
            self.commit_board_settings();
        }
    }

    fn render_valorant_tab(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        let cfg = self.agent.cfg.snapshot();
        card_frame().show(ui, |ui| {
            ui.label(RichText::new("VALORANT ACCOUNT (FETCHED ON PC OVER TLS)").size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            ui.label(RichText::new("API key stays strictly on this PC and is never sent to the board over LAN.").size(11.0).color(SUB));
            ui.add_space(6.0);
            ui.horizontal_wrapped(|ui| {
                ui.label(RichText::new("Region").size(11.5).color(SUB));
                for reg in ["eu", "na", "ap", "kr", "latam", "br"] {
                    if seg_btn(ui, &reg.to_ascii_uppercase(), self.riot_region == reg).clicked() {
                        self.riot_region = reg.into();
                    }
                }
            });
            ui.add_space(4.0);
            ui.horizontal_wrapped(|ui| {
                ui.label(RichText::new("Riot ID").size(11.5).color(SUB));
                ui.add(egui::TextEdit::singleline(&mut self.riot_name).hint_text("Name").desired_width(155.0));
                ui.label(RichText::new("#").color(MUTED));
                ui.add(egui::TextEdit::singleline(&mut self.riot_tag).hint_text("TAG").desired_width(82.0));
            });
            ui.add_space(4.0);
            let key_hint = if cfg.henrik_key.is_empty() {
                "HDEV-xxxxxxxx-..."
            } else {
                "Saved (leave blank to keep)"
            };
            ui.horizontal(|ui| {
                ui.label(RichText::new("HenrikDev Key").size(11.5).color(SUB));
                ui.add(egui::TextEdit::singleline(&mut self.henrik_key_input).password(true).hint_text(key_hint).desired_width(220.0));
            });
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                if accent_btn(ui, "Save & Refresh Stats").clicked() {
                    let key = self.henrik_key_input.trim().to_string();
                    self.agent.save_riot_config(
                        self.riot_region.clone(),
                        self.riot_name.trim().to_string(),
                        self.riot_tag.trim().trim_start_matches('#').to_string(),
                        key,
                    );
                    self.henrik_key_input.clear();
                    self.toast("Valorant credentials saved & refreshing...");
                }
                if !cfg.henrik_key.is_empty() && ghost_btn(ui, "Clear Key").clicked() {
                    self.agent.clear_riot_key();
                    self.toast("HenrikDev key cleared");
                }
            });
        });

        ui.add_space(8.0);

        if snap.settings.is_some() {
            card_frame().show(ui, |ui| {
                ui.label(RichText::new("BOARD VALORANT BEHAVIOR").size(10.5).strong().color(MUTED));
                ui.add_space(4.0);
                if ui.checkbox(&mut self.draft.autoswitch, "Auto-switch screen when VALORANT opens").changed() {
                    self.draft_dirty = true;
                }
                if ui.checkbox(&mut self.draft.enemy_stats, "Show enemy ranks & K/D on Live screen").changed() {
                    self.draft_dirty = true;
                }
                ui.add_space(4.0);
                if accent_btn(ui, "Save Board Options").clicked() {
                    self.commit_board_settings();
                }
            });
        }
    }

    fn render_pairing(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        let can_cancel = self.agent.cfg.snapshot().paired();
        card_frame().show(ui, |ui| {
            ui.label(RichText::new(tr("d_pair_title")).size(15.0).strong().color(TEXT));
            ui.add_space(2.0);
            ui.label(RichText::new(tr("d_intro")).size(12.0).color(SUB));
            ui.add_space(8.0);

            ui.horizontal(|ui| {
                ui.label(RichText::new(tr("d_step1")).size(11.0).strong().color(ACCENT));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui.add_enabled(!self.scanning, egui::Button::new(tr("d_search"))).clicked() {
                        self.start_scan(ctx);
                    }
                });
            });
            ui.add_space(4.0);

            for b in self.boards.clone() {
                let selected = self.pair_ip == b.ip;
                let lbl = format!("{}  —  {}  (v{})", b.name, b.ip, b.fw.trim_start_matches('v'));
                if ui.selectable_label(selected, RichText::new(lbl).color(TEXT)).clicked() {
                    self.pair_ip = b.ip;
                }
            }

            ui.add_space(6.0);
            ui.horizontal(|ui| {
                ui.label(RichText::new(tr("d_manual")).size(11.5).color(SUB));
                ui.add(egui::TextEdit::singleline(&mut self.pair_ip).hint_text("192.168.1.50").desired_width(170.0));
            });

            ui.add_space(10.0);
            ui.label(RichText::new(tr("d_step2")).size(11.0).strong().color(ACCENT));
            ui.add_space(4.0);
            ui.horizontal(|ui| {
                if ui.add_enabled(!self.pair_busy, egui::Button::new(tr("d_show"))).clicked() {
                    self.start_show_code(ctx);
                }
                ui.add(
                    egui::TextEdit::singleline(&mut self.pair_pin)
                        .hint_text("0000")
                        .char_limit(PIN_LENGTH)
                        .desired_width(70.0),
                );
            });

            if cfg!(windows) {
                ui.add_space(6.0);
                ui.checkbox(&mut self.pair_autostart, RichText::new(tr("d_autostart")).color(SUB));
            }

            if !self.pair_msg.is_empty() {
                ui.add_space(6.0);
                ui.label(RichText::new(&self.pair_msg).size(11.5).color(if self.pair_err { RED } else { SUB }));
            }

            ui.add_space(10.0);
            ui.horizontal(|ui| {
                if ui.add_enabled(!self.pair_busy, egui::Button::new(RichText::new(tr("d_connect")).color(BG)).fill(ACCENT)).clicked() {
                    self.start_pair(ctx);
                }
                if can_cancel && ghost_btn(ui, tr("btn_back")).clicked() {
                    self.mode = ViewMode::Dashboard;
                }
            });
        });
    }
}

impl eframe::App for ControlCenterApp {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        // Override eframe 0.31's unconditional window.set_visible(true) on frame 1 when launched with --background.
        if std::mem::take(&mut self.hide_on_first_frame) && !self.visible {
            ctx.send_viewport_cmd(ViewportCommand::Visible(false));
        }

        self.drain_tray_actions(ctx);
        self.poll_bg();

        // Hide to tray on X button unless quitting
        if ctx.input(|i| i.viewport().close_requested()) && !self.quitting {
            ctx.send_viewport_cmd(ViewportCommand::CancelClose);
            ctx.send_viewport_cmd(ViewportCommand::Visible(false));
            self.visible = false;
        }

        let snap = self.agent.snapshot();
        if snap.settings_rejects != self.last_rejects {
            self.last_rejects = snap.settings_rejects;
            self.draft_dirty = false;
            self.toast_err("Board rejected settings (check ticker/color/action)");
        }
        self.sync_draft_from_board(&snap);
        self.autostart_on = self.agent.cfg.snapshot().autostart;
        if let Some(ref mut tray) = self.tray {
            tray.sync(&snap.status, &snap.ip, self.autostart_on);
        }

        // Only repaint periodically while visible — 0% GPU/CPU when hidden in tray!
        if self.visible {
            ctx.request_repaint_after(Duration::from_secs(1));
        }

        egui::TopBottomPanel::bottom("footer")
            .frame(Frame::NONE.fill(BG).inner_margin(Margin::symmetric(14, 8)))
            .show(ctx, |ui| {
                ui.horizontal(|ui| {
                    if let Some((ref msg, is_err, until)) = self.save_toast {
                        if Instant::now() < until {
                            ui.label(RichText::new(msg).size(11.5).color(if is_err { RED } else { GREEN }));
                        }
                    }
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        if ghost_btn(ui, tr("btn_hide")).clicked() {
                            self.visible = false;
                            ctx.send_viewport_cmd(ViewportCommand::Visible(false));
                        }
                        if ghost_btn(ui, tr("btn_logs")).clicked() {
                            if let Some(p) = log_path().parent() {
                                open_folder(p);
                            }
                        }
                    });
                });
            });

        egui::CentralPanel::default()
            .frame(Frame::NONE.fill(BG).inner_margin(Margin { left: 14, right: 14, top: 14, bottom: 4 }))
            .show(ctx, |ui| {
                self.render_header(ui, &snap);
                ui.add_space(10.0);

                egui::ScrollArea::vertical().auto_shrink([false; 2]).show(ui, |ui| {
                    match self.mode {
                        ViewMode::Dashboard => match self.tab {
                            Tab::Status => self.render_status_tab(ui, &snap, ctx),
                            Tab::Display => self.render_display_tab(ui, &snap),
                            Tab::Deck => self.render_deck_tab(ui, &snap),
                            Tab::Valorant => self.render_valorant_tab(ui, &snap),
                        },
                        ViewMode::Pairing => self.render_pairing(ui, ctx),
                    }
                });
            });
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.agent.stop();
        if let Some(h) = self.agent_thread.take() {
            let _ = h.join();
        }
    }
}

fn card_frame() -> Frame {
    Frame::NONE
        .fill(CARD)
        .stroke(Stroke::new(1.0, BORDER))
        .corner_radius(CornerRadius::same(12))
        .inner_margin(Margin::same(12))
}

fn seg_btn(ui: &mut egui::Ui, label: &str, active: bool) -> egui::Response {
    let fill = if active { ACCENT } else { ELEV };
    let fg = if active { BG } else { SUB };
    ui.add(
        egui::Button::new(RichText::new(label).size(11.0).strong().color(fg))
            .fill(fill)
            .stroke(Stroke::new(1.0, if active { ACCENT } else { BORDER }))
            .corner_radius(CornerRadius::same(7)),
    )
}

fn tab_btn(ui: &mut egui::Ui, label: &str, active: bool) -> egui::Response {
    let fill = if active { ACCENT.linear_multiply(0.2) } else { ELEV };
    let fg = if active { ACCENT } else { SUB };
    ui.add(
        egui::Button::new(RichText::new(label).size(12.0).strong().color(fg))
            .fill(fill)
            .stroke(Stroke::new(1.0, if active { ACCENT } else { BORDER }))
            .corner_radius(CornerRadius::same(8)),
    )
}

fn accent_btn(ui: &mut egui::Ui, label: &str) -> egui::Response {
    ui.add(
        egui::Button::new(RichText::new(label).size(12.0).strong().color(BG))
            .fill(ACCENT)
            .corner_radius(CornerRadius::same(8)),
    )
}

fn ghost_btn(ui: &mut egui::Ui, label: &str) -> egui::Response {
    ui.add(
        egui::Button::new(RichText::new(label).size(11.5).color(TEXT))
            .fill(ELEV)
            .stroke(Stroke::new(1.0, BORDER))
            .corner_radius(CornerRadius::same(8)),
    )
}

fn draw_dot(ui: &mut egui::Ui, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(10.0), egui::Sense::hover());
    ui.painter().circle_filled(rect.center(), 4.5, color);
}

fn metric_row(ui: &mut egui::Ui, label: &str, pct: f64, right: &str, color: Color32) {
    ui.horizontal(|ui| {
        ui.label(RichText::new(label).size(11.5).strong().color(SUB));
        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
            ui.label(RichText::new(right).size(11.5).monospace().color(TEXT));
        });
    });
    let frac = (pct / 100.0).clamp(0.0, 1.0) as f32;
    let (rect, _) = ui.allocate_exact_size(Vec2::new(ui.available_width(), 5.0), egui::Sense::hover());
    ui.painter().rect_filled(rect, 3.0, ELEV);
    let mut fill = rect;
    fill.set_right(rect.left() + rect.width() * frac);
    ui.painter().rect_filled(fill, 3.0, color);
    ui.add_space(4.0);
}

fn fmt_rate(kbs: f64) -> String {
    if kbs < 0.0 {
        "--".into()
    } else if kbs >= 1024.0 {
        format!("{:.1} MB/s", kbs / 1024.0)
    } else {
        format!("{:.0} KB/s", kbs)
    }
}
