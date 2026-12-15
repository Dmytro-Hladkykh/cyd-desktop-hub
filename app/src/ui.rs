//! Native dark egui Control Center v2:
//! - Status & Live Metrics + collapsible optional Integrations (Discord RPC, VALORANT Live)
//! - Full Display settings (Location/Weather, Brightness/Night Clock, Rotation 0-270, Themes/Palette, Screens order)
//! - Macro Pad (6 slots + custom 32x32 RGB565 icon upload over binary WS) & Tickers (4 slots)
//! - VALORANT Stats config (Riot ID & HenrikDev key kept strictly on PC, pushed over WS)
//! - Step-by-step Board Pairing

use std::collections::VecDeque;
use std::sync::mpsc::{self, Receiver};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use eframe::egui::{self, Color32, CornerRadius, FontDefinitions, FontFamily, Frame, Margin, RichText, Stroke, Vec2, ViewportCommand};
#[cfg(windows)]
use eframe::egui::FontData;

use crate::agent::{Agent, AgentSnapshot, BoardSettings};
use crate::feeds::{FeedClient, GeoHit};
use crate::autostart;
use crate::board::{discover_boards, BoardClient, BoardError, DiscoveredBoard};
use crate::config::{log_path, APP_NAME, APP_VERSION};
use crate::i18n::{current_lang, loc, tr, tr_fmt, Lang};
use crate::icon::render_rgba;
use crate::media::encode_album_art;
use crate::single_instance;
use crate::tray::{TrayAction, TrayController};
use crate::utils::{format_game, format_status, normalize_host, open_board_panel, open_folder, open_url_safe, pc_hostname, PIN_LENGTH};

// Neutral surfaces, one accent. Every text color is >= 4.5:1 on every surface it is used on.
const SIDE: Color32 = Color32::from_rgb(0x0c, 0x0d, 0x10);
const BG: Color32 = Color32::from_rgb(0x11, 0x12, 0x16);
const CARD: Color32 = Color32::from_rgb(0x19, 0x1a, 0x20);
const ELEV: Color32 = Color32::from_rgb(0x23, 0x25, 0x2d);
const BORDER: Color32 = Color32::from_rgb(0x2c, 0x2e, 0x38);
const SELECT: Color32 = Color32::from_rgb(0x25, 0x2b, 0x42);
const TEXT: Color32 = Color32::from_rgb(0xec, 0xed, 0xf2);
const SUB: Color32 = Color32::from_rgb(0xa3, 0xa7, 0xb5);
const MUTED: Color32 = Color32::from_rgb(0x8f, 0x93, 0xa3);
const ACCENT: Color32 = Color32::from_rgb(0x7c, 0x9c, 0xff);
const GREEN: Color32 = Color32::from_rgb(0x34, 0xd3, 0x99);
const AMBER: Color32 = Color32::from_rgb(0xfb, 0xbf, 0x24);
const RED: Color32 = Color32::from_rgb(0xf8, 0x71, 0x71);
const CPU_COL: Color32 = Color32::from_rgb(0x89, 0xdc, 0xeb);
const GPU_COL: Color32 = Color32::from_rgb(0xa7, 0x8b, 0xfa);
const RAM_COL: Color32 = Color32::from_rgb(0xfb, 0xbf, 0x24);
/// Icon edge in points: the native Tabler grid, so strokes land on whole pixels at 100% scale.
const ICON: f32 = 24.0;
const LOGO: f32 = 32.0;
const HENRIK_DASHBOARD: &str = "https://api.henrikdev.xyz/dashboard/";
/// Space between groups.
const GAP: f32 = 16.0;

// UI tables are (EN, UK) pairs, resolved with loc().
const SCREEN_NAMES: &[(&str, &str)] = &[
    ("Weather", "Погода"),
    ("PC Monitor", "Монітор ПК"),
    ("Valorant", "Valorant"),
    ("Live Match", "Матч наживо"),
    ("Media", "Медіа"),
    ("Macro Deck", "Макроси"),
    ("Tickers", "Курси"),
    ("Bongo Cat", "Bongo Cat"),
];

const THEME_NAMES: &[(&str, &str)] = &[
    ("Catppuccin", "Catppuccin"),
    ("VALORANT", "VALORANT"),
    ("Pure Black", "Чорна"),
    ("Nord", "Nord"),
    ("Custom", "Своя"),
];
/// Previews of src/theme.h THEMES: crust, base, text, blue, red.
const THEME_COLORS: [[u32; 5]; 4] = [
    [0x11111b, 0x1e1e2e, 0xcdd6f4, 0x89b4fa, 0xf38ba8],
    [0x0b1219, 0x162330, 0xece8e1, 0x53b9ff, 0xff4655],
    [0x000000, 0x101218, 0xf4f6fc, 0x6ea8ff, 0xff5c77],
    [0x1e222a, 0x2e3440, 0xeceff4, 0x81a1c1, 0xd08b92],
];
const COLOR_LABELS: &[(&str, &str)] = &[
    ("Background", "Фон"),
    ("Card", "Картка"),
    ("Text", "Текст"),
    ("Accent 1", "Акцент 1"),
    ("Accent 2", "Акцент 2"),
];
const MACRO_COLOR_NAMES: &[(&str, &str)] = &[
    ("Blue", "Синій"),
    ("Mauve", "Бузковий"),
    ("Red", "Червоний"),
    ("Green", "Зелений"),
    ("Peach", "Персиковий"),
    ("Teal", "Бірюзовий"),
];
// Order = MacroSlot.icon (scripts/macro_icons.json).
const MACRO_ICON_NAMES: &[(&str, &str)] = &[
    ("Microphone", "Мікрофон"),
    ("Screenshot", "Знімок екрана"),
    ("Clip / Movie", "Кліп / Фільм"),
    ("Lock", "Замок"),
    ("Play / Pause", "Грати / Пауза"),
    ("Bell", "Дзвінок"),
    ("Volume", "Гучність"),
    ("Settings", "Налаштування"),
    ("Refresh", "Оновити"),
    ("Keyboard", "Клавіатура"),
    ("Discord", "Discord"),
    ("Spotify", "Spotify"),
    ("OBS", "OBS"),
    ("YouTube", "YouTube"),
    ("Steam", "Steam"),
    ("Browser", "Браузер"),
    ("Headphones", "Навушники"),
    ("Camera", "Камера"),
    ("Video", "Відео"),
    ("Next Track", "Наступний трек"),
    ("Prev Track", "Попередній трек"),
    ("Stop", "Стоп"),
    ("Desktop", "Комп'ютер"),
    ("Broadcast", "Трансляція"),
    ("Power", "Живлення"),
    ("Moon", "Місяць"),
    ("Bulb", "Лампочка"),
    ("Sun", "Сонце"),
    ("Terminal", "Термінал"),
    ("Folder", "Тека"),
    ("Calculator", "Калькулятор"),
    ("Clipboard", "Буфер обміну"),
    ("Copy", "Копіювати"),
    ("Search", "Пошук"),
    ("Home", "Дім"),
    ("Mail", "Пошта"),
    ("Message", "Повідомлення"),
    ("Code", "Код"),
    ("Gamepad", "Геймпад"),
    ("Eye", "Око"),
    ("Wi-Fi", "Wi-Fi"),
    ("Bolt", "Блискавка"),
    ("Star", "Зірка"),
    ("Heart", "Серце"),
    ("Twitch", "Twitch"),
    ("Chrome", "Chrome"),
    ("Telegram", "Telegram"),
    ("GitHub", "GitHub"),
    ("VS Code", "VS Code"),
];
const MAX_ICON_FILE_BYTES: u64 = 4 * 1024 * 1024;
const ACTION_PRESETS: &[(&str, &str, &str)] = &[
    ("Mic Mute", "Вимкнути мікрофон", "sys:mic_mute"),
    ("Audio Mute", "Вимкнути звук", "media:mute"),
    ("Play / Pause", "Грати / Пауза", "media:play_pause"),
    ("Next Track", "Наступний трек", "media:next"),
    ("Prev Track", "Попередній трек", "media:prev"),
    ("Discord Mute", "Discord: мікрофон", "discord:mute"),
    ("Discord Deafen", "Discord: звук", "discord:deafen"),
    ("Screenshot", "Знімок екрана", "hotkey:win+shift+s"),
    ("Save Clip", "Зберегти кліп", "hotkey:alt+f10"),
    ("Lock PC", "Заблокувати ПК", "hotkey:win+l"),
];
const TICKER_PRESETS: &[&str] = &["BTC", "ETH", "USD/UAH"];

