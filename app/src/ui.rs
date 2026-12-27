//! Native dark egui Control Center v3:
//! - Status & Live Metrics + dedicated sidebar tabs (Overview, Display, Macros, Tickers, Valorant, Discord)
//! - Full Display settings (Location/Weather, Brightness/Night Clock, Rotation 0-270, Themes/Palette, Screens order)
//! - Macro Pad (6 slots + custom 32x32 RGB565 icon upload over binary WS) & Tickers (4 slots)
//! - VALORANT Stats config (Riot ID & HenrikDev key kept strictly on PC, pushed over WS)
//! - Step-by-step Board Pairing

use std::sync::mpsc::{self, Receiver, TryRecvError};
#[cfg(windows)]
use std::sync::Arc;
use std::time::{Duration, Instant};

use eframe::egui::{self, Color32, CornerRadius, FontDefinitions, FontFamily, Frame, Margin, RichText, Stroke, Vec2, ViewportCommand};
#[cfg(windows)]
use eframe::egui::FontData;

use crate::protocol_gen::BoardSettings;
use crate::feeds::{valid_ticker, FeedClient, GeoHit, CRYPTO_MAP};
use crate::macros::valid_action;
use crate::board::{discover_boards, BoardClient, BoardError, DiscoveredBoard};
use crate::config::{log_path, APP_NAME, APP_VERSION, SLIDE_SECS};
use crate::i18n::{current_lang, loc, set_lang, tr, tr_fmt, Lang};
use crate::icon::render_rgba;
use crate::ipc::{DaemonEvent, IpcClient, UiCmd, UiSnapshot};
use crate::media::encode_album_art;
use crate::updater::{is_newer, UpdateOp};
use crate::utils::{format_game, format_status, normalize_host, open_board_panel, open_folder, open_url_safe, pc_hostname, PIN_LENGTH};

// Neutral surfaces, one accent. Every text color is >= 4.5:1 on every surface it is used on.
const SIDE: Color32 = Color32::from_rgb(0x0c, 0x0d, 0x10);
const BG: Color32 = Color32::from_rgb(0x11, 0x12, 0x16);
const CARD: Color32 = Color32::from_rgb(0x19, 0x1a, 0x20);
const ELEV: Color32 = Color32::from_rgb(0x23, 0x25, 0x2d);
const BORDER: Color32 = Color32::from_rgb(0x2c, 0x2e, 0x38);
/// Edge of inputs: 3:1 against the card, so a field is visible before it is focused.
const EDGE: Color32 = Color32::from_rgb(0x68, 0x6c, 0x7c);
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
const ECOFLOW_PORTAL: &str = "https://developer-eu.ecoflow.com/";
const DISCORD_PORTAL: &str = "https://discord.com/developers/applications";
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
    ("EcoFlow", "EcoFlow"),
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
    Ecoflow,
    Updates,
}

#[derive(Clone, Copy)]
enum Guide {
    Henrik,
    Discord,
    Ecoflow,
}

enum PairOpMsg {
    CodeShown(Result<(), String>),
    Paired(Result<(String, String, String), String>),
}

pub fn run_ui_process(port: u16, token: String, start_pairing: bool) -> Result<(), String> {
    let (ipc, initial, rx) = IpcClient::connect(port, &token)?;
    set_lang(&initial.lang);

    let icon_rgba = render_rgba(64, None);
    let viewport = egui::ViewportBuilder::default()
        .with_title(APP_NAME)
        .with_inner_size([900.0, 680.0])
        .with_min_inner_size([720.0, 520.0])
        .with_visible(true)
        .with_icon(egui::IconData { rgba: icon_rgba, width: 64, height: 64 });

    eframe::run_native(
        APP_NAME,
        eframe::NativeOptions { viewport, ..Default::default() },
        Box::new(move |cc| {
            setup_fonts_and_style(&cc.egui_ctx);
            cc.egui_ctx.send_viewport_cmd(ViewportCommand::SetTheme(egui::SystemTheme::Dark)); // title bar
            Ok(Box::new(ControlCenterApp::new(cc, ipc, initial, rx, start_pairing)))
        }),
    )
    .map_err(|e| e.to_string())
}