#[derive(Clone, Copy, PartialEq, Eq)]
enum ViewMode {
    Dashboard,
    Pairing,
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum Tab {
    Overview,
    Display,
    Macros,
    Tickers,
    Valorant,
    Discord,
}

enum PairOpMsg {
    CodeShown(Result<(), String>),
    Paired(Result<(String, String, String), String>),
}

pub fn run_gui(agent: Agent, start_visible: bool) -> eframe::Result<()> {
    let icon_rgba = render_rgba(64, None);
    let viewport = egui::ViewportBuilder::default()
        .with_title(APP_NAME)
        .with_inner_size([900.0, 680.0])
        .with_min_inner_size([720.0, 520.0])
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
    let mut fonts = FontDefinitions::default();
    #[cfg(windows)]
    for (name, path, family) in [
        ("segoeui", r"C:\Windows\Fonts\segoeui.ttf", FontFamily::Proportional),
        ("consola", r"C:\Windows\Fonts\consola.ttf", FontFamily::Monospace),
    ] {
        if let Ok(bytes) = std::fs::read(path) {
            fonts.font_data.insert(name.to_owned(), Arc::new(FontData::from_owned(bytes)));
            fonts.families.entry(family).or_default().insert(0, name.to_owned());
        }
    }
    // Headings use a real semibold face; without it they fall back to the body font.
    #[allow(unused_mut)]
    let mut bold = fonts.families.get(&FontFamily::Proportional).cloned().unwrap_or_default();
    #[cfg(windows)]
    if let Ok(bytes) = std::fs::read(r"C:\Windows\Fonts\seguisb.ttf") {
        fonts.font_data.insert("seguisb".to_owned(), Arc::new(FontData::from_owned(bytes)));
        bold.insert(0, "seguisb".to_owned());
    }
    fonts.families.insert(FontFamily::Name("semibold".into()), bold);
    ctx.set_fonts(fonts);

    let mut vis = egui::Visuals::dark();
    vis.panel_fill = BG;
    vis.window_fill = CARD;
    vis.window_stroke = Stroke::new(1.0, BORDER);
    vis.faint_bg_color = ELEV;
    vis.extreme_bg_color = ELEV;
    let w = &mut vis.widgets;
    for (v, fill, line) in [
        (&mut w.noninteractive, CARD, BORDER),
        (&mut w.inactive, ELEV, BORDER),
        (&mut w.hovered, rgb(0x2d303a), MUTED),
        // egui draws keyboard focus with the `active` visuals, so they must stay readable on cards.
        (&mut w.active, SELECT, ACCENT),
        (&mut w.open, ELEV, ACCENT),
    ] {
        v.bg_fill = fill;
        v.weak_bg_fill = fill;
        v.bg_stroke = Stroke::new(1.0, line);
        v.fg_stroke = Stroke::new(1.0, TEXT);
        v.corner_radius = CornerRadius::same(8);
        v.expansion = 0.0;
    }
    vis.selection.bg_fill = ACCENT.linear_multiply(0.35);
    vis.selection.stroke = Stroke::new(1.0, ACCENT);
    ctx.set_visuals(vis);
    ctx.all_styles_mut(|st| {
        use egui::{FontId, TextStyle};
        st.spacing.interact_size.y = 32.0;
        st.spacing.button_padding = Vec2::new(12.0, 6.0);
        st.spacing.item_spacing = Vec2::new(10.0, 6.0);
        st.text_styles.insert(TextStyle::Body, FontId::proportional(13.5));
        st.text_styles.insert(TextStyle::Button, FontId::proportional(13.0));
        st.text_styles.insert(TextStyle::Monospace, FontId::monospace(13.0));
    });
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

/// Wakes the UI from any thread; `true` also brings the window to front.
type WakeUi = Arc<dyn Fn(bool) + Send + Sync>;

struct ControlCenterApp {
    hwnd: isize,
    wake: WakeUi,
    /// Mirrors `visible` for other threads.
    shown: Arc<AtomicBool>,
    /// Settle paints still on their way, see `settle_hidden`.
    settling: u32,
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
    sel_macro: usize,
    quitting: bool,

    // Draft board settings synced over WebSocket
    draft: BoardSettings,
    draft_rev: u64,
    last_rejects: u64,
    draft_dirty: bool,
    pick_icon: Option<usize>,
    quit_asked: bool,
    macro_icons: Vec<(egui::TextureHandle, u32)>,
    /// Tab bar glyphs of the board, indexed by screen id.
    screen_icons: Vec<egui::TextureHandle>,
    /// Display scale the icon textures were made for.
    icon_ppp: f32,
    /// Own images uploaded in this session (the board cannot send them back).
    own_icons: [Option<egui::TextureHandle>; 6],
    city_dirty: bool,
    geo_rx: Option<Receiver<Result<Option<GeoHit>, String>>>,
    geo_info: String,
    geo_err: bool,
    save_after_geo: bool,
    save_toast: Option<(String, bool, Instant)>,

    // PC-only VALORANT & Discord credentials
    riot_region: String,
    riot_name: String,
    riot_tag: String,
    henrik_key_input: String,
    key_guide: bool,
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

        let logo_tex = load_logo(&cc.egui_ctx);

        let tray_actions = Arc::new(Mutex::new(VecDeque::new()));
        let ctx_wake = cc.egui_ctx.clone();
        let shown = Arc::new(AtomicBool::new(start_visible));
        let shown_wake = shown.clone();
        let wake_ui: WakeUi = Arc::new(move |show_win| {
            if show_win {
                shown_wake.store(true, Ordering::Relaxed);
                ctx_wake.send_viewport_cmd(ViewportCommand::Visible(true));
                ctx_wake.send_viewport_cmd(ViewportCommand::Minimized(false));
                ctx_wake.send_viewport_cmd(ViewportCommand::Focus);
            }
            // A hidden window never gets the redraw eframe asks for, and eframe then busy-loops waiting for it.
            // The WM_PAINT posted below is enough to run a frame.
            if shown_wake.load(Ordering::Relaxed) {
                ctx_wake.request_repaint();
            }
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

        let wake = wake_ui.clone();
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
        let (macro_icons, screen_icons) = load_icons(&cc.egui_ctx);

        let mut app = Self {
            hwnd,
            wake,
            shown,
            settling: 0,
            agent,
            agent_thread,
            tray,
            tray_actions,
            logo_tex,
            visible: start_visible,
            hide_on_first_frame: !start_visible,
            mode,
            tab: Tab::Overview,
            autostart_on,
            sel_macro: 0,
            quitting: false,
            draft,
            draft_rev: 0,
            last_rejects: 0,
            draft_dirty: false,
            pick_icon: None,
            quit_asked: false,
            macro_icons,
            screen_icons,
            icon_ppp: cc.egui_ctx.pixels_per_point(),
            own_icons: Default::default(),
            city_dirty: false,
            geo_rx: None,
            geo_info: String::new(),
            geo_err: false,
            save_after_geo: false,
            save_toast: None,
            riot_region: cfg.riot_region,
            riot_name: cfg.riot_name,
            riot_tag: cfg.riot_tag,
            henrik_key_input: String::new(),
            key_guide: false,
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
            app.start_scan();
        }
        app
    }

    /// Puts eframe's event loop to sleep while the window is hidden. A repaint scheduled before hiding (or by
    /// egui itself) still comes due, cannot be delivered, and leaves the loop polling at 100% of a core.
    /// A paint after that makes it wait for events again. It takes a few, because egui follows every repaint
    /// request with a second one.
    fn settle_hidden(&mut self) {
        const PAINTS: u32 = 3;
        if self.settling > 0 {
            self.settling -= 1;
            return;
        }
        self.settling = PAINTS;
        let hwnd = self.hwnd;
        std::thread::spawn(move || {
            std::thread::sleep(Duration::from_millis(1200));
            for _ in 0..PAINTS {
                std::thread::sleep(Duration::from_millis(300));
                wake_win32_window(hwnd, false);
            }
        });
    }

    fn toast(&mut self, msg: impl Into<String>) {
        self.save_toast = Some((msg.into(), false, Instant::now() + Duration::from_secs(3)));
    }

    fn toast_err(&mut self, msg: impl Into<String>) {
        self.save_toast = Some((msg.into(), true, Instant::now() + Duration::from_secs(4)));
    }

    fn start_scan(&mut self) {
        if self.scanning {
            return;
        }
        self.scanning = true;
        self.pair_msg = tr("d_searching").into();
        self.pair_err = false;
        let (tx, rx) = mpsc::channel();
        self.scan_rx = Some(rx);
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let found = discover_boards();
            let _ = tx.send(found);
            wake(false);
        });
    }

    fn start_show_code(&mut self) {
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
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let res = BoardClient::new(&host)
                .and_then(|b| b.pair_start().map(|_| ()))
                .map_err(|_| tr_fmt("d_unreach", &[("{ip}", &host)]));
            let _ = tx.send(PairOpMsg::CodeShown(res));
            wake(false);
        });
    }

    fn start_pair(&mut self) {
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
        let wake = self.wake.clone();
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
            wake(false);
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
                        self.tab = Tab::Overview;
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
                    self.start_scan();
                    ctx.send_viewport_cmd(ViewportCommand::Visible(true));
                    ctx.send_viewport_cmd(ViewportCommand::Focus);
                }
                TrayAction::Quit if self.draft_dirty && !self.quit_asked => {
                    self.quit_asked = true;
                    self.visible = true;
                    self.mode = ViewMode::Dashboard;
                    ctx.send_viewport_cmd(ViewportCommand::Visible(true));
                    ctx.send_viewport_cmd(ViewportCommand::Minimized(false));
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
                self.city_dirty = false;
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

    fn start_geocode(&mut self, then_save: bool) {
        let city = self.draft.city.trim().to_string();
        if self.geo_rx.is_some() {
            return;
        }
        if city.is_empty() {
            self.geo_info = tr("geo_empty").into();
            self.geo_err = true;
            return;
        }
        self.geo_err = false;
        self.save_after_geo = then_save;
        self.geo_info = tr("geo_searching").into();
        let lang = if current_lang() == Lang::Uk { "uk" } else { "en" };
        let (tx, rx) = mpsc::channel();
        self.geo_rx = Some(rx);
        let wake = self.wake.clone();
        std::thread::spawn(move || {
            let _ = tx.send(FeedClient::new().geocode(&city, lang));
            wake(false);
        });
    }

    fn poll_geocode(&mut self) {
        let Some(res) = self.geo_rx.as_ref().and_then(|rx| rx.try_recv().ok()) else { return };
        self.geo_rx = None;
        match res {
            Ok(Some(g)) => {
                self.draft.city = g.name.clone();
                self.draft.lat = g.lat;
                self.draft.lon = g.lon;
                self.draft.tz = g.tz;
                self.draft_dirty = true;
                self.city_dirty = false;
                self.geo_info = format!("{}, {} · {}", g.name, g.country, g.iana);
                if std::mem::take(&mut self.save_after_geo) {
                    self.commit_board_settings();
                }
            }
            res => {
                if let Err(e) = &res {
                    log::warn!("geocode failed: {e}");
                }
                self.geo_info = tr(if res.is_ok() { "geo_none" } else { "geo_fail" }).into();
                self.geo_err = true;
                // The error sits next to the field, so bring a save from another tab back to it.
                if std::mem::take(&mut self.save_after_geo) {
                    self.tab = Tab::Display;
                }
            }
        }
    }

    /// Single save path for every board tab: an edited city is geocoded first so name and coordinates never diverge.
    fn save_board(&mut self) {
        if self.city_dirty {
            self.start_geocode(true);
            if self.geo_err {
                self.tab = Tab::Display;
            }
        } else {
            self.commit_board_settings();
        }
    }

    fn discard_draft(&mut self, snap: &AgentSnapshot) {
        if let Some(ref bs) = snap.settings {
            self.draft = bs.clone();
            self.draft_rev = snap.settings_rev;
        }
        self.draft_dirty = false;
        self.city_dirty = false;
        self.quit_asked = false;
        self.geo_info.clear();
        // Undo any live brightness preview still shown on the board.
        self.agent.push_settings(self.draft.clone(), true);
    }

    fn render_save_bar(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        let busy = self.geo_rx.is_some();
        ui.horizontal(|ui| {
            draw_dot(ui, AMBER);
            ui.label(RichText::new(tr(if self.quit_asked { "save_quit" } else { "save_dirty" })).size(13.5).color(TEXT));
            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                ui.add_enabled_ui(!busy, |ui| {
                    if primary_btn(ui, tr("save_btn")).clicked() {
                        self.save_board();
                    }
                    if confirm_btn(ui, "discard", tr("save_discard")) {
                        self.discard_draft(snap);
                    }
                });
                if busy {
                    ui.spinner();
                }
            });
        });
    }

    fn upload_icon(&mut self, ctx: &egui::Context, i: usize, path: &std::path::Path) {
        let too_big = std::fs::metadata(path).is_ok_and(|m| m.len() > MAX_ICON_FILE_BYTES);
        if too_big {
            return self.toast_err(tr("ico_big"));
        }
        let Ok(raw) = std::fs::read(path) else { return self.toast_err(tr("ico_read")) };
        let rgb565 = encode_album_art(&raw, 32);
        if rgb565.len() != 32 * 32 * 2 {
            return self.toast_err(tr("ico_decode"));
        }
        self.draft.macros[i].has_icon = true;
        let px: Vec<u8> = rgb565
            .chunks_exact(2)
            .map(|b| u16::from_be_bytes([b[0], b[1]]))
            .flat_map(|v| [(v >> 11 << 3) as u8, (v >> 5 << 2) as u8, (v << 3) as u8])
            .collect();
        let img = egui::ColorImage::from_rgb([32, 32], &px);
        self.own_icons[i] = Some(ctx.load_texture(format!("own_ico_{i}"), img, egui::TextureOptions::LINEAR));
        self.agent.push_macro_icon(i as u8, Some(&rgb565));
        self.toast(tr_fmt("ico_ok", &[("{n}", &(i + 1).to_string())]));
    }

    fn commit_board_settings(&mut self) {
        // Board UI language always follows the app's language switch.
        self.draft.lang = if current_lang() == Lang::Uk { "uk" } else { "en" }.into();
        if self.agent.push_settings(self.draft.clone(), false) {
            self.draft_dirty = false;
            self.quit_asked = false;
            self.toast(tr("save_ok"));
        } else {
            self.toast_err(tr("save_offline"));
        }
    }

    fn lang_switch(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        let cur = if current_lang() == Lang::Uk { 0 } else { 1 };
        let Some(i) = segmented(ui, "lang", &["UA", "EN"], Some(cur)) else { return };
        let code = ["uk", "en"][i];
        self.agent.set_lang_choice(code);
        self.draft.lang = code.into();
        // Push only the language on top of the board's saved settings, so unsaved drafts stay drafts.
        if let Some(mut bs) = snap.settings.clone() {
            bs.lang = code.into();
            self.agent.push_settings(bs, false);
        }
    }

    fn render_brand(&self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        ui.horizontal(|ui| {
            ui.image((self.logo_tex.id(), Vec2::splat(LOGO)));
            ui.vertical(|ui| {
                ui.spacing_mut().item_spacing.y = 1.0;
                ui.label(RichText::new(APP_NAME).font(semi(13.5)).color(TEXT));
                let resp = ui.label(RichText::new(format!("v{APP_VERSION}")).size(12.0).color(MUTED));
                if !snap.fw.is_empty() {
                    resp.on_hover_text(tr_fmt("fw_ver", &[("{v}", snap.fw.trim_start_matches('v'))]));
                }
            });
        });
    }

    fn render_sidebar(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        self.render_brand(ui, snap);
        ui.add_space(18.0);
        ui.spacing_mut().item_spacing.y = 4.0;
        let items = [
            (Tab::Overview, self.macro_icons.get(34).map(|t| t.0.id()), tr("tab_status")),
            (Tab::Display, self.screen_icons.get(1).map(|t| t.id()), tr("tab_display")),
            (Tab::Macros, self.screen_icons.get(5).map(|t| t.id()), tr("sec_macros")),
            (Tab::Tickers, self.screen_icons.get(6).map(|t| t.id()), tr("sec_tickers")),
            (Tab::Valorant, self.screen_icons.get(2).map(|t| t.id()), "Valorant"),
            (Tab::Discord, self.macro_icons.get(10).map(|t| t.0.id()), "Discord"),
        ];
        for (tab, icon, label) in items {
            if nav_item(ui, icon, label, self.tab == tab).clicked() {
                self.tab = tab;
            }
        }
        ui.with_layout(egui::Layout::bottom_up(egui::Align::Min), |ui| {
            self.lang_switch(ui, snap);
            ui.add_space(10.0);
            ui.horizontal(|ui| {
                draw_dot(ui, status_color(&snap.status));
                let full = format_status(&snap.status, &snap.ip);
                let short = full.split(" · ").next().unwrap_or("").to_string();
                ui.add(egui::Label::new(RichText::new(short).size(12.5).color(SUB)).truncate()).on_hover_text(full);
            });
        });
    }

    fn render_overview(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot, ctx: &egui::Context) {
        page_title(ui, tr("tab_status"), tr("sub_status"));

        card(ui, None, |ui| {
            let sub = if snap.status == "connected" { tr("st_sub_ok") } else { tr("st_sub_wait") };
            row(ui, &format_status(&snap.status, &snap.ip), Some((sub, SUB)), |ui| {
                if btn(ui, tr("btn_switch")).clicked() {
                    self.pair_ip = snap.ip.clone();
                    self.mode = ViewMode::Pairing;
                    self.start_scan();
                }
                if !snap.ip.is_empty() && btn(ui, tr("btn_web")).clicked() {
                    open_board_panel(&snap.ip);
                }
            });
        });

        let t = &snap.telemetry;
        let temp = |v: f64, approx: bool| if v > 0.0 { format!("{}{v:.0} °C", if approx { "~" } else { "" }) } else { "—".into() };
        section(ui, tr("sec_telemetry"));
        ui.columns(4, |c| {
            stat_tile(&mut c[0], "CPU", &format!("{:.0}%", t.cpu), &temp(t.cpu_t, t.cpu_t_approx == Some(true)), Some((t.cpu, CPU_COL)));
            let gpu = if t.gpu >= 0.0 { format!("{:.0}%", t.gpu) } else { "—".into() };
            stat_tile(&mut c[1], "GPU", &gpu, &temp(t.gpu_t, false), Some((t.gpu.max(0.0), GPU_COL)));
            let gb = if t.ram_gb.is_empty() { "—".into() } else { format!("{} GB", t.ram_gb) };
            stat_tile(&mut c[2], "RAM", &format!("{:.0}%", t.ram), &gb, Some((t.ram, RAM_COL)));
            stat_tile(&mut c[3], tr("net"), &fmt_rate(t.net_down), &format!("⏶ {}", fmt_rate(t.net_up)), None);
        });
        ui.add_space(GAP);

        card(ui, Some(tr("sec_actions")), |ui| {
            row(ui, tr("act_feeds"), Some((tr("act_feeds_hint"), SUB)), |ui| {
                if btn(ui, tr("btn_feeds")).clicked() {
                    self.agent.refresh_all_feeds();
                    self.toast(tr("feeds_ok"));
                }
            });
            row(ui, tr("act_cal"), Some((tr("act_cal_hint"), SUB)), |ui| {
                if btn(ui, tr("btn_cal")).clicked() {
                    self.agent.trigger_touch_cal();
                    self.toast(tr("cal_ok"));
                }
            });
        });

        card(ui, Some(tr("sec_app")), |ui| {
            if cfg!(windows) {
                row(ui, tr("m_autostart"), None, |ui| {
                    let mut auto = self.autostart_on;
                    if toggle(ui, &mut auto).changed() {
                        self.agent.set_autostart(auto);
                        self.autostart_on = self.agent.cfg.snapshot().autostart;
                    }
                });
            }
            row(ui, tr("act_tray"), Some((tr("act_tray_hint"), SUB)), |ui| {
                if btn(ui, tr("btn_hide")).clicked() {
                    self.visible = false;
                    ctx.send_viewport_cmd(ViewportCommand::Visible(false));
                }
            });
            row(ui, tr("btn_logs"), Some((tr("act_logs_hint"), SUB)), |ui| {
                if btn(ui, tr("btn_open")).clicked() {
                    if let Some(p) = log_path().parent() {
                        open_folder(p);
                    }
                }
            });
        });
    }

    /// Board pages need the board's settings; until they arrive show one clear next step.
    fn need_display(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) -> bool {
        if snap.settings.is_some() {
            return false;
        }
        card(ui, None, |ui| {
            row(ui, &format_status(&snap.status, &snap.ip), Some((tr("need_display"), SUB)), |ui| {
                if primary_btn(ui, tr("btn_pair")).clicked() {
                    self.pair_ip = snap.ip.clone();
                    self.mode = ViewMode::Pairing;
                    self.start_scan();
                }
            });
        });
        true
    }

    fn render_display(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        page_title(ui, tr("tab_display"), tr("sub_display"));
        if self.need_display(ui, snap) {
            return;
        }

        card(ui, Some(tr("sec_location")), |ui| {
            let info = self.geo_info.clone();
            let hint = if info.is_empty() { (tr("geo_about"), SUB) } else { (info.as_str(), if self.geo_err { RED } else { SUB }) };
            row(ui, tr("geo_city"), Some(hint), |ui| {
                let busy = self.geo_rx.is_some();
                let find = if busy {
                    ui.spinner();
                    false
                } else {
                    btn(ui, tr("geo_find")).clicked()
                };
                let resp = ui.add_enabled(!busy, field(&mut self.draft.city, 170.0).hint_text(RichText::new(tr("geo_hint")).color(MUTED)));
                if resp.changed() {
                    self.draft_dirty = true;
                    self.city_dirty = true;
                    self.geo_info.clear();
                }
                let enter = resp.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                if find || (enter && !busy) {
                    self.start_geocode(false);
                }
            });
        });

        card(ui, Some(tr("sec_bright")), |ui| {
            let mut preview = false;
            row(ui, tr("br_day"), None, |ui| preview |= percent_slider(ui, &mut self.draft.brightness, 10..=100));
            row(ui, tr("autodim"), Some((tr("autodim_hint"), SUB)), |ui| {
                self.draft_dirty |= toggle(ui, &mut self.draft.autodim).changed();
            });
            row(ui, tr("night_clock"), Some((tr("night_hint"), SUB)), |ui| {
                self.draft_dirty |= toggle(ui, &mut self.draft.night_clock).changed();
            });
            row(ui, tr("pc_off_clock"), Some((tr("pc_off_hint"), SUB)), |ui| {
                self.draft_dirty |= toggle(ui, &mut self.draft.pc_off_clock).changed();
            });
            if self.draft.night_clock || self.draft.pc_off_clock || self.draft.autodim {
                row(ui, tr("br_night"), None, |ui| preview |= percent_slider(ui, &mut self.draft.night_brightness, 1..=50));
            }
            if preview {
                self.draft_dirty = true;
                self.send_preview_throttled();
            }
        });

        section(ui, tr("theme"));
        ui.columns(THEME_NAMES.len(), |cols| {
            for (i, ui) in cols.iter_mut().enumerate() {
                let colors = match THEME_COLORS.get(i) {
                    Some(c) => c.map(rgb),
                    None => std::array::from_fn(|k| {
                        self.draft.custom_colors.get(k).and_then(|h| Color32::from_hex(h).ok()).unwrap_or(Color32::BLACK)
                    }),
                };
                if theme_tile(ui, loc(THEME_NAMES[i]), colors, self.draft.theme as usize == i).clicked() {
                    self.draft.theme = i as u8;
                    self.draft_dirty = true;
                }
            }
        });
        ui.add_space(GAP);

        card(ui, None, |ui| {
            if self.draft.theme == 4 && self.draft.custom_colors.len() == 5 {
                for i in 0..5 {
                    row(ui, loc(COLOR_LABELS[i]), None, |ui| {
                        let mut c = Color32::from_hex(&self.draft.custom_colors[i]).unwrap_or(Color32::BLACK);
                        if ui.color_edit_button_srgba(&mut c).changed() {
                            self.draft.custom_colors[i] = format!("#{:02x}{:02x}{:02x}", c.r(), c.g(), c.b());
                            self.draft_dirty = true;
                        }
                    });
                }
            }
            row(ui, tr("rotation"), None, |ui| {
                if let Some(r) = segmented(ui, "rot", &["0°", "90°", "180°", "270°"], Some(self.draft.rotation as usize)) {
                    self.draft.rotation = r as u8;
                    self.draft_dirty = true;
                }
            });
        });

        card(ui, Some(tr("sec_screens")), |ui| {
            let mut swap: Option<(usize, usize)> = None;
            let len = self.draft.screens.len();
            let on_count = self.draft.screens.iter().filter(|s| s.on).count();
            for i in 0..len {
                let id = self.draft.screens[i].id as usize;
                let name = SCREEN_NAMES.get(id).map_or("?", |&n| loc(n));
                let icon = self.screen_icons.get(id).map(|t| t.id());
                icon_row(ui, icon, name, None, |ui| {
                    let on = &mut self.draft.screens[i].on;
                    // The board needs at least one screen.
                    let can_toggle = !*on || on_count > 1;
                    self.draft_dirty |= ui.add_enabled_ui(can_toggle, |ui| toggle(ui, on).changed()).inner;
                    ui.add_space(8.0);
                    for (to, glyph, tip) in [(i + 1, "⏷", "move_down"), (i.wrapping_sub(1), "⏶", "move_up")] {
                        let b = egui::Button::new(glyph).min_size(Vec2::splat(28.0));
                        if ui.add_enabled(to < len, b).on_hover_text(tr(tip)).clicked() {
                            swap = Some((i, to));
                        }
                    }
                });
            }
            if let Some((a, b)) = swap {
                self.draft.screens.swap(a, b);
                self.draft_dirty = true;
            }
        });
    }

    fn render_macros(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        page_title(ui, tr("sec_macros"), tr("sub_macros"));
        if self.need_display(ui, snap) {
            return;
        }
        let n = self.draft.macros.len().min(6);
        if n == 0 {
            return;
        }
        self.sel_macro = self.sel_macro.min(n - 1);

        for first in (0..n).step_by(3) {
            ui.columns(3, |cols| {
                for (k, ui) in cols.iter_mut().enumerate().take(n - first) {
                    let i = first + k;
                    let (rect, resp) = tile(ui, 92.0, self.sel_macro == i);
                    let name = action_name(&self.draft.macros[i].action);
                    let icon = egui::Rect::from_center_size(rect.center_top() + Vec2::new(0.0, 34.0), Vec2::splat(40.0));
                    self.paint_macro(ui, icon, i);
                    let mut job = egui::text::LayoutJob::simple_singleline(name.to_string(), egui::FontId::proportional(12.5), TEXT);
                    job.wrap = egui::text::TextWrapping::truncate_at_width(rect.width() - 16.0);
                    let g = ui.fonts(|f| f.layout_job(job));
                    ui.painter().galley(egui::pos2(rect.center().x - g.size().x / 2.0, rect.bottom() - 28.0), g, TEXT);
                    if resp.clicked() {
                        self.sel_macro = i;
                    }
                }
            });
        }
        ui.add_space(GAP);

        let i = self.sel_macro;
        let title = tr_fmt("mac_title", &[("{n}", &(i + 1).to_string())]);
        ui.push_id(("macro", i), |ui| {
            card(ui, Some(&title), |ui| {
                row(ui, tr("mac_action"), None, |ui| {
                    egui::ComboBox::from_id_salt("act").width(220.0).selected_text(action_name(&self.draft.macros[i].action)).show_ui(ui, |ui| {
                        for &(en, uk, act) in ACTION_PRESETS {
                            if ui.selectable_label(self.draft.macros[i].action == act, loc((en, uk))).clicked() {
                                self.draft.macros[i].action = act.into();
                                self.draft_dirty = true;
                            }
                        }
                    });
                });
                row(ui, tr("mac_cmd"), Some((tr("mac_cmd_hint"), SUB)), |ui| {
                    self.draft_dirty |= ui.add(field(&mut self.draft.macros[i].action, 200.0).font(egui::TextStyle::Monospace)).changed();
                });
                row(ui, tr("mac_toggle"), Some((tr("mac_toggle_hint"), SUB)), |ui| {
                    self.draft_dirty |= toggle(ui, &mut self.draft.macros[i].toggle).changed();
                });
                let ico = (self.draft.macros[i].icon as usize).min(MACRO_ICON_NAMES.len() - 1);
                row(ui, tr("mac_icon"), None, |ui| {
                    egui::ComboBox::from_id_salt("ico").width(220.0).selected_text(loc(MACRO_ICON_NAMES[ico])).show_ui(ui, |ui| {
                        for (k, &name) in MACRO_ICON_NAMES.iter().enumerate() {
                            let b = match self.macro_icons.get(k) {
                                Some((tex, _)) => egui::Button::image_and_text(
                                    egui::Image::new((tex.id(), Vec2::splat(ICON))).tint(TEXT),
                                    loc(name),
                                ),
                                None => egui::Button::new(loc(name)),
                            };
                            if ui.add(b.selected(ico == k).frame(ico == k)).clicked() {
                                self.draft.macros[i].icon = k as u8;
                                self.draft_dirty = true;
                                ui.close_menu();
                            }
                        }
                    });
                });
                if self.macro_icons.get(ico).is_some_and(|t| t.1 == 0) {
                    // Brand logos carry their own tile color on the board, so color only applies to plain icons.
                    row(ui, tr("mac_color"), None, |ui| {
                        for (c, &col) in MACRO_COLORS.iter().enumerate().rev() {
                            if swatch(ui, col, self.draft.macros[i].color as usize == c).on_hover_text(loc(MACRO_COLOR_NAMES[c])).clicked() {
                                self.draft.macros[i].color = c as u8;
                                self.draft_dirty = true;
                            }
                        }
                    });
                }
                let has = self.draft.macros[i].has_icon;
                row(ui, tr("mac_image"), Some((tr(if has { "mac_image_on" } else { "mac_image_hint" }), SUB)), |ui| {
                    if btn(ui, tr("ico_pick")).clicked() {
                        self.pick_icon = Some(i);
                    }
                    if has && confirm_btn(ui, "ico_clear", tr("ico_clear")) {
                        self.draft.macros[i].has_icon = false;
                        self.own_icons[i] = None;
                        self.agent.push_macro_icon(i as u8, None);
                        self.toast(tr_fmt("ico_cleared", &[("{n}", &(i + 1).to_string())]));
                    }
                });
            });
        });
    }

    fn render_tickers(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        page_title(ui, tr("sec_tickers"), tr("sub_tickers"));
        if self.need_display(ui, snap) {
            return;
        }
        card(ui, None, |ui| {
            for (i, t) in self.draft.tickers.iter_mut().take(4).enumerate() {
                row(ui, &tr_fmt("tick_slot", &[("{n}", &(i + 1).to_string())]), None, |ui| {
                    if ui.add(field(t, 160.0)).changed() {
                        *t = t.to_ascii_uppercase();
                        self.draft_dirty = true;
                    }
                });
            }
        });
        ui.label(RichText::new(format!("{} {}", tr("tick_examples"), TICKER_PRESETS.join(", "))).size(12.5).color(MUTED));
    }

    fn render_valorant(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        page_title(ui, "Valorant", tr("sub_val"));
        let cfg = self.agent.cfg.snapshot();
        card(ui, Some(tr("sec_val_acc")), |ui| {
            const REGIONS: [&str; 6] = ["eu", "na", "ap", "kr", "latam", "br"];
            row(ui, tr("val_region"), None, |ui| {
                let cur = REGIONS.iter().position(|r| *r == self.riot_region);
                if let Some(i) = segmented(ui, "region", &["EU", "NA", "AP", "KR", "LATAM", "BR"], cur) {
                    self.riot_region = REGIONS[i].into();
                }
            });
            row(ui, "Riot ID", None, |ui| {
                ui.add(field(&mut self.riot_tag, 60.0).hint_text(RichText::new("TAG").color(MUTED)));
                ui.label(RichText::new("#").color(MUTED));
                ui.add(field(&mut self.riot_name, 124.0).hint_text(RichText::new(tr("val_name")).color(MUTED)));
            });
            row(ui, tr("val_key"), None, |ui| {
                let hint = if cfg.henrik_key.is_empty() { "HDEV-xxxxxxxx-..." } else { tr("val_key_kept") };
                ui.add(field(&mut self.henrik_key_input, 232.0).password(true).hint_text(RichText::new(hint).color(MUTED)));
            });
            row(ui, "", None, |ui| {
                if primary_btn(ui, tr("val_save")).clicked() {
                    let key = self.henrik_key_input.trim().to_string();
                    self.agent.save_riot_config(
                        self.riot_region.clone(),
                        self.riot_name.trim().to_string(),
                        self.riot_tag.trim().trim_start_matches('#').to_string(),
                        key,
                    );
                    self.henrik_key_input.clear();
                    self.toast(tr("val_saved"));
                }
                if !cfg.henrik_key.is_empty() && confirm_btn(ui, "key_clear", tr("val_key_clear")) {
                    self.agent.clear_riot_key();
                    self.toast(tr("val_key_cleared"));
                }
                ui.add_space(8.0);
                let link = egui::Link::new(RichText::new(tr("key_how")).color(ACCENT));
                if ui.add(link).clicked() {
                    self.key_guide = true;
                }
            });
        });

        card(ui, Some(tr("sec_val_board")), |ui| {
            let game = format_game(&snap.game_kind, snap.game_score);
            let hint = if snap.live_enabled && !snap.board_live_enabled { (tr("live_disabled_board"), AMBER) } else { (game.as_str(), SUB) };
            row(ui, tr("m_live"), Some(hint), |ui| {
                let mut live_on = snap.live_enabled;
                if toggle(ui, &mut live_on).changed() {
                    self.agent.set_live_enabled(live_on);
                }
            });
            if snap.settings.is_some() {
                row(ui, tr("val_auto"), Some((tr("val_auto_hint"), SUB)), |ui| {
                    self.draft_dirty |= toggle(ui, &mut self.draft.autoswitch).changed();
                });
                row(ui, tr("val_enemy"), Some((tr("val_enemy_hint"), SUB)), |ui| {
                    self.draft_dirty |= toggle(ui, &mut self.draft.enemy_stats).changed();
                });
            }
        });
    }

    /// Steps to get a HenrikDev API key, in a small window over the Valorant tab.
    fn render_key_guide(&mut self, ctx: &egui::Context) {
        egui::Window::new(tr("key_how"))
            .open(&mut self.key_guide)
            .collapsible(false)
            .resizable(false)
            .anchor(egui::Align2::CENTER_CENTER, [0.0, 0.0])
            .frame(Frame::window(&ctx.style()).fill(BG).inner_margin(Margin::same(16)))
            .show(ctx, |ui| {
                ui.set_width(500.0);
                card(ui, None, |ui| {
                    row(ui, tr("key_1"), Some((tr("key_1_hint"), SUB)), |ui| {
                        if primary_btn(ui, tr("key_1_btn")).clicked() {
                            open_url_safe(HENRIK_DASHBOARD);
                        }
                    });
                    row(ui, tr("key_2"), Some((tr("key_2_hint"), SUB)), |_| {});
                    row(ui, tr("key_3"), Some((tr("key_3_hint"), SUB)), |_| {});
                    row(ui, tr("key_4"), Some((tr("key_4_hint"), SUB)), |_| {});
                });
            });
    }

    fn render_discord(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        page_title(ui, "Discord", tr("sub_dc"));
        let on_off = |v: Option<bool>| if v == Some(true) { tr("dc_on") } else { tr("dc_live") };
        let (txt, col) = match snap.discord.status.as_str() {
            "ok" => (tr_fmt("dc_ok", &[("{mute}", on_off(snap.discord.mute)), ("{deaf}", on_off(snap.discord.deaf))]), GREEN),
            "need_auth" => (tr("dc_need_auth").to_string(), AMBER),
            "authorizing" => (tr("dc_authorizing").to_string(), AMBER),
            "no_discord" => (tr("dc_no_discord").to_string(), SUB),
            "error" => (tr_fmt("dc_error", &[("{err}", &snap.discord.error)]), RED),
            _ => (tr("dc_off").to_string(), SUB),
        };
        card(ui, None, |ui| {
            row(ui, tr("dc_state"), Some((&txt, col)), |ui| {
                if self.agent.cfg.snapshot().discord_configured() && confirm_btn(ui, "dc_off", tr("dc_disconnect")) {
                    self.agent.discord.disconnect();
                    self.dc_id.clear();
                    self.dc_secret.clear();
                }
            });
            row(ui, tr("dc_id"), None, |ui| {
                ui.add(field(&mut self.dc_id, 232.0));
            });
            row(ui, tr("dc_secret"), None, |ui| {
                ui.add(field(&mut self.dc_secret, 232.0).password(true));
            });
            row(ui, "", None, |ui| {
                if primary_btn(ui, tr("dc_connect")).clicked() {
                    let id = self.dc_id.trim().to_string();
                    let sec = self.dc_secret.trim().to_string();
                    if id.chars().all(|c| c.is_ascii_digit()) && id.len() >= 15 && !sec.is_empty() {
                        self.agent.discord.request_auth(id, sec);
                    } else {
                        self.toast_err(tr("dc_invalid"));
                    }
                }
            });
        });
    }

    /// Macro slot as the board draws it: own image, or the preset glyph on its slot/brand color.
    fn paint_macro(&self, ui: &egui::Ui, rect: egui::Rect, i: usize) {
        let m = &self.draft.macros[i];
        if let (true, Some(tex)) = (m.has_icon, &self.own_icons[i]) {
            egui::Image::new((tex.id(), rect.size())).corner_radius(CornerRadius::same(10)).paint_at(ui, rect);
            return;
        }
        let Some((tex, brand)) = self.macro_icons.get(m.icon as usize).or_else(|| self.macro_icons.first()) else { return };
        let (bg, fg) = if *brand != 0 {
            (rgb(*brand), Color32::WHITE)
        } else {
            (MACRO_COLORS.get(m.color as usize).copied().unwrap_or(MACRO_COLORS[0]), BG)
        };
        ui.painter().rect_filled(rect, CornerRadius::same(10), bg);
        egui::Image::new((tex.id(), Vec2::splat(ICON))).tint(fg).paint_at(ui, egui::Rect::from_center_size(rect.center(), Vec2::splat(ICON)));
    }

    fn render_pairing(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        ui.horizontal(|ui| {
            self.render_brand(ui, snap);
            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                self.lang_switch(ui, snap);
                if self.agent.cfg.snapshot().paired() && btn(ui, tr("btn_back")).clicked() {
                    self.mode = ViewMode::Dashboard;
                }
            });
        });
        ui.add_space(20.0);
        page_title(ui, tr("d_pair_title"), tr("d_intro"));

        card(ui, Some(tr("d_step1")), |ui| {
            for b in self.boards.clone() {
                let sub = format!("{} · v{}", b.ip, b.fw.trim_start_matches('v'));
                row(ui, &b.name, Some((&sub, SUB)), |ui| {
                    if self.pair_ip == b.ip {
                        ui.label(RichText::new(tr("d_selected")).color(GREEN));
                    } else if btn(ui, tr("d_select")).clicked() {
                        self.pair_ip = b.ip.clone();
                    }
                });
            }
            row(ui, tr("d_manual"), None, |ui| {
                if self.scanning {
                    ui.spinner();
                } else if btn(ui, tr("d_search")).clicked() {
                    self.start_scan();
                }
                ui.add(field(&mut self.pair_ip, 130.0).hint_text(RichText::new("192.168.1.50").color(MUTED)));
            });
        });

        card(ui, Some(tr("d_step2")), |ui| {
            row(ui, tr("d_code"), None, |ui| {
                ui.add(field(&mut self.pair_pin, 60.0).hint_text(RichText::new("0000").color(MUTED)).char_limit(PIN_LENGTH).font(egui::TextStyle::Monospace));
                ui.add_enabled_ui(!self.pair_busy, |ui| {
                    if btn(ui, tr("d_show")).clicked() {
                        self.start_show_code();
                    }
                });
            });
            if cfg!(windows) {
                row(ui, tr("d_autostart"), None, |ui| {
                    toggle(ui, &mut self.pair_autostart);
                });
            }
        });

        ui.allocate_ui_with_layout(Vec2::new(ui.available_width(), 40.0), egui::Layout::right_to_left(egui::Align::Center), |ui| {
            ui.add_enabled_ui(!self.pair_busy, |ui| {
                if primary_btn(ui, tr("d_connect")).clicked() {
                    self.start_pair();
                }
            });
            if self.pair_busy {
                ui.spinner();
            }
            ui.with_layout(egui::Layout::left_to_right(egui::Align::Center), |ui| {
                ui.add(egui::Label::new(RichText::new(&self.pair_msg).color(if self.pair_err { RED } else { SUB })).wrap());
            });
        });
    }
}

impl eframe::App for ControlCenterApp {
    fn update(&mut self, ctx: &egui::Context, frame: &mut eframe::Frame) {
        // Override eframe 0.31's unconditional window.set_visible(true) on frame 1 when launched with --background.
        if std::mem::take(&mut self.hide_on_first_frame) && !self.visible {
            ctx.send_viewport_cmd(ViewportCommand::Visible(false));
        }

        // Moved to a monitor with another scale: redraw icons for it instead of stretching them.
        if self.icon_ppp != ctx.pixels_per_point() {
            self.icon_ppp = ctx.pixels_per_point();
            self.logo_tex = load_logo(ctx);
            (self.macro_icons, self.screen_icons) = load_icons(ctx);
        }

        self.drain_tray_actions(ctx);
        self.poll_bg();
        self.poll_geocode();

        // Hide to tray on X button unless quitting
        if ctx.input(|i| i.viewport().close_requested()) && !self.quitting {
            ctx.send_viewport_cmd(ViewportCommand::CancelClose);
            ctx.send_viewport_cmd(ViewportCommand::Visible(false));
            self.visible = false;
        }

        let snap = self.agent.snapshot();
        if snap.settings_rejects != self.last_rejects {
            self.last_rejects = snap.settings_rejects;
            // Keep what the user typed so it can be corrected; Discard returns to the board's copy.
            self.draft_dirty = true;
            self.toast_err(tr("save_reject"));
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

        if self.mode == ViewMode::Dashboard {
            egui::SidePanel::left("nav")
                .exact_width(196.0)
                .resizable(false)
                .show_separator_line(false)
                .frame(Frame::NONE.fill(SIDE).inner_margin(Margin::symmetric(12, 16)))
                .show(ctx, |ui| self.render_sidebar(ui, &snap));
            if self.draft_dirty {
                egui::TopBottomPanel::bottom("save_bar")
                    .frame(Frame::NONE.fill(CARD).inner_margin(Margin::symmetric(24, 10)))
                    .show(ctx, |ui| self.render_save_bar(ui, &snap));
            }
        }

        egui::CentralPanel::default().frame(Frame::NONE.fill(BG)).show(ctx, |ui| {
            let key = if self.mode == ViewMode::Pairing { 99 } else { self.tab as u8 };
            egui::ScrollArea::vertical().id_salt(key).auto_shrink([false; 2]).show(ui, |ui| {
                // Keep lines short on wide windows: cap the column and center it.
                let max_w = if self.mode == ViewMode::Pairing { 560.0 } else { 720.0 };
                let side = ((ui.available_width() - max_w) / 2.0).max(24.0);
                let col = ui.available_rect_before_wrap().shrink2(Vec2::new(side, 20.0));
                ui.scope_builder(egui::UiBuilder::new().max_rect(col), |ui| match (self.mode, self.tab) {
                    (ViewMode::Pairing, _) => self.render_pairing(ui, &snap),
                    (_, Tab::Overview) => self.render_overview(ui, &snap, ctx),
                    (_, Tab::Display) => self.render_display(ui, &snap),
                    (_, Tab::Macros) => self.render_macros(ui, &snap),
                    (_, Tab::Tickers) => self.render_tickers(ui, &snap),
                    (_, Tab::Valorant) => self.render_valorant(ui, &snap),
                    (_, Tab::Discord) => self.render_discord(ui, &snap),
                });
            });
        });

        if self.mode == ViewMode::Dashboard && self.tab == Tab::Valorant {
            self.render_key_guide(ctx);
        }

        if let Some((msg, is_err, _)) = self.save_toast.as_ref().filter(|t| Instant::now() < t.2) {
            egui::Area::new("toast".into()).order(egui::Order::Foreground).interactable(false).anchor(egui::Align2::RIGHT_TOP, [-24.0, 20.0]).show(ctx, |ui| {
                Frame::popup(ui.style()).fill(ELEV).inner_margin(Margin::symmetric(14, 10)).show(ui, |ui| {
                    ui.horizontal(|ui| {
                        draw_dot(ui, if *is_err { RED } else { GREEN });
                        ui.label(RichText::new(msg).color(TEXT));
                    });
                });
            });
        }

        // Modal native dialog: opened outside the layout closures, owned by our window.
        if let Some(i) = self.pick_icon.take() {
            let dlg = rfd::FileDialog::new().set_parent(&*frame).add_filter("PNG, JPG, BMP, WebP", &["png", "jpg", "jpeg", "bmp", "webp"]);
            if let Some(path) = dlg.pick_file() {
                self.upload_icon(ctx, i, &path);
            }
        }

        self.shown.store(self.visible, Ordering::Relaxed);
        if self.visible {
            self.settling = 0;
        } else {
            self.settle_hidden();
        }
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.agent.stop();
        if let Some(h) = self.agent_thread.take() {
            let _ = h.join();
        }
    }
}

/// Catppuccin defaults of the board's macro slot palette (Blue, Mauve, Red, Green, Peach, Teal).
const MACRO_COLORS: &[Color32] = &[
    Color32::from_rgb(0x89, 0xb4, 0xfa),
    Color32::from_rgb(0xcb, 0xa6, 0xf7),
    Color32::from_rgb(0xf3, 0x8b, 0xa8),
    Color32::from_rgb(0xa6, 0xe3, 0xa1),
    Color32::from_rgb(0xfa, 0xb3, 0x87),
    Color32::from_rgb(0x94, 0xe2, 0xd5),
];

const SHEET_CELL: u32 = 96;
const SHEET_COLS: u32 = 8;

/// 8-bit masks of the board's icons, made by scripts/gen_macro_icons.py next to the firmware bitmaps:
/// macro presets first, then one glyph per screen.
fn icon_sheet() -> image::GrayImage {
    image::load_from_memory(include_bytes!("../assets/icons.png")).expect("icons.png is embedded").into_luma8()
}

/// -> (macro presets with brand color, screen tab glyphs), rasterized for the current display scale.
fn load_icons(ctx: &egui::Context) -> (Vec<(egui::TextureHandle, u32)>, Vec<egui::TextureHandle>) {
    let sheet = icon_sheet();
    let px = (ICON * ctx.pixels_per_point()).round().clamp(16.0, SHEET_CELL as f32) as u32;
    let load = |i: usize| {
        let (col, row) = (i as u32 % SHEET_COLS, i as u32 / SHEET_COLS);
        let cell = image::imageops::crop_imm(&sheet, col * SHEET_CELL, row * SHEET_CELL, SHEET_CELL, SHEET_CELL).to_image();
        // Whole ratios average exact pixel blocks and stay on the icon grid; the rest need a real filter.
        let mask = if SHEET_CELL % px == 0 {
            image::imageops::thumbnail(&cell, px, px)
        } else {
            image::imageops::resize(&cell, px, px, image::imageops::FilterType::Lanczos3)
        };
        let rgba: Vec<u8> = mask.as_raw().iter().flat_map(|&a| [255, 255, 255, a]).collect();
        let img = egui::ColorImage::from_rgba_unmultiplied([px as usize, px as usize], &rgba);
        ctx.load_texture(format!("icon_{i}"), img, egui::TextureOptions::LINEAR)
    };
    let brands = parse_brands(include_str!("../../src/macro_icons.cpp"));
    let presets = brands.len();
    let macros = brands.into_iter().enumerate().map(|(i, brand)| (load(i), brand)).collect();
    (macros, (0..SCREEN_NAMES.len()).map(|i| load(presets + i)).collect())
}

fn load_logo(ctx: &egui::Context) -> egui::TextureHandle {
    let px = (LOGO * ctx.pixels_per_point()).round().max(16.0) as u32;
    let img = egui::ColorImage::from_rgba_unmultiplied([px as usize, px as usize], &render_rgba(px, None));
    ctx.load_texture("cyd_logo", img, egui::TextureOptions::LINEAR)
}

/// Brand color (0 = none) of each macro preset, read from the firmware table so both always match.
fn parse_brands(src: &str) -> Vec<u32> {
    let table = &src[src.find("MACRO_PRESET_ICONS[").unwrap_or(src.len())..];
    table[..table.find("};").unwrap_or(table.len())]
        .lines()
        .filter_map(|l| {
            let brand = l.trim().strip_prefix("{BMP[")?.split(',').nth(2)?.trim().trim_end_matches('}');
            brand.strip_prefix("0x").map_or(brand.parse().ok(), |h| u32::from_str_radix(h, 16).ok())
        })
        .collect()
}

// ---- Design system: one spacing scale, one accent, label-left / control-right rows ----

fn semi(size: f32) -> egui::FontId {
    egui::FontId::new(size, FontFamily::Name("semibold".into()))
}

fn rgb(c: u32) -> Color32 {
    Color32::from_rgb((c >> 16) as u8, (c >> 8) as u8, c as u8)
}

fn status_color(status: &str) -> Color32 {
    match status {
        "connected" => GREEN,
        "searching" => AMBER,
        "offline" => RED,
        _ => MUTED,
    }
}

fn action_name(action: &str) -> &str {
    ACTION_PRESETS.iter().find(|p| p.2 == action).map_or(action, |&(en, uk, _)| loc((en, uk)))
}

fn page_title(ui: &mut egui::Ui, title: &str, sub: &str) {
    ui.label(RichText::new(title).font(semi(22.0)).color(TEXT));
    ui.label(RichText::new(sub).size(13.0).color(SUB));
    ui.add_space(14.0);
}

fn section(ui: &mut egui::Ui, title: &str) {
    ui.label(RichText::new(title).font(semi(13.5)).color(TEXT));
    ui.add_space(2.0);
}

/// Full-width group of rows with an optional heading above it.
fn card(ui: &mut egui::Ui, title: Option<&str>, body: impl FnOnce(&mut egui::Ui)) {
    if let Some(t) = title {
        section(ui, t);
    }
    Frame::NONE
        .fill(CARD)
        .stroke(Stroke::new(1.0, BORDER))
        .corner_radius(CornerRadius::same(10))
        .inner_margin(Margin::symmetric(16, 4))
        .show(ui, |ui| {
            ui.set_min_width(ui.available_width());
            ui.spacing_mut().item_spacing.y = 0.0;
            body(ui);
        });
    ui.add_space(GAP);
}

fn row(ui: &mut egui::Ui, label: &str, hint: Option<(&str, Color32)>, control: impl FnOnce(&mut egui::Ui)) {
    icon_row(ui, None, label, hint, control);
}

fn icon_row(ui: &mut egui::Ui, icon: Option<egui::TextureId>, label: &str, hint: Option<(&str, Color32)>, control: impl FnOnce(&mut egui::Ui)) {
    // Anything already in the card: separate this row from it.
    if ui.min_rect().height() > 1.0 {
        let y = ui.cursor().top();
        ui.painter().hline(ui.max_rect().x_range(), y, Stroke::new(1.0, BORDER));
    }
    let size = Vec2::new(ui.available_width(), if hint.is_some() { 58.0 } else { 48.0 });
    ui.push_id(label, |ui| {
        ui.allocate_ui_with_layout(size, egui::Layout::right_to_left(egui::Align::Center), |ui| {
            control(ui);
            ui.add_space(8.0);
            ui.with_layout(egui::Layout::left_to_right(egui::Align::Center), |ui| {
                if let Some(id) = icon {
                    ui.add(egui::Image::new((id, Vec2::splat(ICON))).tint(SUB));
                    ui.add_space(4.0);
                }
                let fmt = |size, color| egui::TextFormat::simple(egui::FontId::proportional(size), color);
                let mut job = egui::text::LayoutJob::single_section(label.to_string(), fmt(13.5, TEXT));
                if let Some((h, color)) = hint {
                    job.append(&format!("\n{h}"), 0.0, fmt(12.5, color));
                }
                ui.add(egui::Label::new(job).wrap().selectable(false));
            });
        });
    });
}

fn focus_ring(ui: &egui::Ui, r: &egui::Response, radius: u8) {
    if r.has_focus() {
        ui.painter().rect_stroke(r.rect, CornerRadius::same(radius), Stroke::new(2.0, TEXT), egui::StrokeKind::Outside);
    }
}

fn nav_item(ui: &mut egui::Ui, icon: Option<egui::TextureId>, label: &str, active: bool) -> egui::Response {
    let (rect, resp) = ui.allocate_exact_size(Vec2::new(ui.available_width(), 38.0), egui::Sense::click());
    resp.widget_info(|| egui::WidgetInfo::selected(egui::WidgetType::SelectableLabel, true, active, label));
    let hover = ui.ctx().animate_bool(resp.id, resp.hovered());
    let fill = if active { SELECT } else { Color32::TRANSPARENT.lerp_to_gamma(ELEV, hover) };
    ui.painter().rect_filled(rect, CornerRadius::same(8), fill);
    let fg = if active { TEXT } else { SUB };
    if let Some(id) = icon {
        let r = egui::Rect::from_center_size(rect.left_center() + Vec2::new(24.0, 0.0), Vec2::splat(ICON));
        egui::Image::new((id, r.size())).tint(if active { ACCENT } else { SUB }).paint_at(ui, r);
    }
    let font = if active { semi(13.5) } else { egui::FontId::proportional(13.5) };
    ui.painter().text(rect.left_center() + Vec2::new(46.0, 0.0), egui::Align2::LEFT_CENTER, label, font, fg);
    focus_ring(ui, &resp, 8);
    resp
}

/// Selectable surface shared by the macro grid and theme previews.
fn tile(ui: &mut egui::Ui, height: f32, active: bool) -> (egui::Rect, egui::Response) {
    let (rect, resp) = ui.allocate_exact_size(Vec2::new(ui.available_width(), height), egui::Sense::click());
    let fill = if resp.hovered() { ELEV } else { CARD };
    let stroke = if active { Stroke::new(2.0, ACCENT) } else { Stroke::new(1.0, BORDER) };
    ui.painter().rect(rect, CornerRadius::same(10), fill, stroke, egui::StrokeKind::Inside);
    focus_ring(ui, &resp, 10);
    (rect, resp)
}

/// `c` = background, card, text, accent 1, accent 2.
fn theme_tile(ui: &mut egui::Ui, name: &str, c: [Color32; 5], active: bool) -> egui::Response {
    let (rect, resp) = tile(ui, 92.0, active);
    let p = ui.painter();
    let scr = egui::Rect::from_min_max(rect.min + Vec2::splat(8.0), egui::pos2(rect.right() - 8.0, rect.bottom() - 30.0));
    p.rect(scr, CornerRadius::same(6), c[0], Stroke::new(1.0, BORDER), egui::StrokeKind::Inside);
    let inner = scr.shrink(8.0);
    p.rect_filled(inner, CornerRadius::same(4), c[1]);
    let line = |y: f32, w: f32, col| {
        let r = egui::Rect::from_min_size(inner.min + Vec2::new(6.0, y), Vec2::new((inner.width() - 12.0) * w, 4.0));
        p.rect_filled(r, CornerRadius::same(2), col);
    };
    line(7.0, 0.9, c[2]);
    line(15.0, 0.65, c[3]);
    line(23.0, 0.4, c[4]);
    p.text(egui::pos2(rect.center().x, rect.bottom() - 15.0), egui::Align2::CENTER_CENTER, name, egui::FontId::proportional(12.5), TEXT);
    resp.widget_info(|| egui::WidgetInfo::selected(egui::WidgetType::RadioButton, true, active, name));
    resp
}

fn swatch(ui: &mut egui::Ui, col: Color32, active: bool) -> egui::Response {
    let (rect, resp) = ui.allocate_exact_size(Vec2::splat(28.0), egui::Sense::click());
    ui.painter().circle_filled(rect.center(), 10.0, col);
    if active || resp.has_focus() || resp.hovered() {
        ui.painter().circle_stroke(rect.center(), 13.0, Stroke::new(2.0, if active || resp.has_focus() { TEXT } else { MUTED }));
    }
    resp
}

fn toggle(ui: &mut egui::Ui, on: &mut bool) -> egui::Response {
    let (rect, mut resp) = ui.allocate_exact_size(Vec2::new(40.0, 24.0), egui::Sense::click());
    if resp.clicked() {
        *on = !*on;
        resp.mark_changed();
    }
    resp.widget_info(|| egui::WidgetInfo::selected(egui::WidgetType::Checkbox, ui.is_enabled(), *on, ""));
    let t = ui.ctx().animate_bool(resp.id, *on);
    let track = rect.shrink2(Vec2::new(0.0, 1.0));
    ui.painter().rect(track, CornerRadius::same(11), ELEV.lerp_to_gamma(ACCENT, t), Stroke::new(1.0, MUTED.lerp_to_gamma(ACCENT, t)), egui::StrokeKind::Inside);
    let x = egui::lerp(track.left() + 11.0..=track.right() - 11.0, t);
    ui.painter().circle_filled(egui::pos2(x, track.center().y), 7.0, SUB.lerp_to_gamma(BG, t));
    focus_ring(ui, &resp, 12);
    resp
}

/// Returns the newly picked segment, if any.
fn segmented(ui: &mut egui::Ui, key: &str, labels: &[&str], cur: Option<usize>) -> Option<usize> {
    let galleys: Vec<_> = labels
        .iter()
        .map(|l| ui.painter().layout_no_wrap(l.to_string(), egui::FontId::proportional(12.5), Color32::PLACEHOLDER))
        .collect();
    let total: f32 = galleys.iter().map(|g| g.size().x + 22.0).sum::<f32>() + 6.0;
    let (rect, _) = ui.allocate_exact_size(Vec2::new(total, 32.0), egui::Sense::hover());
    ui.painter().rect(rect, CornerRadius::same(8), ELEV, Stroke::new(1.0, BORDER), egui::StrokeKind::Inside);
    let mut x = rect.left() + 3.0;
    let mut picked = None;
    for (i, g) in galleys.into_iter().enumerate() {
        let r = egui::Rect::from_min_size(egui::pos2(x, rect.top() + 3.0), Vec2::new(g.size().x + 22.0, 26.0));
        x = r.right();
        let active = cur == Some(i);
        let resp = ui.interact(r, ui.id().with((key, i)), egui::Sense::click());
        resp.widget_info(|| egui::WidgetInfo::selected(egui::WidgetType::RadioButton, true, active, labels[i]));
        if active {
            ui.painter().rect_filled(r, CornerRadius::same(6), ACCENT);
        }
        let fg = if active { BG } else if resp.hovered() { TEXT } else { SUB };
        ui.painter().galley(r.center() - g.size() / 2.0, g, fg);
        focus_ring(ui, &resp, 6);
        if resp.clicked() && !active {
            picked = Some(i);
        }
    }
    picked
}

fn percent_slider(ui: &mut egui::Ui, v: &mut u8, range: std::ops::RangeInclusive<u8>) -> bool {
    ui.allocate_ui_with_layout(Vec2::new(40.0, 20.0), egui::Layout::right_to_left(egui::Align::Center), |ui| {
        ui.set_min_width(40.0);
        ui.label(RichText::new(format!("{v}%")).color(TEXT));
    });
    ui.scope(|ui| {
        ui.spacing_mut().slider_width = 180.0;
        ui.spacing_mut().interact_size.y = 18.0;
        let vis = ui.visuals_mut();
        vis.selection.bg_fill = ACCENT;
        vis.widgets.inactive.bg_fill = BORDER;
        for w in [&mut vis.widgets.inactive, &mut vis.widgets.hovered, &mut vis.widgets.active] {
            w.fg_stroke = Stroke::new(2.0, TEXT);
        }
        ui.add(egui::Slider::new(v, range).show_value(false).trailing_fill(true)).changed()
    })
    .inner
}

fn field(text: &mut String, width: f32) -> egui::TextEdit<'_> {
    egui::TextEdit::singleline(text)
        .desired_width(width)
        .margin(Margin::symmetric(10, 7))
        .vertical_align(egui::Align::Center)
}