/// Runs `job` on its own thread and repaints when the result is ready.
fn background<T: Send + 'static>(ctx: &egui::Context, job: impl FnOnce() -> T + Send + 'static) -> Receiver<T> {
    let (tx, rx) = mpsc::channel();
    let ctx = ctx.clone();
    std::thread::spawn(move || {
        let _ = tx.send(job());
        ctx.request_repaint();
    });
    rx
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
        (&mut w.inactive, ELEV, EDGE),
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

struct ControlCenterApp {
    ipc: IpcClient,
    rx: Receiver<DaemonEvent>,
    snap: UiSnapshot,
    logo_tex: egui::TextureHandle,

    mode: ViewMode,
    tab: Tab,
    sel_macro: usize,
    sel_ticker: usize,
    quitting: bool,

    // Draft board settings synced via daemon over WebSocket
    draft: BoardSettings,
    draft_rev: u64,
    last_rejects: u64,
    draft_dirty: bool,
    pick_icon: Option<usize>,
    quit_asked: bool,
    close_asked: bool,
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
    show_val_key: bool,
    guide: Option<Guide>,
    slide_secs: i64,
    /// Set by a failed submit: from then on missing fields are marked until they are filled.
    val_tried: bool,
    dc_tried: bool,
    dc_id: String,
    dc_secret: String,
    show_dc_secret: bool,
    eco_access: String,
    eco_secret: String,
    eco_sn: String,
    show_eco_keys: bool,
    eco_tried: bool,

    // Pairing state (separate channels so scan & connect never lock each other out)
    scanning: bool,
    scan_rx: Option<Receiver<Vec<DiscoveredBoard>>>,
    boards: Vec<DiscoveredBoard>,
    pair_ip: String,
    pair_pin: String,
    focus_pin: bool,
    pair_autostart: bool,
    pair_msg: String,
    pair_err: bool,
    pair_busy: bool,
    pair_rx: Option<Receiver<PairOpMsg>>,
    last_preview: Option<Instant>,
}

impl ControlCenterApp {
    fn new(
        cc: &eframe::CreationContext<'_>,
        ipc: IpcClient,
        initial: UiSnapshot,
        rx: Receiver<DaemonEvent>,
        start_pairing: bool,
    ) -> Self {
        let logo_tex = load_logo(&cc.egui_ctx);
        let ctx_c = cc.egui_ctx.clone();
        ipc.set_on_event(move || ctx_c.request_repaint());

        let mode = if start_pairing || !initial.paired { ViewMode::Pairing } else { ViewMode::Dashboard };
        let (draft, draft_rev) = match initial.agent.settings.clone() {
            Some(bs) => (bs, initial.agent.settings_rev),
            None => (BoardSettings::default(), 0),
        };
        let (macro_icons, screen_icons) = load_icons(&cc.egui_ctx);
        let slide_secs = initial.slide_secs;

        let mut app = Self {
            ipc,
            rx,
            riot_region: initial.riot_region.clone(),
            riot_name: initial.riot_name.clone(),
            riot_tag: initial.riot_tag.clone(),
            dc_id: initial.discord_id.clone(),
            dc_secret: initial.discord_secret.clone(),
            show_dc_secret: false,
            eco_access: String::new(),
            eco_secret: String::new(),
            eco_sn: initial.eco_sn.clone(),
            show_eco_keys: false,
            eco_tried: false,
            pair_ip: initial.agent.ip.clone(),
            last_rejects: initial.agent.settings_rejects,
            snap: initial,
            logo_tex,
            mode,
            tab: Tab::Overview,
            sel_macro: 0,
            sel_ticker: 0,
            quitting: false,
            draft,
            draft_rev,
            draft_dirty: false,
            pick_icon: None,
            quit_asked: false,
            close_asked: false,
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
            henrik_key_input: String::new(),
            show_val_key: false,
            guide: None,
            slide_secs,
            val_tried: false,
            dc_tried: false,
            scanning: false,
            scan_rx: None,
            boards: Vec::new(),
            pair_pin: String::new(),
            focus_pin: false,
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
        self.scan_rx = Some(background(ctx, discover_boards));
    }

    fn open_pairing(&mut self, ctx: &egui::Context) {
        self.pair_ip = self.snap.agent.ip.clone();
        self.mode = ViewMode::Pairing;
        self.start_scan(ctx);
    }

    fn pair_fail(&mut self, msg: impl Into<String>) {
        self.pair_msg = msg.into();
        self.pair_err = true;
    }

    /// Checks the address, then runs one request to the board in the background.
    fn start_pair_op(&mut self, ctx: &egui::Context, op: impl FnOnce(String) -> PairOpMsg + Send + 'static) {
        let host = normalize_host(&self.pair_ip);
        if host.is_empty() {
            return self.pair_fail(tr_fmt("d_unreach", &[("{ip}", self.pair_ip.trim())]));
        }
        self.pair_ip = host.clone();
        self.pair_busy = true;
        self.pair_err = false;
        self.pair_rx = Some(background(ctx, move || op(host)));
    }

    fn start_show_code(&mut self, ctx: &egui::Context) {
        if self.pair_busy {
            return;
        }
        self.start_pair_op(ctx, |host| {
            PairOpMsg::CodeShown(BoardClient::new(&host).and_then(|b| b.pair_start().map(|_| ())).map_err(|e| match e {
                BoardError::RateLimited => tr("d_cooldown").into(),
                _ => tr_fmt("d_unreach", &[("{ip}", &host)]),
            }))
        });
    }

    fn start_pair(&mut self, ctx: &egui::Context) {
        if self.pair_busy {
            return;
        }
        let pin = self.pair_pin.trim().to_string();
        if pin.len() != PIN_LENGTH || !pin.bytes().all(|c| c.is_ascii_digit()) {
            return self.pair_fail(tr("d_nocode"));
        }
        self.start_pair_op(ctx, move |host| {
            let res = BoardClient::new(&host).and_then(|b| b.pair(&pin, &pc_hostname()));
            PairOpMsg::Paired(match res {
                Ok(data) => {
                    let s = |k: &str| data[k].as_str().unwrap_or("").to_string();
                    Ok((host, s("token"), s("id")))
                }
                Err(BoardError::PairRejected(r)) => Err(tr(if r == "no_code" { "d_expired" } else { "d_wrong" }).into()),
                Err(_) => Err(tr_fmt("d_unreach", &[("{ip}", &host)])),
            })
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
                        self.focus_pin = true;
                    }
                    PairOpMsg::CodeShown(Err(e)) | PairOpMsg::Paired(Err(e)) => self.pair_fail(e),
                    PairOpMsg::Paired(Ok((ip, token, id))) => {
                        if cfg!(windows) {
                            let _ = self.ipc.send(UiCmd::SetAutostart(self.pair_autostart));
                        }
                        let _ = self.ipc.send(UiCmd::SetBoard { ip, token, id });
                        self.pair_pin.clear();
                        self.pair_msg.clear();
                        self.mode = ViewMode::Dashboard;
                        self.tab = Tab::Overview;
                    }
                }
            }
        }
    }

    fn drain_ipc_events(&mut self, ctx: &egui::Context) {
        loop {
            match self.rx.try_recv() {
                Ok(DaemonEvent::State(s)) => {
                    if s.lang != self.snap.lang {
                        set_lang(&s.lang);
                    }
                    // The app fills the number in by itself when it finds the station.
                    if self.eco_sn == self.snap.eco_sn {
                        self.eco_sn = s.eco_sn.clone();
                    }
                    self.snap = *s;
                    if self.snap.agent.settings_rejects != self.last_rejects {
                        self.last_rejects = self.snap.agent.settings_rejects;
                        self.draft_dirty = true;
                        self.toast_err(tr("save_reject"));
                    }
                    self.sync_draft_from_board();
                }
                Ok(DaemonEvent::Focus { pairing }) => {
                    if pairing || !self.snap.paired {
                        self.open_pairing(ctx);
                    } else {
                        self.mode = ViewMode::Dashboard;
                    }
                    ctx.send_viewport_cmd(ViewportCommand::Minimized(false));
                    ctx.send_viewport_cmd(ViewportCommand::Focus);
                }
                Ok(DaemonEvent::SettingsPushed { ok }) => {
                    if ok {
                        self.draft_dirty = false;
                        self.quit_asked = false;
                        self.close_asked = false;
                        self.toast(tr("save_ok"));
                    } else {
                        self.toast_err(tr("save_offline"));
                    }
                }
                Ok(DaemonEvent::QuitRequested) => {
                    if self.draft_dirty && !self.quit_asked {
                        self.quit_asked = true;
                        self.mode = ViewMode::Dashboard;
                        ctx.send_viewport_cmd(ViewportCommand::Minimized(false));
                        ctx.send_viewport_cmd(ViewportCommand::Focus);
                    } else {
                        let _ = self.ipc.send(UiCmd::QuitDaemon);
                        self.quitting = true;
                        ctx.send_viewport_cmd(ViewportCommand::Close);
                    }
                }
                Err(TryRecvError::Empty) => break,
                Err(TryRecvError::Disconnected) => {
                    self.quitting = true;
                    ctx.send_viewport_cmd(ViewportCommand::Close);
                    break;
                }
            }
        }
    }

    fn sync_draft_from_board(&mut self) {
        if let Some(ref bs) = self.snap.agent.settings {
            if self.snap.agent.settings_rev != self.draft_rev && !self.draft_dirty {
                self.draft = bs.clone();
                self.draft_rev = self.snap.agent.settings_rev;
                self.city_dirty = false;
            }
        }
    }

    fn send_preview_throttled(&mut self) {
        let now = Instant::now();
        if self.last_preview.is_none_or(|t| now.duration_since(t) >= Duration::from_millis(140)) {
            self.last_preview = Some(now);
            let _ = self.ipc.send(UiCmd::PushSettings { settings: Box::new(self.draft.clone()), preview: true, notify: false });
        }
    }

    fn start_geocode(&mut self, ctx: &egui::Context, then_save: bool) {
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
        self.geo_rx = Some(background(ctx, move || FeedClient::new().geocode(&city, lang)));
    }

    fn poll_geocode(&mut self) {
        let Some(res) = self.geo_rx.as_ref().and_then(|rx| rx.try_recv().ok()) else { return };
        self.geo_rx = None;
        match res {
            Ok(Some(g)) => {
                self.draft.city = g.name.clone();
                self.draft.lat = g.lat as f32;
                self.draft.lon = g.lon as f32;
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
    fn save_board(&mut self, ctx: &egui::Context) {
        // The board rejects the whole set for one bad value, so stop here and show which one it is.
        let bad_macro = self.draft.macros.iter().position(|m| !valid_action(&m.action));
        if let Some(i) = bad_macro {
            self.sel_macro = i;
            self.tab = Tab::Macros;
        } else if !self.draft.tickers.iter().all(|t| valid_ticker(t)) {
            self.tab = Tab::Tickers;
        }
        if bad_macro.is_some() || !self.draft.tickers.iter().all(|t| valid_ticker(t)) {
            return self.toast_err(tr("save_fix"));
        }
        if self.city_dirty {
            self.start_geocode(ctx, true);
            if self.geo_err {
                self.tab = Tab::Display;
            }
        } else {
            self.commit_board_settings();
        }
    }

    fn discard_draft(&mut self, snap: &UiSnapshot) {
        if let Some(ref bs) = snap.agent.settings {
            self.draft = bs.clone();
            self.draft_rev = snap.agent.settings_rev;
        }
        self.draft_dirty = false;
        self.city_dirty = false;
        self.quit_asked = false;
        self.close_asked = false;
        self.geo_info.clear();
        // Undo any live brightness preview still shown on the board.
        let _ = self.ipc.send(UiCmd::PushSettings { settings: Box::new(self.draft.clone()), preview: true, notify: false });
    }

    fn render_save_bar(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        let busy = self.geo_rx.is_some();
        ui.horizontal(|ui| {
            draw_dot(ui, AMBER);
            let msg_key = if self.quit_asked {
                "save_quit"
            } else if self.close_asked {
                "save_close"
            } else {
                "save_dirty"
            };
            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                group(ui, |ui| {
                    if busy {
                        ui.spinner();
                    }
                    ui.add_enabled_ui(!busy, |ui| {
                        if confirm_btn(ui, "discard", tr("save_discard")) {
                            self.discard_draft(snap);
                        }
                        if primary_btn(ui, tr("save_btn")).clicked() {
                            self.save_board(ui.ctx());
                        }
                    });
                });
                ui.with_layout(egui::Layout::left_to_right(egui::Align::Center), |ui| {
                    ui.add(egui::Label::new(RichText::new(tr(msg_key)).size(13.5).color(TEXT)).wrap());
                });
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
            .map(|b| u16::from_le_bytes([b[0], b[1]]))
            .flat_map(|v| [(v >> 11 << 3) as u8, (v >> 5 << 2) as u8, (v << 3) as u8])
            .collect();
        let img = egui::ColorImage::from_rgb([32, 32], &px);
        self.own_icons[i] = Some(ctx.load_texture(format!("own_ico_{i}"), img, egui::TextureOptions::LINEAR));
        self.ipc.push_macro_icon(i as u8, Some(&rgb565));
        self.toast(tr_fmt("ico_ok", &[("{n}", &(i + 1).to_string())]));
    }

    fn commit_board_settings(&mut self) {
        // Board UI language always follows the app's language switch.
        self.draft.lang = u8::from(current_lang() == Lang::Uk);
        if !self.ipc.send(UiCmd::PushSettings { settings: Box::new(self.draft.clone()), preview: false, notify: true }) {
            self.toast_err(tr("save_offline"));
        }
    }

    fn lang_switch(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        let cur = if current_lang() == Lang::Uk { 0 } else { 1 };
        let Some(i) = segmented(ui, "lang", &["UA", "EN"], Some(cur)) else { return };
        let code = ["uk", "en"][i];
        set_lang(code);
        let _ = self.ipc.send(UiCmd::SetLang(code.into()));
        self.draft.lang = u8::from(code == "uk");
        // Push only the language on top of the board's saved settings without notifying so unsaved drafts stay drafts.
        if let Some(mut bs) = snap.agent.settings.clone() {
            bs.lang = u8::from(code == "uk");
            let _ = self.ipc.send(UiCmd::PushSettings { settings: Box::new(bs), preview: false, notify: false });
        }
    }

    fn render_brand(&self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        ui.horizontal(|ui| {
            ui.image((self.logo_tex.id(), Vec2::splat(LOGO)));
            ui.vertical(|ui| {
                ui.spacing_mut().item_spacing.y = 1.0;
                ui.label(RichText::new(APP_NAME).font(semi(13.5)).color(TEXT));
                let resp = ui.label(RichText::new(format!("v{APP_VERSION}")).size(12.0).color(MUTED));
                if !snap.agent.fw.is_empty() {
                    resp.on_hover_text(tr_fmt("fw_ver", &[("{v}", snap.agent.fw.trim_start_matches('v'))]));
                }
            });
        });
    }

    fn render_sidebar(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        self.render_brand(ui, snap);
        ui.add_space(18.0);
        ui.spacing_mut().item_spacing.y = 4.0;

        let saved = snap.agent.settings.as_ref();
        let dirty_display = self.draft_dirty
            && saved.is_some_and(|s| {
                self.city_dirty
                    || self.draft.city != s.city
                    || self.draft.lat.to_bits() != s.lat.to_bits()
                    || self.draft.lon.to_bits() != s.lon.to_bits()
                    || self.draft.tz != s.tz
                    || self.draft.brightness != s.brightness
                    || self.draft.night_brightness != s.night_brightness
                    || self.draft.autodim != s.autodim
                    || self.draft.night_clock != s.night_clock
                    || self.draft.pc_off_clock != s.pc_off_clock
                    || self.draft.rotation != s.rotation
                    || self.draft.theme != s.theme
                    || self.draft.custom_colors != s.custom_colors
                    || self.draft.screens != s.screens
            });
        let dirty_macros = self.draft_dirty && saved.is_some_and(|s| self.draft.macros != s.macros);
        let dirty_tickers = self.draft_dirty && saved.is_some_and(|s| self.draft.tickers != s.tickers);
        let dirty_val = self.draft_dirty && saved.is_some_and(|s| self.draft.autoswitch != s.autoswitch || self.draft.enemy_stats != s.enemy_stats);

        let core_items = [
            (Tab::Overview, self.macro_icons.get(34).map(|t| t.0.id()), tr("tab_status"), None),
            (Tab::Display, self.screen_icons.get(1).map(|t| t.id()), tr("tab_display"), dirty_display.then_some(AMBER)),
            (Tab::Macros, self.screen_icons.get(5).map(|t| t.id()), tr("sec_macros"), dirty_macros.then_some(AMBER)),
            (Tab::Tickers, self.screen_icons.get(6).map(|t| t.id()), tr("sec_tickers"), dirty_tickers.then_some(AMBER)),
        ];
        for (tab, icon, label, badge) in core_items {
            if nav_item(ui, icon, label, self.tab == tab, badge).clicked() {
                self.tab = tab;
            }
        }

        ui.add_space(10.0);
        let (_, line_rect) = ui.allocate_space(Vec2::new(ui.available_width(), 1.0));
        ui.painter().hline(line_rect.x_range(), line_rect.center().y, Stroke::new(1.0, BORDER));
        ui.add_space(8.0);
        ui.horizontal(|ui| {
            ui.add_space(10.0);
            ui.label(RichText::new(tr("nav_integrations")).font(semi(10.5)).color(MUTED));
        });
        ui.add_space(2.0);

        let val_badge = if matches!(snap.agent.game_kind.as_str(), "match" | "pregame") {
            Some(GREEN)
        } else if dirty_val {
            Some(AMBER)
        } else {
            None
        };
        let dc_badge = match snap.agent.discord.status.as_str() {
            "ok" => Some(GREEN),
            "error" => Some(RED),
            "need_auth" | "authorizing" => Some(AMBER),
            _ => None,
        };
        let eco = &snap.agent.ecoflow;
        let eco_badge = match (snap.has_eco_keys && snap.agent.status == "connected", eco.error.is_empty(), &eco.reading) {
            (false, ..) => None,
            (_, false, _) => Some(RED),
            (_, _, Some(_)) => Some(if eco.online { GREEN } else { AMBER }),
            _ => None,
        };
        for (tab, icon, label, badge) in [
            (Tab::Valorant, self.screen_icons.get(2).map(|t| t.id()), "Valorant", val_badge),
            (Tab::Discord, self.macro_icons.get(10).map(|t| t.0.id()), "Discord", dc_badge),
            (Tab::Ecoflow, self.screen_icons.get(8).map(|t| t.id()), "EcoFlow", eco_badge),
        ] {
            if nav_item(ui, icon, label, self.tab == tab, badge).clicked() {
                self.tab = tab;
            }
        }

        ui.add_space(10.0);
        let (_, line_rect) = ui.allocate_space(Vec2::new(ui.available_width(), 1.0));
        ui.painter().hline(line_rect.x_range(), line_rect.center().y, Stroke::new(1.0, BORDER));
        ui.add_space(6.0);
        let upd_badge = updates_badge(snap);
        if nav_item(ui, self.macro_icons.get(8).map(|t| t.0.id()), tr("tab_updates"), self.tab == Tab::Updates, upd_badge).clicked() {
            self.tab = Tab::Updates;
        }

        ui.with_layout(egui::Layout::bottom_up(egui::Align::Min), |ui| {
            self.lang_switch(ui, snap);
            ui.add_space(10.0);
            let full = format_status(&snap.agent.status, &snap.agent.ip);
            let short = full.split(" · ").next().unwrap_or("").to_string();
            let has_ip = !snap.agent.ip.is_empty();
            let pill_h = if has_ip { 44.0 } else { 30.0 };
            let (rect, resp) = ui.allocate_exact_size(Vec2::new(ui.available_width(), pill_h), egui::Sense::click());
            let hover = ui.ctx().animate_bool(resp.id, resp.hovered());
            ui.painter().rect_filled(rect, CornerRadius::same(8), Color32::TRANSPARENT.lerp_to_gamma(ELEV, hover));
            ui.painter().circle_filled(rect.left_center() + Vec2::new(14.0, if has_ip { -7.0 } else { 0.0 }), 4.0, status_color(&snap.agent.status));
            let text_x = rect.left() + 26.0;
            let text_y = rect.center().y + if has_ip { -7.0 } else { 0.0 };
            let mut job = egui::text::LayoutJob::simple_singleline(short, egui::FontId::proportional(12.5), SUB);
            job.wrap = egui::text::TextWrapping::truncate_at_width((rect.width() - 34.0).max(40.0));
            let g = ui.fonts(|f| f.layout_job(job));
            ui.painter().galley(egui::pos2(text_x, text_y - g.size().y / 2.0), g, SUB);
            if has_ip {
                ui.painter().text(
                    egui::pos2(text_x, rect.center().y + 9.0),
                    egui::Align2::LEFT_CENTER,
                    &snap.agent.ip,
                    egui::FontId::monospace(11.5),
                    MUTED,
                );
            }
            pointer(ui, &resp);
            if resp.on_hover_text(full).clicked() {
                self.tab = Tab::Overview;
            }
        });
    }

    fn render_overview(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot, ctx: &egui::Context) {
        page_title(ui, tr("tab_status"), tr("sub_status"));

        card(ui, None, |ui| {
            let base_sub = if snap.agent.status == "connected" { tr("st_sub_ok") } else { tr("st_sub_wait") };
            let sub = if snap.agent.fw.is_empty() {
                base_sub.to_string()
            } else {
                format!("{base_sub} · v{}", snap.agent.fw.trim_start_matches('v'))
            };
            lead_row(ui, RowLead::Dot(status_color(&snap.agent.status)), &format_status(&snap.agent.status, &snap.agent.ip), TEXT, Some((&sub, SUB)), |ui| {
                group(ui, |ui| {
                    if !snap.agent.ip.is_empty() && btn(ui, tr("btn_web")).clicked() {
                        open_board_panel(&snap.agent.ip);
                    }
                    if btn(ui, tr("btn_switch")).clicked() {
                        self.open_pairing(ctx);
                    }
                });
            });
        });

        let t = &snap.agent.telemetry;
        let temp = |v: f64, approx: bool| if v > 0.0 { format!("{}{v:.0} °C", if approx { "~" } else { "" }) } else { "—".into() };
        section(ui, tr("sec_telemetry"));
        ui.columns(4, |c| {
            stat_tile(&mut c[0], "CPU", &format!("{:.0}%", t.cpu), &temp(t.cpu_t, t.cpu_t_approx == Some(true)), Some((t.cpu, CPU_COL)));
            let gpu = if t.gpu >= 0.0 { format!("{:.0}%", t.gpu) } else { "—".into() };
            stat_tile(&mut c[1], "GPU", &gpu, &temp(t.gpu_t, false), Some((t.gpu.max(0.0), GPU_COL)));
            let gb = if t.ram_gb.is_empty() { "—".into() } else { format!("{} GB", t.ram_gb) };
            stat_tile(&mut c[2], "RAM", &format!("{:.0}%", t.ram), &gb, Some((t.ram, RAM_COL)));
            stat_tile(&mut c[3], tr("net"), &format!("↓ {}", fmt_rate(t.net_down)), &format!("↑ {}", fmt_rate(t.net_up)), None);
        });
        ui.add_space(GAP);

        card(ui, Some(tr("sec_actions")), |ui| {
            let online = snap.agent.status == "connected";
            let hint = |key| if online { (tr(key), SUB) } else { (tr("act_offline"), AMBER) };
            row(ui, tr("act_feeds"), Some(hint("act_feeds_hint")), |ui| {
                ui.add_enabled_ui(online, |ui| if btn(ui, tr("btn_feeds")).clicked() {
                    let _ = self.ipc.send(UiCmd::RefreshAllFeeds);
                    self.toast(tr("feeds_ok"));
                });
            });
            row(ui, tr("act_cal"), Some(hint("act_cal_hint")), |ui| {
                ui.add_enabled_ui(online, |ui| if btn(ui, tr("btn_cal")).clicked() {
                    let _ = self.ipc.send(UiCmd::TriggerTouchCal);
                    self.toast(tr("cal_ok"));
                });
            });
        });

        card(ui, Some(tr("sec_app")), |ui| {
            if cfg!(windows) {
                row(ui, tr("m_autostart"), None, |ui| {
                    let mut auto = snap.autostart;
                    if toggle(ui, &mut auto).changed() {
                        let _ = self.ipc.send(UiCmd::SetAutostart(auto));
                    }
                });
            }
            row(ui, tr("act_tray"), Some((tr("act_tray_hint"), SUB)), |ui| {
                if btn(ui, tr("btn_hide")).clicked() {
                    ctx.send_viewport_cmd(ViewportCommand::Close);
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
    fn need_display(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) -> bool {
        if snap.agent.settings.is_some() {
            return false;
        }
        // A paired display reconnects by itself; pairing again is only for another one.
        let hint = if snap.paired { tr("need_power") } else { tr("need_display") };
        card(ui, None, |ui| {
            row(ui, &format_status(&snap.agent.status, &snap.agent.ip), Some((hint, SUB)), |ui| {
                let clicked = if snap.paired { btn(ui, tr("btn_switch")) } else { primary_btn(ui, tr("btn_pair")) }.clicked();
                if clicked {
                    self.open_pairing(ui.ctx());
                }
            });
        });
        true
    }

    fn render_display(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        page_title(ui, tr("tab_display"), tr("sub_display"));
        if self.need_display(ui, snap) {
            return;
        }

        card(ui, Some(tr("sec_location")), |ui| {
            let info = self.geo_info.clone();
            let hint = if info.is_empty() { (tr("geo_about"), SUB) } else { (info.as_str(), if self.geo_err { RED } else { SUB }) };
            row(ui, tr("geo_city"), Some(hint), |ui| {
                group(ui, |ui| {
                    let busy = self.geo_rx.is_some();
                    let resp = ui.add_enabled_ui(!busy, |ui| add_field(ui, field(&mut self.draft.city, 170.0).hint_text(RichText::new(tr("geo_hint")).color(MUTED)), self.geo_err)).inner;
                    if resp.changed() {
                        self.draft_dirty = true;
                        self.city_dirty = true;
                        self.geo_info.clear();
                    }
                    let enter = resp.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter));
                    let find = if busy {
                        ui.spinner();
                        false
                    } else {
                        btn(ui, tr("geo_find")).clicked()
                    };
                    if find || (enter && !busy) {
                        self.start_geocode(ui.ctx(), false);
                    }
                });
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
                let colors = THEME_COLORS.get(i).unwrap_or(&self.draft.custom_colors).map(rgb);
                if theme_tile(ui, loc(THEME_NAMES[i]), colors, self.draft.theme as usize == i).clicked() {
                    self.draft.theme = i as u8;
                    self.draft_dirty = true;
                }
            }
        });
        ui.add_space(GAP);

        card(ui, None, |ui| {
            if self.draft.theme == 4 {
                for (i, &label) in COLOR_LABELS.iter().take(5).enumerate() {
                    row(ui, loc(label), None, |ui| {
                        group(ui, |ui| {
                            ui.label(RichText::new(format!("#{:06X}", self.draft.custom_colors[i] & 0xFFFFFF)).monospace().size(12.5).color(SUB));
                            let mut c = rgb(self.draft.custom_colors[i]);
                            if ui.color_edit_button_srgba(&mut c).changed() {
                                self.draft.custom_colors[i] = u32::from_be_bytes([0, c.r(), c.g(), c.b()]);
                                self.draft_dirty = true;
                            }
                        });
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
                let is_on = self.draft.screens[i].on;
                let lead = match self.screen_icons.get(id) {
                    Some(t) => RowLead::Icon(t.id(), if is_on { SUB } else { MUTED.linear_multiply(0.45) }),
                    None => RowLead::None,
                };
                lead_row(ui, lead, name, if is_on { TEXT } else { MUTED }, None, |ui| {
                    group(ui, |ui| {
                        for (to, glyph, tip) in [(i.wrapping_sub(1), "↑", "move_up"), (i + 1, "↓", "move_down")] {
                            let r = ui.add_enabled(to < len, egui::Button::new(glyph).min_size(Vec2::splat(28.0)));
                            if to < len && r.hovered() {
                                ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand);
                            }
                            if r.on_hover_text(tr(tip)).clicked() {
                                swap = Some((i, to));
                            }
                        }
                        ui.add_space(8.0);
                        let on = &mut self.draft.screens[i].on;
                        // The board needs at least one screen.
                        let can_toggle = !*on || on_count > 1;
                        self.draft_dirty |= ui.add_enabled_ui(can_toggle, |ui| toggle(ui, on).changed()).inner;
                    });
                });
            }
            if let Some((a, b)) = swap {
                self.draft.screens.swap(a, b);
                self.draft_dirty = true;
            }
        });

        // Kept by the app, not by the board: applies at once, without the save bar.
        card(ui, None, |ui| {
            let old = !fw_at_least(&snap.agent.fw, 3, 1);
            let hint = if old { (tr("slide_old"), AMBER) } else { (tr("slide_hint"), SUB) };
            row(ui, tr("slide"), Some(hint), |ui| {
                let mut on = snap.slideshow;
                if toggle(ui, &mut on).changed() {
                    let _ = self.ipc.send(UiCmd::SetSlideshow { on, secs: self.slide_secs });
                }
            });
            if snap.slideshow {
                row(ui, tr("slide_time"), Some((tr("slide_time_hint"), SUB)), |ui| {
                    let edit = egui::DragValue::new(&mut self.slide_secs).range(SLIDE_SECS).suffix(tr("secs")).update_while_editing(false);
                    let r = ui.add_sized([84.0, 30.0], edit);
                    if r.drag_stopped() || (r.changed() && !r.dragged()) {
                        let _ = self.ipc.send(UiCmd::SetSlideshow { on: true, secs: self.slide_secs });
                    }
                });
            }
        });
    }

    fn render_macros(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        page_title(ui, tr("sec_macros"), tr("sub_macros"));
        if self.need_display(ui, snap) {
            return;
        }
        let n = self.draft.macros.len();
        for first in (0..n).step_by(3) {
            ui.columns(3, |cols| {
                for (k, ui) in cols.iter_mut().enumerate().take(n - first) {
                    let i = first + k;
                    let bad = !valid_action(&self.draft.macros[i].action);
                    let active = self.sel_macro == i;
                    let (rect, resp) = tile_ex(ui, 92.0, active, bad);
                    ui.painter().text(
                        rect.min + Vec2::new(10.0, 12.0),
                        egui::Align2::LEFT_CENTER,
                        format!("{}", i + 1),
                        semi(11.0),
                        if active { ACCENT } else { MUTED },
                    );
                    if bad {
                        ui.painter().circle_filled(rect.right_top() + Vec2::new(-12.0, 12.0), 4.0, RED);
                    } else if self.draft.macros[i].toggle {
                        let pill = egui::Rect::from_center_size(rect.right_top() + Vec2::new(-16.0, 12.0), Vec2::new(16.0, 9.0));
                        ui.painter().rect(pill, CornerRadius::same(5), ACCENT.linear_multiply(0.35), Stroke::new(1.0, ACCENT), egui::StrokeKind::Inside);
                        ui.painter().circle_filled(egui::pos2(pill.right() - 4.5, pill.center().y), 2.5, ACCENT);
                    }
                    let name = action_name(&self.draft.macros[i].action);
                    let icon = egui::Rect::from_center_size(rect.center_top() + Vec2::new(0.0, 34.0), Vec2::splat(40.0));
                    self.paint_macro(ui, icon, i);
                    let mut job = egui::text::LayoutJob::simple_singleline(name, egui::FontId::proportional(12.5), TEXT);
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
                let cmd_ok = valid_action(&self.draft.macros[i].action);
                row(ui, tr("mac_cmd"), Some(if cmd_ok { (tr("mac_cmd_hint"), SUB) } else { (tr("mac_cmd_bad"), RED) }), |ui| {
                    self.draft_dirty |= add_field(ui, field(&mut self.draft.macros[i].action, 200.0).font(egui::TextStyle::Monospace), !cmd_ok).changed();
                });
                row(ui, tr("mac_toggle"), Some((tr("mac_toggle_hint"), SUB)), |ui| {
                    self.draft_dirty |= toggle(ui, &mut self.draft.macros[i].toggle).changed();
                });
                let ico = (self.draft.macros[i].icon as usize).min(MACRO_ICON_NAMES.len() - 1);
                row(ui, tr("mac_icon"), None, |ui| {
                    group(ui, |ui| {
                        if let Some((tex, _)) = self.macro_icons.get(ico) {
                            ui.add(egui::Image::new((tex.id(), Vec2::splat(20.0))).tint(TEXT));
                        }
                        egui::ComboBox::from_id_salt("ico").width(196.0).height(280.0).selected_text(loc(MACRO_ICON_NAMES[ico])).show_ui(ui, |ui| {
                            egui::Grid::new("ico_grid").spacing([4.0, 4.0]).show(ui, |ui| {
                                for (k, &name) in MACRO_ICON_NAMES.iter().enumerate() {
                                    let (cell_r, resp) = ui.allocate_exact_size(Vec2::splat(34.0), egui::Sense::click());
                                    let selected = ico == k;
                                    let fill = if selected {
                                        SELECT
                                    } else if resp.hovered() {
                                        ELEV
                                    } else {
                                        CARD
                                    };
                                    let stroke = if selected { Stroke::new(2.0, ACCENT) } else { Stroke::new(1.0, BORDER) };
                                    ui.painter().rect(cell_r, CornerRadius::same(7), fill, stroke, egui::StrokeKind::Inside);
                                    if let Some((tex, brand)) = self.macro_icons.get(k) {
                                        let fg = if *brand != 0 {
                                            ui.painter().rect_filled(cell_r.shrink(5.0), CornerRadius::same(5), rgb(*brand));
                                            Color32::WHITE
                                        } else {
                                            TEXT
                                        };
                                        egui::Image::new((tex.id(), Vec2::splat(20.0)))
                                            .tint(fg)
                                            .paint_at(ui, egui::Rect::from_center_size(cell_r.center(), Vec2::splat(20.0)));
                                    }
                                    pointer(ui, &resp);
                                    if resp.on_hover_text(loc(name)).clicked() {
                                        self.draft.macros[i].icon = k as u8;
                                        self.draft_dirty = true;
                                        ui.close_menu();
                                    }
                                    if k % 7 == 6 {
                                        ui.end_row();
                                    }
                                }
                            });
                        });
                    });
                });
                if !self.draft.macros[i].has_icon && self.macro_icons.get(ico).is_some_and(|t| t.1 == 0) {
                    // Brand logos carry their own tile color on the board, so color only applies to plain icons.
                    row(ui, tr("mac_color"), None, |ui| {
                        group(ui, |ui| {
                            for (c, &col) in MACRO_COLORS.iter().enumerate() {
                                if swatch(ui, col, self.draft.macros[i].color as usize == c).on_hover_text(loc(MACRO_COLOR_NAMES[c])).clicked() {
                                    self.draft.macros[i].color = c as u8;
                                    self.draft_dirty = true;
                                }
                            }
                        });
                    });
                }
                let has = self.draft.macros[i].has_icon;
                row(ui, tr("mac_image"), Some((tr(if has { "mac_image_on" } else { "mac_image_hint" }), SUB)), |ui| {
                    group(ui, |ui| {
                        if has && confirm_btn(ui, "ico_clear", tr("ico_clear")) {
                            self.draft.macros[i].has_icon = false;
                            self.own_icons[i] = None;
                            self.ipc.push_macro_icon(i as u8, None);
                            self.toast(tr_fmt("ico_cleared", &[("{n}", &(i + 1).to_string())]));
                        }
                        if btn(ui, tr("ico_pick")).clicked() {
                            self.pick_icon = Some(i);
                        }
                    });
                });
            });
        });
    }

    fn render_tickers(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        page_title(ui, tr("sec_tickers"), tr("sub_tickers"));
        if self.need_display(ui, snap) {
            return;
        }
        card(ui, None, |ui| {
            for i in 0..self.draft.tickers.len() {
                let valid = valid_ticker(&self.draft.tickers[i]);
                let trim = self.draft.tickers[i].trim().to_string();
                let err = (!valid).then(|| (tr("tick_bad"), RED));
                let badge = if trim.is_empty() {
                    None
                } else if !valid {
                    Some((tr("tick_invalid"), RED))
                } else if CRYPTO_MAP.iter().any(|c| c.0 == trim) {
                    Some((tr("tick_crypto"), ACCENT))
                } else {
                    Some((tr("tick_fx"), GREEN))
                };
                let dot_col = if self.sel_ticker == i { ACCENT } else { BORDER };
                lead_row(ui, RowLead::Dot(dot_col), &tr_fmt("tick_slot", &[("{n}", &(i + 1).to_string())]), TEXT, err, |ui| {
                    group(ui, |ui| {
                        if let Some((tag, col)) = badge {
                            pill_badge(ui, tag, col);
                        }
                        let resp = add_field(ui, field(&mut self.draft.tickers[i], 150.0), !valid);
                        if resp.gained_focus() || resp.clicked() {
                            self.sel_ticker = i;
                        }
                        if resp.changed() {
                            self.draft.tickers[i] = self.draft.tickers[i].to_ascii_uppercase();
                            self.draft_dirty = true;
                        }
                    });
                });
            }
        });
        card(ui, Some(tr("tick_quick")), |ui| {
            ui.add_space(8.0);
            ui.label(RichText::new(tr("tick_quick_hint")).size(12.5).color(MUTED));
            ui.add_space(6.0);
            ui.horizontal_wrapped(|ui| {
                ui.spacing_mut().item_spacing = Vec2::new(6.0, 6.0);
                for sym in ["USD/UAH", "EUR/UAH", "EUR/USD", "GBP/USD", "PLN/UAH"]
                    .into_iter()
                    .chain(CRYPTO_MAP.iter().map(|c| c.0))
                {
                    let used = self.draft.tickers.iter().any(|t| t.trim().eq_ignore_ascii_case(sym));
                    let (fill, line, fg) = if used {
                        (SELECT, ACCENT, TEXT)
                    } else {
                        (ELEV, BORDER, SUB)
                    };
                    let btn_r = ui.add(
                        egui::Button::new(RichText::new(sym).size(12.0).color(fg))
                            .fill(fill)
                            .stroke(Stroke::new(1.0, line))
                            .corner_radius(CornerRadius::same(6))
                            .min_size(Vec2::new(0.0, 26.0)),
                    );
                    pointer(ui, &btn_r);
                    if btn_r.clicked() {
                        let slot = self.sel_ticker.min(self.draft.tickers.len() - 1);
                        self.draft.tickers[slot] = sym.to_string();
                        self.draft_dirty = true;
                        self.sel_ticker = (slot + 1) % self.draft.tickers.len();
                    }
                }
            });
            ui.add_space(8.0);
        });
    }

    fn render_valorant(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        page_title(ui, "Valorant", tr("sub_val"));
        card(ui, Some(tr("sec_val_acc")), |ui| {
            const REGIONS: [&str; 6] = ["eu", "na", "ap", "kr", "latam", "br"];
            row(ui, tr("val_region"), None, |ui| {
                let cur = REGIONS.iter().position(|r| *r == self.riot_region);
                if let Some(i) = segmented(ui, "region", &["EU", "NA", "AP", "KR", "LATAM", "BR"], cur) {
                    self.riot_region = REGIONS[i].into();
                }
            });
            let name_empty = self.riot_name.trim().is_empty();
            let tag_empty = self.riot_tag.trim().trim_start_matches('#').is_empty();
            let no_id = name_empty || tag_empty;
            let no_key = self.henrik_key_input.trim().is_empty() && !snap.has_henrik_key;
            let tried = self.val_tried;
            let err = |missing: bool, key| (tried && missing).then(|| (tr(key), RED));
            row(ui, "Riot ID", err(no_id, "val_no_id"), |ui| {
                group(ui, |ui| {
                    add_field(ui, field(&mut self.riot_name, 124.0).hint_text(RichText::new(tr("val_name")).color(MUTED)), tried && name_empty);
                    ui.label(RichText::new("#").color(MUTED));
                    add_field(ui, field(&mut self.riot_tag, 60.0).hint_text(RichText::new("TAG").color(MUTED)), tried && tag_empty);
                });
            });
            row(ui, tr("val_key"), err(no_key, "val_no_key"), |ui| {
                let hint = if !snap.has_henrik_key { "HDEV-xxxxxxxx-..." } else { tr("val_key_kept") };
                group(ui, |ui| {
                    add_field(
                        ui,
                        field(&mut self.henrik_key_input, 178.0).password(!self.show_val_key).hint_text(RichText::new(hint).color(MUTED)),
                        tried && no_key,
                    );
                    if btn(ui, tr(if self.show_val_key { "btn_hide_key" } else { "btn_show" })).clicked() {
                        self.show_val_key = !self.show_val_key;
                    }
                });
            });
            row(ui, "", None, |ui| {
                group(ui, |ui| {
                    if ui.add(egui::Link::new(RichText::new(tr("key_how")).color(ACCENT))).clicked() {
                        self.guide = Some(Guide::Henrik);
                    }
                    ui.add_space(8.0);
                    if snap.has_henrik_key && confirm_btn(ui, "key_clear", tr("val_key_clear")) {
                        let _ = self.ipc.send(UiCmd::ClearRiotKey);
                        self.toast(tr("val_key_cleared"));
                    }
                    if primary_btn(ui, tr("val_save")).clicked() {
                        self.val_tried = no_id || no_key;
                        if !self.val_tried {
                            let _ = self.ipc.send(UiCmd::SaveRiotConfig {
                                region: self.riot_region.clone(),
                                name: self.riot_name.trim().to_string(),
                                tag: self.riot_tag.trim().trim_start_matches('#').to_string(),
                                key: self.henrik_key_input.trim().to_string(),
                            });
                            self.henrik_key_input.clear();
                            self.toast(tr("val_saved"));
                        }
                    }
                });
            });
        });

        card(ui, Some(tr("sec_val_board")), |ui| {
            let game = format_game(&snap.agent.game_kind, snap.agent.game_score);
            let live_warn = snap.agent.live_enabled && !snap.agent.board_live_enabled;
            let hint = if live_warn { (tr("live_disabled_board"), AMBER) } else { (game.as_str(), SUB) };
            row(ui, tr("m_live"), Some(hint), |ui| {
                group(ui, |ui| {
                    if live_warn && ui.add(egui::Link::new(RichText::new(tr("go_display")).color(ACCENT))).clicked() {
                        self.tab = Tab::Display;
                    }
                    let mut live_on = snap.agent.live_enabled;
                    if toggle(ui, &mut live_on).changed() {
                        let _ = self.ipc.send(UiCmd::SetLiveEnabled(live_on));
                    }
                });
            });
            if snap.agent.settings.is_some() {
                row(ui, tr("val_auto"), Some((tr("val_auto_hint"), SUB)), |ui| {
                    self.draft_dirty |= toggle(ui, &mut self.draft.autoswitch).changed();
                });
                row(ui, tr("val_enemy"), Some((tr("val_enemy_hint"), SUB)), |ui| {
                    self.draft_dirty |= toggle(ui, &mut self.draft.enemy_stats).changed();
                });
            }
        });
    }

    /// Step-by-step help over the page: closes with Esc, the button or a click outside.
    fn render_guide(&mut self, ctx: &egui::Context) {
        let Some(guide) = self.guide else { return };
        let (title, url, steps) = match guide {
            Guide::Henrik => ("key_how", HENRIK_DASHBOARD, [("key_1", "key_1_hint"), ("key_2", "key_2_hint"), ("key_3", "key_3_hint"), ("key_4", "key_4_hint")]),
            Guide::Discord => ("dcg_how", DISCORD_PORTAL, [("dcg_1", "dcg_1_hint"), ("dcg_2", "dcg_2_hint"), ("dcg_3", "dcg_3_hint"), ("dcg_4", "dcg_4_hint")]),
            Guide::Ecoflow => ("ecg_how", ECOFLOW_PORTAL, [("ecg_1", "ecg_1_hint"), ("ecg_2", "ecg_2_hint"), ("ecg_3", "ecg_3_hint"), ("ecg_4", "ecg_4_hint")]),
        };
        let frame = Frame::window(&ctx.style()).fill(BG).inner_margin(Margin::same(16));
        let modal = egui::Modal::new("guide".into()).frame(frame).show(ctx, |ui| {
            ui.set_width(500.0);
            section(ui, tr(title));
            card(ui, None, |ui| {
                for (i, (step, hint)) in steps.into_iter().enumerate() {
                    row(ui, tr(step), Some((tr(hint), SUB)), |ui| {
                        if i == 0 && primary_btn(ui, tr("key_1_btn")).clicked() {
                            open_url_safe(url);
                        }
                    });
                }
            });
            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| btn(ui, tr("btn_close")).clicked()).inner
        });
        if modal.inner || modal.should_close() {
            self.guide = None;
        }
    }

    fn render_discord(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        page_title(ui, "Discord", tr("sub_dc"));
        let on_off = |v: Option<bool>| if v == Some(true) { tr("dc_on") } else { tr("dc_live") };
        let (txt, col) = match snap.agent.discord.status.as_str() {
            "ok" => (tr_fmt("dc_ok", &[("{mute}", on_off(snap.agent.discord.mute)), ("{deaf}", on_off(snap.agent.discord.deaf))]), GREEN),
            "need_auth" => (tr("dc_need_auth").to_string(), AMBER),
            "authorizing" => (tr("dc_authorizing").to_string(), AMBER),
            "no_discord" => (tr("dc_no_discord").to_string(), SUB),
            "error" => (tr_fmt("dc_error", &[("{err}", &snap.agent.discord.error)]), RED),
            _ => (tr("dc_off").to_string(), SUB),
        };
        card(ui, None, |ui| {
            lead_row(ui, RowLead::Dot(col), tr("dc_state"), TEXT, Some((&txt, col)), |ui| {
                if snap.discord_configured && confirm_btn(ui, "dc_off", tr("dc_disconnect")) {
                    let _ = self.ipc.send(UiCmd::DiscordDisconnect);
                    self.dc_id.clear();
                    self.dc_secret.clear();
                }
            });
            let id = self.dc_id.trim().to_string();
            let secret = self.dc_secret.trim().to_string();
            let bad_id = id.len() < 15 || !id.bytes().all(|c| c.is_ascii_digit());
            let tried = self.dc_tried;
            row(ui, tr("dc_id"), (tried && bad_id).then(|| (tr("dc_bad_id"), RED)), |ui| {
                add_field(ui, field(&mut self.dc_id, 232.0), tried && bad_id);
            });
            row(ui, tr("dc_secret"), (tried && secret.is_empty()).then(|| (tr("dc_no_secret"), RED)), |ui| {
                group(ui, |ui| {
                    add_field(ui, field(&mut self.dc_secret, 178.0).password(!self.show_dc_secret), tried && secret.is_empty());
                    if btn(ui, tr(if self.show_dc_secret { "btn_hide_key" } else { "btn_show" })).clicked() {
                        self.show_dc_secret = !self.show_dc_secret;
                    }
                });
            });
            row(ui, "", None, |ui| {
                group(ui, |ui| {
                    if ui.add(egui::Link::new(RichText::new(tr("dcg_how")).color(ACCENT))).clicked() {
                        self.guide = Some(Guide::Discord);
                    }
                    ui.add_space(8.0);
                    if primary_btn(ui, tr("dc_connect")).clicked() {
                        self.dc_tried = bad_id || secret.is_empty();
                        if !self.dc_tried {
                            let _ = self.ipc.send(UiCmd::DiscordAuth { id, secret });
                        }
                    }
                });
            });
        });
    }

    fn render_ecoflow(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        page_title(ui, "EcoFlow", tr("sub_eco"));
        let eco = &snap.agent.ecoflow;
        let connected = snap.agent.status == "connected";
        let (txt, col) = if !snap.has_eco_keys {
            (tr("eco_off").to_string(), SUB)
        } else if !connected {
            (tr("eco_no_display").to_string(), SUB)
        } else if !eco.supported {
            (tr("eco_old_fw").to_string(), AMBER)
        } else if !eco.error.is_empty() {
            let text = match eco.error.as_str() {
                "EcoFlow keys rejected" => tr("eco_err_keys").to_string(),
                "Station not found" => tr("eco_err_sn").to_string(),
                "Station not supported" => tr("eco_err_model").to_string(),
                "EcoFlow error: no connection" => tr("eco_err_net").to_string(),
                other => tr_fmt("dc_error", &[("{err}", other)]),
            };
            (text, RED)
        } else if let Some((soc, w_in, w_out)) = eco.reading {
            let (soc, w_in, w_out) = (soc.to_string(), w_in.to_string(), w_out.to_string());
            let key = if eco.online { "eco_ok" } else { "eco_offline" };
            (tr_fmt(key, &[("{soc}", &soc), ("{in}", &w_in), ("{out}", &w_out)]), if eco.online { GREEN } else { AMBER })
        } else {
            (tr("eco_wait").to_string(), SUB)
        };
        card(ui, None, |ui| {
            lead_row(ui, RowLead::Dot(col), tr("eco_state"), TEXT, Some((&txt, col)), |ui| {
                if snap.has_eco_keys && confirm_btn(ui, "eco_clear", tr("dc_disconnect")) {
                    let _ = self.ipc.send(UiCmd::ClearEcoflow);
                    self.eco_access.clear();
                    self.eco_secret.clear();
                    self.eco_sn.clear();
                }
            });
            let tried = self.eco_tried;
            let no_access = self.eco_access.trim().is_empty() && !snap.has_eco_keys;
            let no_secret = self.eco_secret.trim().is_empty() && !snap.has_eco_keys;
            let hint = if snap.has_eco_keys { tr("val_key_kept") } else { "" };
            let show = self.show_eco_keys;
            row(ui, "Access Key", (tried && no_access).then(|| (tr("val_no_key"), RED)), |ui| {
                add_field(ui, field(&mut self.eco_access, 232.0).password(!show).hint_text(RichText::new(hint).color(MUTED)), tried && no_access);
            });
            row(ui, "Secret Key", (tried && no_secret).then(|| (tr("val_no_key"), RED)), |ui| {
                add_field(ui, field(&mut self.eco_secret, 232.0).password(!show).hint_text(RichText::new(hint).color(MUTED)), tried && no_secret);
            });
            row(ui, tr("eco_sn"), Some((tr("eco_sn_hint"), SUB)), |ui| {
                add_field(ui, field(&mut self.eco_sn, 232.0).hint_text(RichText::new(tr("eco_sn_auto")).color(MUTED)), false);
            });
            row(ui, "", None, |ui| {
                group(ui, |ui| {
                    if ui.add(egui::Link::new(RichText::new(tr("ecg_how")).color(ACCENT))).clicked() {
                        self.guide = Some(Guide::Ecoflow);
                    }
                    ui.add_space(8.0);
                    if btn(ui, tr(if show { "btn_hide_key" } else { "btn_show" })).clicked() {
                        self.show_eco_keys = !show;
                    }
                    if primary_btn(ui, tr("dc_connect")).clicked() {
                        self.eco_tried = no_access || no_secret;
                        if !self.eco_tried {
                            let _ = self.ipc.send(UiCmd::SaveEcoflow {
                                access: self.eco_access.trim().to_string(),
                                secret: self.eco_secret.trim().to_string(),
                                sn: self.eco_sn.trim().to_uppercase(),
                            });
                            self.eco_access.clear();
                            self.eco_secret.clear();
                            self.toast(tr("eco_saved"));
                        }
                    }
                });
            });
        });
        if connected && eco.supported {
            card(ui, None, |ui| {
                row(ui, tr("eco_screen"), Some((tr("eco_screen_hint"), SUB)), |ui| {
                    let mut on = eco.on;
                    if toggle(ui, &mut on).changed() {
                        let _ = self.ipc.send(UiCmd::SetEcoflowScreen(on));
                    }
                });
            });
        }
    }

    fn render_updates(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        page_title(ui, tr("tab_updates"), tr("sub_updates"));
        let upd = &snap.updates;
        let rel_ver = upd.release.as_ref().map(|r| r.version.as_str()).unwrap_or("");
        let (app_avail, fw_connected, fw_avail) = update_flags(snap);
        let any_busy = upd.checking || upd.app_op.is_busy() || upd.fw_op.is_busy();

        card(ui, Some(tr("upd_sec_latest")), |ui| {
            let dot = if upd.checking {
                AMBER
            } else if upd.check_err.is_some() {
                RED
            } else if app_avail || fw_avail {
                GREEN
            } else {
                MUTED
            };
            let (lbl, hint): (String, Option<(&str, Color32)>) = if upd.checking {
                (tr("upd_checking").into(), None)
            } else if let Some(ref err) = upd.check_err {
                (tr("upd_check_err").into(), Some((err.as_str(), RED)))
            } else if let Some(ref rel) = upd.release {
                (tr_fmt("upd_latest_ver", &[("{v}", &rel.version)]), None)
            } else {
                (tr("upd_not_checked").into(), None)
            };
            lead_row(ui, RowLead::Dot(dot), &lbl, TEXT, hint, |ui| {
                group(ui, |ui| {
                    if upd.checking {
                        ui.spinner();
                    }
                    ui.add_enabled_ui(!any_busy, |ui| {
                        if btn(ui, tr("upd_check_btn")).clicked() {
                            let _ = self.ipc.send(UiCmd::CheckUpdates);
                        }
                    });
                    if let Some(ref rel) = upd.release {
                        if btn(ui, "GitHub").clicked() {
                            open_url_safe(&rel.url);
                        }
                    }
                });
            });
            if let Some(ref rel) = upd.release {
                if !rel.notes.is_empty() && (app_avail || fw_avail) {
                    let y = ui.cursor().top();
                    ui.painter().hline(ui.max_rect().x_range(), y, Stroke::new(1.0, BORDER));
                    ui.add_space(10.0);
                    ui.add(egui::Label::new(RichText::new(&rel.notes).size(12.5).color(SUB)).wrap());
                    ui.add_space(10.0);
                }
            }
        });

        card(ui, Some(tr("upd_sec_app")), |ui| {
            let cur_lbl = tr_fmt("upd_cur_ver", &[("{v}", APP_VERSION)]);
            let (hint_txt, hint_col) = op_status(&upd.app_op, app_avail, rel_ver, upd.checked && upd.release.is_some());
            row(ui, &cur_lbl, Some((&hint_txt, hint_col)), |ui| {
                group(ui, |ui| {
                    if upd.app_op.is_busy() {
                        ui.spinner();
                    }
                    let can = app_avail && !any_busy;
                    ui.add_enabled_ui(can, |ui| {
                        let resp = if app_avail {
                            primary_btn(ui, tr("upd_btn_app"))
                        } else {
                            btn(ui, tr("upd_btn_app"))
                        };
                        if resp.clicked() {
                            let _ = self.ipc.send(UiCmd::UpdateApp);
                        }
                    });
                });
            });
        });

        card(ui, Some(tr("upd_sec_fw")), |ui| {
            let variant = effective_variant(snap);
            let cur_lbl = if snap.agent.fw.is_empty() {
                tr("upd_fw_offline").into()
            } else {
                tr_fmt("upd_cur_ver", &[("{v}", snap.agent.fw.trim_start_matches('v'))])
            };
            let (hint_txt, hint_col) = if !fw_connected && !upd.fw_op.is_busy() && !matches!(upd.fw_op, UpdateOp::Done | UpdateOp::Error(_)) {
                (tr("act_offline").into(), SUB)
            } else {
                op_status(&upd.fw_op, fw_avail, rel_ver, upd.checked && upd.release.is_some())
            };
            row(ui, &cur_lbl, Some((&hint_txt, hint_col)), |ui| {
                group(ui, |ui| {
                    if upd.fw_op.is_busy() {
                        ui.spinner();
                    }
                    let can = fw_avail && !any_busy;
                    ui.add_enabled_ui(can, |ui| {
                        let resp = if fw_avail {
                            primary_btn(ui, tr("upd_btn_fw"))
                        } else {
                            btn(ui, tr("upd_btn_fw"))
                        };
                        if resp.clicked() {
                            let _ = self.ipc.send(UiCmd::UpdateFirmware { variant: variant.to_string() });
                        }
                    });
                });
            });

            if let Some(ref det) = upd.detected_variant {
                let model = if det == "cyd" { "1 USB (cyd)" } else { "2 USB (cyd2usb)" };
                row(ui, tr("upd_variant"), Some((tr("upd_variant_auto"), SUB)), |ui| {
                    pill_badge(ui, model, ACCENT);
                });
            } else {
                let cur = usize::from(variant == "cyd");
                row(ui, tr("upd_variant"), None, |ui| {
                    if let Some(i) = segmented(ui, "fw_variant", &["2 USB (cyd2usb)", "1 USB (cyd)"], Some(cur)) {
                        let v = ["cyd2usb", "cyd"][i];
                        let _ = self.ipc.send(UiCmd::SetBoardVariant(v.into()));
                    }
                });
            }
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

    fn render_pairing(&mut self, ui: &mut egui::Ui, snap: &UiSnapshot) {
        ui.horizontal(|ui| {
            self.render_brand(ui, snap);
            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                self.lang_switch(ui, snap);
                if snap.paired && btn(ui, tr("btn_back")).clicked() {
                    self.mode = ViewMode::Dashboard;
                }
            });
        });
        ui.add_space(20.0);
        page_title(ui, tr("d_pair_title"), tr("d_intro"));

        let ip_ok = !normalize_host(&self.pair_ip).is_empty();
        let pin_ok = {
            let p = self.pair_pin.trim();
            p.len() == PIN_LENGTH && p.bytes().all(|c| c.is_ascii_digit())
        };

        step_section(ui, 1, tr("d_step1"));
        card(ui, None, |ui| {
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
                group(ui, |ui| {
                    add_field(ui, field(&mut self.pair_ip, 130.0).hint_text(RichText::new("192.168.1.50").color(MUTED)), self.pair_err && !ip_ok);
                    if self.scanning {
                        ui.spinner();
                    } else if btn(ui, tr("d_search")).clicked() {
                        self.start_scan(ui.ctx());
                    }
                });
            });
        });

        step_section(ui, 2, tr("d_step2"));
        card(ui, None, |ui| {
            row(ui, tr("d_code"), None, |ui| {
                group(ui, |ui| {
                    ui.add_enabled_ui(!self.pair_busy && ip_ok, |ui| {
                        if btn(ui, tr("d_show")).clicked() {
                            self.start_show_code(ui.ctx());
                        }
                    });
                    let pin = field(&mut self.pair_pin, 88.0)
                        .hint_text(RichText::new("0000").color(MUTED))
                        .font(egui::FontId::monospace(16.0))
                        .horizontal_align(egui::Align::Center)
                        .char_limit(PIN_LENGTH);
                    let resp = add_field(ui, pin, self.pair_err && !pin_ok);
                    if std::mem::take(&mut self.focus_pin) {
                        resp.request_focus();
                    }
                    if resp.lost_focus() && ui.input(|i| i.key_pressed(egui::Key::Enter)) {
                        self.start_pair(ui.ctx());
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
            ui.add_enabled_ui(!self.pair_busy && ip_ok && pin_ok, |ui| {
                if primary_btn(ui, tr("d_connect")).clicked() {
                    self.start_pair(ui.ctx());
                }
            });
            if self.pair_busy {
                ui.spinner();
            }
            ui.with_layout(egui::Layout::left_to_right(egui::Align::Center), |ui| {
                if !self.pair_msg.is_empty() {
                    let dot_col = if self.pair_err {
                        RED
                    } else if self.scanning || self.pair_busy {
                        AMBER
                    } else {
                        GREEN
                    };
                    draw_dot(ui, dot_col);
                }
                ui.add(egui::Label::new(RichText::new(&self.pair_msg).color(if self.pair_err { RED } else { SUB })).wrap());
            });
        });
    }
}

impl eframe::App for ControlCenterApp {
    fn update(&mut self, ctx: &egui::Context, frame: &mut eframe::Frame) {
        self.drain_ipc_events(ctx);
        self.poll_bg();
        self.poll_geocode();

        if ctx.input(|i| i.viewport().close_requested()) && !self.quitting && self.draft_dirty && !self.close_asked {
            ctx.send_viewport_cmd(ViewportCommand::CancelClose);
            self.close_asked = true;
        }

        // Moved to a monitor with another scale: redraw icons for it instead of stretching them.
        if self.icon_ppp != ctx.pixels_per_point() {
            self.icon_ppp = ctx.pixels_per_point();
            self.logo_tex = load_logo(ctx);
            (self.macro_icons, self.screen_icons) = load_icons(ctx);
        }

        let snap = self.snap.clone();

        if self.mode == ViewMode::Dashboard
            && self.draft_dirty
            && self.geo_rx.is_none()
            && ctx.input_mut(|i| i.consume_key(egui::Modifiers::COMMAND, egui::Key::S))
        {
            self.save_board(ctx);
        }

        if self.mode == ViewMode::Dashboard {
            egui::SidePanel::left("nav")
                .exact_width(196.0)
                .resizable(false)
                .show_separator_line(false)
                .frame(Frame::NONE.fill(SIDE).inner_margin(Margin::symmetric(12, 16)))
                .show(ctx, |ui| self.render_sidebar(ui, &snap));
            if self.draft_dirty {
                let warn = self.quit_asked || self.close_asked;
                let bar_fill = if warn { rgb(0x231e18) } else { CARD };
                let bar_line = if warn { AMBER.linear_multiply(0.65) } else { BORDER };
                let resp = egui::TopBottomPanel::bottom("save_bar")
                    .show_separator_line(false)
                    .frame(Frame::NONE.fill(bar_fill).inner_margin(Margin::symmetric(24, 10)))
                    .show(ctx, |ui| self.render_save_bar(ui, &snap));
                let r = resp.response.rect;
                ctx.layer_painter(resp.response.layer_id).hline(r.x_range(), r.top(), Stroke::new(1.0, bar_line));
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
                    (_, Tab::Ecoflow) => self.render_ecoflow(ui, &snap),
                    (_, Tab::Updates) => self.render_updates(ui, &snap),
                });
            });
        });

        self.render_guide(ctx);

        let now = Instant::now();
        if self.save_toast.as_ref().is_some_and(|t| now >= t.2) {
            self.save_toast = None;
        }
        if let Some((msg, is_err, until)) = self.save_toast.as_ref() {
            egui::Area::new("toast".into()).order(egui::Order::Foreground).interactable(false).anchor(egui::Align2::RIGHT_TOP, [-24.0, 20.0]).show(ctx, |ui| {
                Frame::popup(ui.style()).fill(ELEV).inner_margin(Margin::symmetric(14, 10)).show(ui, |ui| {
                    ui.horizontal(|ui| {
                        draw_dot(ui, if *is_err { RED } else { GREEN });
                        ui.label(RichText::new(msg).color(TEXT));
                    });
                });
            });
            ctx.request_repaint_after(until.saturating_duration_since(now).max(Duration::from_millis(50)));
        }

        // Modal native dialog: opened outside the layout closures, owned by our window.
        if let Some(i) = self.pick_icon.take() {
            let dlg = rfd::FileDialog::new().set_parent(&*frame).add_filter("PNG, JPG, BMP, WebP", &["png", "jpg", "jpeg", "bmp", "webp"]);
            if let Some(path) = dlg.pick_file() {
                self.upload_icon(ctx, i, &path);
            }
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
        let mask = if SHEET_CELL.is_multiple_of(px) {
            image::imageops::thumbnail(&cell, px, px)
        } else {
            image::imageops::resize(&cell, px, px, image::imageops::FilterType::Lanczos3)
        };
        let rgba: Vec<u8> = mask.as_raw().iter().flat_map(|&a| [255, 255, 255, a]).collect();
        let img = egui::ColorImage::from_rgba_unmultiplied([px as usize, px as usize], &rgba);
        ctx.load_texture(format!("icon_{i}"), img, egui::TextureOptions::LINEAR)
    };
    let brands = parse_brands(include_str!("../../firmware/main/macro_icons.cpp"));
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

fn effective_variant(snap: &UiSnapshot) -> &str {
    snap.updates
        .detected_variant
        .as_deref()
        .or_else(|| (!snap.board_variant.is_empty()).then_some(snap.board_variant.as_str()))
        .unwrap_or("cyd2usb")
}

fn update_flags(snap: &UiSnapshot) -> (bool, bool, bool) {
    let upd = &snap.updates;
    let variant = effective_variant(snap);
    let app_avail = upd.release.as_ref().is_some_and(|r| r.has_app && is_newer(&r.version, APP_VERSION));
    let fw_connected = snap.agent.status == "connected" && !snap.agent.fw.is_empty();
    let fw_avail = fw_connected
        && upd.release.as_ref().is_some_and(|r| {
            let has = if variant == "cyd" { r.has_fw_cyd } else { r.has_fw_cyd2usb };
            has && is_newer(&r.version, &snap.agent.fw)
        });
    (app_avail, fw_connected, fw_avail)
}

fn updates_badge(snap: &UiSnapshot) -> Option<Color32> {
    let upd = &snap.updates;
    if matches!(upd.app_op, UpdateOp::Error(_)) || matches!(upd.fw_op, UpdateOp::Error(_)) {
        return Some(RED);
    }
    if upd.app_op.is_busy() || upd.fw_op.is_busy() {
        return Some(AMBER);
    }
    let (app_avail, _, fw_avail) = update_flags(snap);
    if app_avail || fw_avail { Some(GREEN) } else { None }
}

fn op_status(op: &UpdateOp, avail: bool, rel_ver: &str, has_release: bool) -> (String, Color32) {
    match op {
        UpdateOp::Idle => {
            if avail {
                (tr_fmt("upd_avail", &[("{v}", rel_ver)]), GREEN)
            } else if has_release {
                (tr("upd_current").into(), SUB)
            } else {
                (tr("upd_unknown").into(), MUTED)
            }
        }
        UpdateOp::Downloading => (tr("upd_op_dl").into(), AMBER),
        UpdateOp::Verifying => (tr("upd_op_ver").into(), AMBER),
        UpdateOp::Flashing => (tr("upd_op_flash").into(), AMBER),
        UpdateOp::Rebooting => (tr("upd_op_reboot").into(), AMBER),
        UpdateOp::Restarting => (tr("upd_op_restart").into(), AMBER),
        UpdateOp::Done => (tr("upd_op_done").into(), GREEN),
        UpdateOp::Error(e) => (e.clone(), RED),
    }
}

/// Preset name, "Ctrl + Shift + M" for an own hotkey, or the site of a link.
fn action_name(action: &str) -> String {
    if let Some(&(en, uk, _)) = ACTION_PRESETS.iter().find(|p| p.2 == action) {
        return loc((en, uk)).to_string();
    }
    if let Some(keys) = action.strip_prefix("hotkey:") {
        let cap = |k: &str| k.trim().chars().take(1).flat_map(char::to_uppercase).chain(k.trim().chars().skip(1)).collect::<String>();
        return keys.split('+').map(cap).collect::<Vec<_>>().join(" + ");
    }
    if let Some((_, rest)) = action.strip_prefix("url:").and_then(|u| u.split_once("://")) {
        return rest.split('/').next().unwrap_or(rest).to_string();
    }
    if action.is_empty() { tr("mac_none").into() } else { action.to_string() }
}

/// "3.1.0" or "v3.1.0-dev" against a minimum; unknown versions count as old.
fn fw_at_least(fw: &str, major: u32, minor: u32) -> bool {
    let mut parts = fw.trim_start_matches('v').split('.').map(|p| p.parse::<u32>().unwrap_or(0));
    (parts.next().unwrap_or(0), parts.next().unwrap_or(0)) >= (major, minor)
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

fn step_section(ui: &mut egui::Ui, num: u8, title: &str) {
    let prefix = format!("{num}. ");
    let clean = title.strip_prefix(&prefix).unwrap_or(title);
    ui.horizontal(|ui| {
        let (r, _) = ui.allocate_exact_size(Vec2::splat(20.0), egui::Sense::hover());
        ui.painter().circle_filled(r.center(), 10.0, ACCENT.linear_multiply(0.22));
        ui.painter().text(r.center(), egui::Align2::CENTER_CENTER, num.to_string(), semi(12.0), ACCENT);
        ui.label(RichText::new(clean).font(semi(13.5)).color(TEXT));
    });
    ui.add_space(2.0);
}

fn pill_badge(ui: &mut egui::Ui, text: &str, col: Color32) {
    let g = ui.painter().layout_no_wrap(text.to_string(), egui::FontId::proportional(11.5), col);
    let size = Vec2::new(g.size().x + 14.0, 22.0);
    let (r, _) = ui.allocate_exact_size(size, egui::Sense::hover());
    ui.painter().rect(r, CornerRadius::same(11), col.linear_multiply(0.16), Stroke::new(1.0, col.linear_multiply(0.45)), egui::StrokeKind::Inside);
    ui.painter().galley(r.center() - g.size() / 2.0, g, col);
}

fn pointer(ui: &egui::Ui, resp: &egui::Response) {
    if ui.is_enabled() && resp.hovered() {
        ui.ctx().set_cursor_icon(egui::CursorIcon::PointingHand);
    }
}

enum RowLead {
    None,
    Icon(egui::TextureId, Color32),
    Dot(Color32),
}

fn row(ui: &mut egui::Ui, label: &str, hint: Option<(&str, Color32)>, control: impl FnOnce(&mut egui::Ui)) {
    lead_row(ui, RowLead::None, label, TEXT, hint, control);
}

fn lead_row(
    ui: &mut egui::Ui,
    lead: RowLead,
    label: &str,
    label_col: Color32,
    hint: Option<(&str, Color32)>,
    control: impl FnOnce(&mut egui::Ui),
) {
    // Anything already in the card: separate this row from it.
    if ui.min_rect().height() > 1.0 {
        let y = ui.cursor().top();
        ui.painter().hline(ui.max_rect().x_range(), y, Stroke::new(1.0, BORDER));
    }
    let min_h = if hint.is_some() { 58.0 } else { 48.0 };
    ui.push_id(label, |ui| {
        let h_id = ui.id().with(("row_h", label));
        let h = ui.data(|d| d.get_temp::<f32>(h_id)).unwrap_or(min_h).max(min_h);
        let size = Vec2::new(ui.available_width(), h);
        ui.allocate_ui_with_layout(size, egui::Layout::right_to_left(egui::Align::Center), |ui| {
            control(ui);
            ui.add_space(8.0);
            ui.with_layout(egui::Layout::left_to_right(egui::Align::Center), |ui| {
                match lead {
                    RowLead::None => {}
                    RowLead::Icon(id, tint) => {
                        ui.add(egui::Image::new((id, Vec2::splat(ICON))).tint(tint));
                        ui.add_space(4.0);
                    }
                    RowLead::Dot(col) => {
                        draw_dot(ui, col);
                        ui.add_space(4.0);
                    }
                }
                let fmt = |size, color| egui::TextFormat::simple(egui::FontId::proportional(size), color);
                let mut job = egui::text::LayoutJob::single_section(label.to_string(), fmt(13.5, label_col));
                if let Some((h_txt, color)) = hint {
                    job.append(&format!("\n{h_txt}"), 0.0, fmt(12.5, color));
                }
                let lbl_resp = ui.add(egui::Label::new(job).wrap().selectable(false));
                let needed = (lbl_resp.rect.height() + 18.0).max(min_h);
                if (needed - h).abs() > 1.0 {
                    ui.data_mut(|d| d.insert_temp(h_id, needed));
                    ui.ctx().request_discard("row height changed");
                }
            });
        });
    });
}

/// Several controls at the right edge of a row, added (and tabbed through) left to right.
/// The width comes from the previous pass; when it changes, the pass is redone before anything is shown.
fn group(ui: &mut egui::Ui, body: impl FnOnce(&mut egui::Ui)) {
    let id = ui.id().with("group_w");
    let width = ui.data(|d| d.get_temp::<f32>(id)).unwrap_or(0.0);
    let size = Vec2::new(width, ui.spacing().interact_size.y);
    let layout = egui::Layout::left_to_right(egui::Align::Center);
    let group = ui.allocate_ui_with_layout(size, layout, |ui| {
        ui.set_max_width(1000.0); // text fields shrink to the space left, so never offer them the old width
        body(ui);
    });
    let used = group.response.rect.width();
    if (used - width).abs() > 0.5 {
        ui.data_mut(|d| d.insert_temp(id, used));
        ui.ctx().request_discard("row group width changed");
    }
}

fn focus_ring(ui: &egui::Ui, r: &egui::Response, radius: u8) {
    if r.has_focus() {
        ui.painter().rect_stroke(r.rect, CornerRadius::same(radius), Stroke::new(2.0, TEXT), egui::StrokeKind::Outside);
    }
}

fn nav_item(ui: &mut egui::Ui, icon: Option<egui::TextureId>, label: &str, active: bool, badge: Option<Color32>) -> egui::Response {
    let (rect, resp) = ui.allocate_exact_size(Vec2::new(ui.available_width(), 38.0), egui::Sense::click());
    resp.widget_info(|| egui::WidgetInfo::selected(egui::WidgetType::SelectableLabel, true, active, label));
    let hover = ui.ctx().animate_bool(resp.id, resp.hovered());
    let fill = if active { SELECT } else { Color32::TRANSPARENT.lerp_to_gamma(ELEV, hover) };
    ui.painter().rect_filled(rect, CornerRadius::same(8), fill);
    if active {
        let bar = egui::Rect::from_center_size(rect.left_center() + Vec2::new(3.0, 0.0), Vec2::new(3.0, 18.0));
        ui.painter().rect_filled(bar, CornerRadius::same(2), ACCENT);
    }
    let fg = if active { TEXT } else { SUB };
    if let Some(id) = icon {
        let r = egui::Rect::from_center_size(rect.left_center() + Vec2::new(24.0, 0.0), Vec2::splat(ICON));
        egui::Image::new((id, r.size())).tint(if active { ACCENT } else { SUB }).paint_at(ui, r);
    }
    let font = if active { semi(13.5) } else { egui::FontId::proportional(13.5) };
    ui.painter().text(rect.left_center() + Vec2::new(46.0, 0.0), egui::Align2::LEFT_CENTER, label, font, fg);
    if let Some(col) = badge {
        ui.painter().circle_filled(rect.right_center() - Vec2::new(14.0, 0.0), 3.5, col);
    }
    pointer(ui, &resp);
    focus_ring(ui, &resp, 8);
    resp
}

/// Selectable surface shared by the macro grid and theme previews.
fn tile(ui: &mut egui::Ui, height: f32, active: bool) -> (egui::Rect, egui::Response) {
    tile_ex(ui, height, active, false)
}

fn tile_ex(ui: &mut egui::Ui, height: f32, active: bool, err: bool) -> (egui::Rect, egui::Response) {
    let (rect, resp) = ui.allocate_exact_size(Vec2::new(ui.available_width(), height), egui::Sense::click());
    let hover = ui.ctx().animate_bool(resp.id, resp.hovered());
    let fill = if active {
        SELECT.lerp_to_gamma(ELEV, hover * 0.35)
    } else {
        CARD.lerp_to_gamma(ELEV, hover)
    };
    let stroke = match (err, active) {
        (true, true) => Stroke::new(2.0, RED),
        (true, false) => Stroke::new(1.5, RED),
        (false, true) => Stroke::new(2.0, ACCENT),
        (false, false) => Stroke::new(1.0, BORDER),
    };
    ui.painter().rect(rect, CornerRadius::same(10), fill, stroke, egui::StrokeKind::Inside);
    pointer(ui, &resp);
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
    pointer(ui, &resp);
    resp
}

fn toggle(ui: &mut egui::Ui, on: &mut bool) -> egui::Response {
    let enabled = ui.is_enabled();
    let (rect, mut resp) = ui.allocate_exact_size(Vec2::new(40.0, 24.0), egui::Sense::click());
    if enabled && resp.clicked() {
        *on = !*on;
        resp.mark_changed();
    }
    resp.widget_info(|| egui::WidgetInfo::selected(egui::WidgetType::Checkbox, enabled, *on, ""));
    let t = ui.ctx().animate_bool(resp.id, *on);
    let hover = ui.ctx().animate_bool(resp.id.with("h"), enabled && resp.hovered());
    let dim = if enabled { 1.0 } else { 0.45 };
    let track = rect.shrink2(Vec2::new(0.0, 1.0));
    let track_fill = ELEV.lerp_to_gamma(ACCENT, t).linear_multiply(dim);
    let track_line = MUTED.lerp_to_gamma(TEXT, hover * 0.45).lerp_to_gamma(ACCENT, t).linear_multiply(dim);
    let thumb_col = SUB.lerp_to_gamma(BG, t).linear_multiply(dim);
    ui.painter().rect(track, CornerRadius::same(11), track_fill, Stroke::new(1.0, track_line), egui::StrokeKind::Inside);
    let x = egui::lerp(track.left() + 11.0..=track.right() - 11.0, t);
    ui.painter().circle_filled(egui::pos2(x, track.center().y), 7.0, thumb_col);
    pointer(ui, &resp);
    focus_ring(ui, &resp, 12);
    resp
}

/// Returns the newly picked segment, if any.
fn segmented(ui: &mut egui::Ui, key: &str, labels: &[&str], cur: Option<usize>) -> Option<usize> {
    let enabled = ui.is_enabled();
    let dim = if enabled { 1.0 } else { 0.45 };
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
        resp.widget_info(|| egui::WidgetInfo::selected(egui::WidgetType::RadioButton, enabled, active, labels[i]));
        if active {
            ui.painter().rect_filled(r, CornerRadius::same(6), ACCENT.linear_multiply(dim));
        }
        let fg = (if active { BG } else if enabled && resp.hovered() { TEXT } else { SUB }).linear_multiply(dim);
        ui.painter().galley(r.center() - g.size() / 2.0, g, fg);
        pointer(ui, &resp);
        focus_ring(ui, &resp, 6);
        if enabled && resp.clicked() && !active {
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

fn add_field(ui: &mut egui::Ui, edit: egui::TextEdit<'_>, is_err: bool) -> egui::Response {
    if !is_err {
        return ui.add(edit);
    }
    ui.scope(|ui| {
        let w = &mut ui.visuals_mut().widgets;
        w.inactive.bg_stroke = Stroke::new(1.5, RED);
        w.hovered.bg_stroke = Stroke::new(1.5, RED);
        w.active.bg_stroke = Stroke::new(1.5, RED);
        ui.add(edit)
    })
    .inner
}

fn styled_btn(ui: &mut egui::Ui, label: &str, font: egui::FontId, fg: Color32, fill: Color32, hover: Color32, line: Color32) -> egui::Response {
    let dim = if ui.is_enabled() { 1.0 } else { 0.45 };
    let fg = fg.linear_multiply(dim);
    let fill = fill.linear_multiply(dim);
    let line = line.linear_multiply(dim);
    ui.scope(|ui| {
        let w = &mut ui.visuals_mut().widgets;
        (w.inactive.weak_bg_fill, w.inactive.bg_stroke) = (fill, Stroke::new(1.0, line));
        (w.hovered.weak_bg_fill, w.hovered.bg_stroke) = (hover, Stroke::new(1.0, line));
        (w.active.weak_bg_fill, w.active.bg_stroke) = (hover, Stroke::new(1.0, line));
        let r = ui.add(egui::Button::new(RichText::new(label).font(font).color(fg)).min_size(Vec2::new(0.0, 32.0)));
        pointer(ui, &r);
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
    let armed_until = ui.data(|d| d.get_temp::<f64>(id)).filter(|&until| now < until);
    let armed = armed_until.is_some();
    if let Some(until) = armed_until {
        ui.ctx().request_repaint_after(Duration::from_secs_f64((until - now).max(0.05)));
    }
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
        let target = (pct / 100.0).clamp(0.0, 1.0) as f32;
        let anim = ui.ctx().animate_value_with_time(ui.id().with(("stat", name)), target, 0.25);
        let fill_col = if pct >= 92.0 {
            RED
        } else if pct >= 80.0 {
            AMBER
        } else {
            color
        };
        let mut fill = track;
        fill.set_width(track.width() * anim);
        p.rect_filled(fill, 2.0, fill_col);
    } else {
        let track = egui::Rect::from_min_size(left + Vec2::new(0.0, 88.0), Vec2::new(rect.width() - 28.0, 2.0));
        p.rect_filled(track, 1.0, BORDER.linear_multiply(0.6));
    }
}

fn fmt_rate(kbs: f64) -> String {
    if kbs < 0.0 {
        "—".into()
    } else if kbs >= 1024.0 {
        format!("{:.1} MB/s", kbs / 1024.0)
    } else {
        format!("{:.0} KB/s", kbs)
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn test_fw_at_least() {
        for (fw, ok) in [("3.1.0", true), ("v3.1.0-dev", true), ("3.10.2", true), ("4.0.0", true), ("3.0.4", false), ("2.9.9", false), ("", false)] {
            assert_eq!(super::fw_at_least(fw, 3, 1), ok, "{fw}");
        }
    }

    #[test]
    fn test_icons_match_firmware() {
        let brands = super::parse_brands(include_str!("../../firmware/main/macro_icons.cpp"));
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