fn styled_btn(ui: &mut egui::Ui, label: &str, font: egui::FontId, fg: Color32, fill: Color32, hover: Color32, line: Color32) -> egui::Response {
    ui.scope(|ui| {
        let w = &mut ui.visuals_mut().widgets;
        (w.inactive.weak_bg_fill, w.inactive.bg_stroke) = (fill, Stroke::new(1.0, line));
        (w.hovered.weak_bg_fill, w.hovered.bg_stroke) = (hover, Stroke::new(1.0, line));
        (w.active.weak_bg_fill, w.active.bg_stroke) = (hover, Stroke::new(1.0, line));
        let r = ui.add(egui::Button::new(RichText::new(label).font(font).color(fg)).min_size(Vec2::new(0.0, 32.0)));
        focus_ring(ui, &r, 8);
        r
    })
    .inner
}

fn primary_btn(ui: &mut egui::Ui, label: &str) -> egui::Response {
    styled_btn(ui, label, semi(13.0), BG, ACCENT, rgb(0x93adff), ACCENT)
}

fn btn(ui: &mut egui::Ui, label: &str) -> egui::Response {
    styled_btn(ui, label, egui::FontId::proportional(13.0), TEXT, ELEV, rgb(0x2d303a), BORDER)
}

/// Destructive action: the first click arms the button for 3 s, the second one confirms.
fn confirm_btn(ui: &mut egui::Ui, key: &str, label: &str) -> bool {
    let id = ui.id().with(key);
    let now = ui.input(|i| i.time);
    let armed = ui.data(|d| d.get_temp::<f64>(id)).is_some_and(|until| now < until);
    let clicked = if armed {
        styled_btn(ui, tr("confirm"), semi(13.0), RED, ELEV, rgb(0x2d303a), RED).clicked()
    } else {
        btn(ui, label).clicked()
    };
    if clicked {
        ui.data_mut(|d| d.insert_temp(id, if armed { 0.0 } else { now + 3.0 }));
    }
    clicked && armed
}

fn draw_dot(ui: &mut egui::Ui, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(10.0), egui::Sense::hover());
    ui.painter().circle_filled(rect.center(), 4.0, color);
}

fn stat_tile(ui: &mut egui::Ui, name: &str, value: &str, detail: &str, bar: Option<(f64, Color32)>) {
    let (rect, _) = ui.allocate_exact_size(Vec2::new(ui.available_width(), 104.0), egui::Sense::hover());
    let p = ui.painter();
    p.rect(rect, CornerRadius::same(10), CARD, Stroke::new(1.0, BORDER), egui::StrokeKind::Inside);
    let left = rect.min + Vec2::new(14.0, 0.0);
    let at = |y: f32, text: &str, font, col| {
        p.text(left + Vec2::new(0.0, y), egui::Align2::LEFT_CENTER, text, font, col);
    };
    at(20.0, name, egui::FontId::proportional(12.5), SUB);
    // Rates are long; percentages get the headline size.
    at(46.0, value, semi(if bar.is_some() { 24.0 } else { 17.0 }), TEXT);
    at(72.0, detail, egui::FontId::proportional(12.5), SUB);
    if let Some((pct, color)) = bar {
        let track = egui::Rect::from_min_size(left + Vec2::new(0.0, 87.0), Vec2::new(rect.width() - 28.0, 4.0));
        p.rect_filled(track, 2.0, BORDER);
        let mut fill = track;
        fill.set_width(track.width() * (pct / 100.0).clamp(0.0, 1.0) as f32);
        p.rect_filled(fill, 2.0, color);
    }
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

#[cfg(test)]
mod tests {
    #[test]
    fn test_icons_match_firmware() {
        let brands = super::parse_brands(include_str!("../../src/macro_icons.cpp"));
        assert_eq!(brands.len(), super::MACRO_ICON_NAMES.len(), "preset count drifted from MACRO_ICON_NAMES");
        assert_eq!(brands[10], 0x5865F2, "discord brand color");

        let sheet = super::icon_sheet();
        let cells = (brands.len() + super::SCREEN_NAMES.len()) as u32;
        assert_eq!(sheet.width(), super::SHEET_COLS * super::SHEET_CELL);
        assert_eq!(sheet.height(), cells.div_ceil(super::SHEET_COLS) * super::SHEET_CELL, "re-run gen_macro_icons.py");
        for i in 0..cells {
            let (x, y) = (i % super::SHEET_COLS * super::SHEET_CELL, i / super::SHEET_COLS * super::SHEET_CELL);
            let cell = image::imageops::crop_imm(&sheet, x, y, super::SHEET_CELL, super::SHEET_CELL).to_image();
            assert!(cell.pixels().any(|p| p.0[0] > 200), "icon {i} is empty");
        }
    }
}
