//! Native dark egui Control Center (Dashboard + Step-by-step Pairing + collapsible optional Integrations).

use std::collections::VecDeque;
use std::sync::mpsc::{self, Receiver};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use eframe::egui::{self, Color32, CornerRadius, Frame, Margin, RichText, Stroke, Vec2, ViewportCommand};
#[cfg(windows)]
use eframe::egui::{FontData, FontDefinitions, FontFamily};

use crate::agent::{Agent, AgentSnapshot};
use crate::autostart;
use crate::board::{discover_boards, BoardClient, BoardError, DiscoveredBoard};
use crate::config::{log_path, APP_NAME, APP_VERSION};
use crate::i18n::{current_lang, tr, tr_fmt, Lang};
use crate::icon::render_rgba;
use crate::single_instance;
use crate::tray::{TrayAction, TrayController};
use crate::utils::{format_game, format_status, normalize_host, open_board_panel, open_folder, pc_hostname, PIN_LENGTH};

// Palette aligned with the ESP32 Web Admin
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

#[derive(Clone, Copy, PartialEq, Eq)]
enum ViewMode {
    Dashboard,
    Pairing,
}

enum PairBgMsg {
    Scanned(Vec<DiscoveredBoard>),
    CodeShown(Result<(), String>),
    Paired(Result<(String, String, String), String>),
}

pub fn run_gui(agent: Agent, start_visible: bool) -> eframe::Result<()> {
    let icon_rgba = render_rgba(64, None);
    let viewport = egui::ViewportBuilder::default()
        .with_title(APP_NAME)
        .with_inner_size([476.0, 540.0])
        .with_min_inner_size([420.0, 440.0])
        .with_visible(start_visible)
        .with_icon(egui::IconData { rgba: icon_rgba, width: 64, height: 64 });

    let options = eframe::NativeOptions {
        viewport,
        ..Default::default()
    };

    eframe::run_native(
        APP_NAME,
        options,
        Box::new(move |cc| {
            setup_fonts_and_style(&cc.egui_ctx);
            enable_windows_dark_titlebar(cc);
            Ok(Box::new(ControlCenterApp::new(cc, agent, start_visible)))
        }),
    )
}

fn setup_fonts_and_style(ctx: &egui::Context) {
    // Load Windows Segoe UI for native ClearType + full Ukrainian Cyrillic (Є, І, Ї, Ґ) at zero binary size cost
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

fn enable_windows_dark_titlebar(_cc: &eframe::CreationContext<'_>) {
    #[cfg(windows)]
    {
        use raw_window_handle::{HasWindowHandle, RawWindowHandle};
        use windows::Win32::Foundation::HWND;
        use windows::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWA_USE_IMMERSIVE_DARK_MODE};

        if let Ok(handle) = _cc.window_handle() {
            if let RawWindowHandle::Win32(h) = handle.as_raw() {
                let hwnd = HWND(h.hwnd.get() as *mut _);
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
    }
}

struct ControlCenterApp {
    agent: Agent,
    agent_thread: Option<std::thread::JoinHandle<()>>,
    tray: Option<TrayController>,
    tray_actions: Arc<Mutex<VecDeque<TrayAction>>>,
    logo_tex: egui::TextureHandle,

    mode: ViewMode,
    autostart_on: bool,
    integrations_open: bool,
    dc_id: String,
    dc_secret: String,
    dc_feedback: String,
    quitting: bool,

    // Pairing state
    scanning: bool,
    boards: Vec<DiscoveredBoard>,
    pair_ip: String,
    pair_pin: String,
    pair_autostart: bool,
    pair_msg: String,
    pair_err: bool,
    pair_busy: bool,
    pair_rx: Option<Receiver<PairBgMsg>>,
    last_tray_sync: Instant,
}

impl ControlCenterApp {
    fn new(cc: &eframe::CreationContext<'_>, agent: Agent, _start_visible: bool) -> Self {
        let cfg = agent.cfg.snapshot();
        let snap = agent.snapshot();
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
        });

        // Allow a second launch to bring this window to the front
        let act_s = tray_actions.clone();
        let wake_s = wake_ui.clone();
        single_instance::spawn_show_listener(move || {
            act_s.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::ShowDashboard);
            wake_s(true);
        });

        let tray = match TrayController::new(&snap.status, &snap.ip, autostart_on, tray_actions.clone(), wake_ui) {
            Ok(t) => Some(t),
            Err(e) => {
                log::warn!("tray init failed: {e}");
                None
            }
        };

        let agent_thread = Some(agent.start());
        let mode = if cfg.paired() { ViewMode::Dashboard } else { ViewMode::Pairing };

        let mut app = Self {
            agent,
            agent_thread,
            tray,
            tray_actions,
            logo_tex,
            mode,
            autostart_on,
            // Integrations collapsed by default (Discord RPC & VALORANT Live are optional)
            integrations_open: false,
            dc_id: cfg.discord_id,
            dc_secret: cfg.discord_secret,
            dc_feedback: String::new(),
            quitting: false,
            scanning: false,
            boards: Vec::new(),
            pair_ip: cfg.ip,
            pair_pin: String::new(),
            pair_autostart: true,
            pair_msg: String::new(),
            pair_err: false,
            pair_busy: false,
            pair_rx: None,
            last_tray_sync: Instant::now() - Duration::from_secs(5),
        };
        if mode == ViewMode::Pairing {
            app.start_scan();
        }
        app
    }

    fn start_scan(&mut self) {
        self.scanning = true;
        self.pair_msg = tr("d_searching").into();
        self.pair_err = false;
        let (tx, rx) = mpsc::channel();
        self.pair_rx = Some(rx);
        std::thread::spawn(move || {
            let found = discover_boards();
            let _ = tx.send(PairBgMsg::Scanned(found));
        });
    }

    fn start_show_code(&mut self) {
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
        std::thread::spawn(move || {
            let res = BoardClient::new(&host, String::new())
                .and_then(|b| b.pair_start().map(|_| ()))
                .map_err(|_| host);
            let _ = tx.send(PairBgMsg::CodeShown(res));
        });
    }

    fn start_pair(&mut self) {
        let host = normalize_host(&self.pair_ip);
        let pin: String = self.pair_pin.chars().filter(|c| c.is_ascii_digit()).collect();
        if host.is_empty() {
            self.pair_msg = tr_fmt("d_unreach", &[("{ip}", self.pair_ip.trim())]);
            self.pair_err = true;
            return;
        }
        if pin.len() != PIN_LENGTH {
            self.pair_msg = tr("d_nocode").into();
            self.pair_err = true;
            return;
        }
        self.pair_busy = true;
        self.pair_err = false;
        let (tx, rx) = mpsc::channel();
        self.pair_rx = Some(rx);
        std::thread::spawn(move || {
            let res = BoardClient::new(&host, String::new())
                .and_then(|mut b| {
                    let data = b.pair(&pin, &pc_hostname())?;
                    let bid = data.get("id").and_then(|v| v.as_str()).unwrap_or("").to_string();
                    Ok((b.ip, b.token, bid))
                })
                .map_err(|e| match e {
                    BoardError::PairRejected(_) => "wrong".to_string(),
                    _ => format!("unreach:{host}"),
                });
            let _ = tx.send(PairBgMsg::Paired(res));
        });
    }

    fn poll_pair_bg(&mut self) {
        let msg = self.pair_rx.as_ref().and_then(|rx| rx.try_recv().ok());
        let Some(msg) = msg else { return };
        self.pair_rx = None;
        match msg {
            PairBgMsg::Scanned(found) => {
                self.scanning = false;
                if found.is_empty() {
                    self.pair_msg = tr("d_none").into();
                    self.pair_err = false;
                } else {
                    self.pair_msg = tr_fmt("d_found", &[("{n}", &found.len().to_string())]);
                    self.pair_err = false;
                    if self.pair_ip.is_empty() {
                        self.pair_ip = found[0].ip.clone();
                    }
                }
                self.boards = found;
            }
            PairBgMsg::CodeShown(Ok(())) => {
                self.pair_busy = false;
                self.pair_msg = tr("d_code_shown").into();
                self.pair_err = false;
            }
            PairBgMsg::CodeShown(Err(ip)) => {
                self.pair_busy = false;
                self.pair_msg = tr_fmt("d_unreach", &[("{ip}", &ip)]);
                self.pair_err = true;
            }
            PairBgMsg::Paired(Ok((ip, token, bid))) => {
                self.pair_busy = false;
                self.pair_pin.clear();
                self.pair_msg = tr("d_done").into();
                self.pair_err = false;
                self.agent.set_autostart(self.pair_autostart);
                self.autostart_on = if cfg!(windows) { autostart::is_enabled() } else { self.pair_autostart };
                self.agent.set_board(ip, token, bid);
                self.mode = ViewMode::Dashboard;
            }
            PairBgMsg::Paired(Err(reason)) => {
                self.pair_busy = false;
                self.pair_err = true;
                if reason == "wrong" {
                    self.pair_msg = tr("d_wrong").into();
                } else {
                    let ip = reason.strip_prefix("unreach:").unwrap_or(&self.pair_ip);
                    self.pair_msg = tr_fmt("d_unreach", &[("{ip}", ip)]);
                }
            }
        }
    }

    fn drain_tray_actions(&mut self, ctx: &egui::Context, snap: &AgentSnapshot) {
        let actions: Vec<TrayAction> = self
            .tray_actions
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .drain(..)
            .collect();
        for a in actions {
            match a {
                TrayAction::ShowDashboard => {
                    self.mode = if self.agent.cfg.snapshot().paired() {
                        ViewMode::Dashboard
                    } else {
                        ViewMode::Pairing
                    };
                    if cfg!(windows) {
                        self.autostart_on = autostart::is_enabled();
                    }
                    ctx.send_viewport_cmd(ViewportCommand::Visible(true));
                    ctx.send_viewport_cmd(ViewportCommand::Minimized(false));
                    ctx.send_viewport_cmd(ViewportCommand::Focus);
                }
                TrayAction::ShowPair => {
                    self.mode = ViewMode::Pairing;
                    self.start_scan();
                    ctx.send_viewport_cmd(ViewportCommand::Visible(true));
                    ctx.send_viewport_cmd(ViewportCommand::Minimized(false));
                    ctx.send_viewport_cmd(ViewportCommand::Focus);
                }
                TrayAction::OpenWebPanel => {
                    open_board_panel(&snap.ip);
                }
                TrayAction::ToggleAutostart => {
                    let next = !self.autostart_on;
                    self.agent.set_autostart(next);
                    self.autostart_on = if cfg!(windows) { autostart::is_enabled() } else { next };
                }
                TrayAction::OpenLogs => {
                    if let Some(dir) = log_path().parent() {
                        open_folder(dir);
                    }
                }
                TrayAction::Quit => {
                    self.quitting = true;
                    self.agent.stop();
                    ctx.send_viewport_cmd(ViewportCommand::Close);
                }
            }
        }
    }

    fn card_frame() -> Frame {
        Frame::new()
            .fill(CARD)
            .stroke(Stroke::new(1.0, BORDER))
            .corner_radius(CornerRadius::same(12))
            .inner_margin(Margin::same(12))
    }

    fn render_header(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        ui.horizontal(|ui| {
            ui.image((self.logo_tex.id(), Vec2::splat(34.0)));
            ui.add_space(4.0);
            ui.vertical(|ui| {
                ui.label(RichText::new(APP_NAME).size(16.0).strong().color(TEXT));
                ui.label(RichText::new(format!("v{APP_VERSION}")).size(11.0).color(MUTED));
            });
            ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                // EN / UA switcher
                let cur = current_lang();
                let next_label = if cur == Lang::Uk { "UA" } else { "EN" };
                if ui
                    .add(egui::Button::new(RichText::new(next_label).size(11.5).color(SUB)).corner_radius(8.0))
                    .clicked()
                {
                    let next = if cur == Lang::Uk { "en" } else { "uk" };
                    self.agent.set_lang_choice(next);
                }
                ui.add_space(4.0);
                // Status pill
                let (badge_key, col) = match snap.status.as_str() {
                    "connected" => ("badge_connected", GREEN),
                    "searching" => ("badge_searching", AMBER),
                    "offline" => ("badge_offline", RED),
                    _ => ("badge_unpaired", MUTED),
                };
                Frame::new()
                    .fill(col.linear_multiply(0.16))
                    .corner_radius(CornerRadius::same(10))
                    .inner_margin(Margin::symmetric(9, 4))
                    .show(ui, |ui| {
                        ui.label(RichText::new(format!("● {}", tr(badge_key))).size(11.5).color(col).strong());
                    });
            });
        });
    }

    fn render_metric_tile(ui: &mut egui::Ui, title: &str, pct: f32, val_text: &str, sub_text: &str, col: Color32) {
        Frame::new()
            .fill(ELEV)
            .stroke(Stroke::new(1.0, BORDER))
            .corner_radius(CornerRadius::same(9))
            .inner_margin(Margin::same(9))
            .show(ui, |ui| {
                ui.horizontal(|ui| {
                    ui.label(RichText::new(title).size(12.0).strong().color(col));
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        ui.label(RichText::new(val_text).size(12.5).monospace().strong().color(TEXT));
                    });
                });
                ui.add_space(4.0);
                let frac = (pct / 100.0).clamp(0.0, 1.0);
                let bar = egui::ProgressBar::new(frac).desired_height(6.0).fill(col);
                ui.add(bar);
                ui.add_space(3.0);
                ui.label(RichText::new(sub_text).size(11.0).monospace().color(SUB));
            });
    }

    fn render_dashboard(&mut self, ui: &mut egui::Ui, snap: &AgentSnapshot) {
        // 1. Display Card
        Self::card_frame().show(ui, |ui| {
            ui.label(RichText::new(tr("sec_device")).size(10.5).strong().color(MUTED));
            ui.add_space(4.0);
            ui.horizontal(|ui| {
                ui.vertical(|ui| {
                    let ip_disp = if snap.ip.is_empty() { "—" } else { &snap.ip };
                    ui.label(RichText::new(ip_disp).size(15.0).monospace().strong().color(TEXT));
                    ui.label(RichText::new(format_status(&snap.status, &snap.ip)).size(11.5).color(SUB));
                });
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui
                        .add(egui::Button::new(RichText::new(tr("btn_switch")).size(12.0)).corner_radius(8.0))
                        .clicked()
                    {
                        self.mode = ViewMode::Pairing;
                        self.start_scan();
                    }
                    let has_ip = !snap.ip.is_empty();
                    if ui
                        .add_enabled(
                            has_ip,
                            egui::Button::new(RichText::new(tr("btn_panel")).size(12.0).color(BG))
                                .fill(ACCENT)
                                .corner_radius(8.0),
                        )
                        .clicked()
                    {
                        open_board_panel(&snap.ip);
                    }
                });
            });
        });

        ui.add_space(8.0);

        // 2. Live Telemetry Card
        Self::card_frame().show(ui, |ui| {
            ui.horizontal(|ui| {
                ui.label(RichText::new(tr("sec_telemetry")).size(10.5).strong().color(MUTED));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    let net_str = format!("↓{:.0}  ↑{:.0} KB/s", snap.telemetry.net_down, snap.telemetry.net_up);
                    ui.label(RichText::new(net_str).size(11.0).monospace().color(SUB));
                });
            });
            ui.add_space(6.0);
            let t = &snap.telemetry;
            ui.columns(3, |cols| {
                let cpu_t = if t.cpu_t > 0.0 {
                    format!("{}{:.0}°C", if t.cpu_t_approx == Some(true) { "~" } else { "" }, t.cpu_t)
                } else {
                    "—".into()
                };
                Self::render_metric_tile(&mut cols[0], "CPU", t.cpu as f32, &format!("{:.0}%", t.cpu), &cpu_t, CPU_COL);

                let gpu_pct = if t.gpu >= 0.0 { t.gpu as f32 } else { 0.0 };
                let gpu_v = if t.gpu >= 0.0 { format!("{:.0}%", t.gpu) } else { "—".into() };
                let gpu_t = if t.gpu_t > 0.0 { format!("{:.0}°C", t.gpu_t) } else { "—".into() };
                Self::render_metric_tile(&mut cols[1], "GPU", gpu_pct, &gpu_v, &gpu_t, GPU_COL);

                let ram_s = if t.ram_gb.is_empty() { "—".into() } else { format!("{} GB", t.ram_gb) };
                Self::render_metric_tile(&mut cols[2], "RAM", t.ram as f32, &format!("{:.0}%", t.ram), &ram_s, RAM_COL);
            });
            ui.add_space(6.0);
            let src_key = match snap.cpu_temp_source.as_str() {
                "lhm" => "cpu_src_lhm",
                "hwinfo" => "cpu_src_hwinfo",
                "acpi" => "cpu_src_acpi",
                _ => "cpu_src_none",
            };
            ui.label(RichText::new(tr(src_key)).size(11.0).color(MUTED));
        });

        ui.add_space(8.0);

        // 3. Optional Integrations (Collapsible — hidden by default so unused Discord RPC / VALORANT Live stay out of the way)
        Self::card_frame().show(ui, |ui| {
            let mut summary_parts = Vec::new();
            if snap.discord.status == "ok" {
                summary_parts.push("Discord");
            } else if self.agent.cfg.snapshot().discord_configured() {
                summary_parts.push("Discord (…)");
            }
            if snap.live_enabled {
                summary_parts.push("VALORANT Live");
            }
            let summary = if summary_parts.is_empty() {
                tr("int_summary_off").to_string()
            } else {
                summary_parts.join(" · ")
            };

            let arrow = if self.integrations_open { "▾" } else { "▸" };
            ui.horizontal(|ui| {
                let btn = egui::Button::new(
                    RichText::new(format!("{arrow}  {}", tr("sec_integrations")))
                        .size(11.0)
                        .strong()
                        .color(TEXT),
                )
                .frame(false);
                if ui.add(btn).clicked() {
                    self.integrations_open = !self.integrations_open;
                }
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    let col = if summary_parts.is_empty() { MUTED } else { GREEN };
                    ui.label(RichText::new(summary).size(11.0).color(col));
                });
            });

            if self.integrations_open {
                ui.add_space(8.0);
                ui.separator();
                ui.add_space(8.0);

                // ---- Discord RPC (optional) ----
                ui.label(RichText::new(tr("sec_discord")).size(12.0).strong().color(TEXT));
                let dc_line = match snap.discord.status.as_str() {
                    "ok" => {
                        let m = if snap.discord.mute.unwrap_or(false) { tr("dc_on") } else { tr("dc_live") };
                        let d = if snap.discord.deaf.unwrap_or(false) { tr("dc_on") } else { tr("dc_live") };
                        tr_fmt("dc_ok", &[("{mute}", m), ("{deaf}", d)])
                    }
                    "no_discord" => tr("dc_no_discord").into(),
                    "need_auth" => tr("dc_need_auth").into(),
                    "authorizing" => tr("dc_authorizing").into(),
                    "error" => tr_fmt("dc_error", &[("{err}", &snap.discord.error)]),
                    _ => tr("dc_off").into(),
                };
                let dc_col = match snap.discord.status.as_str() {
                    "ok" => GREEN,
                    "error" => RED,
                    "need_auth" | "authorizing" => AMBER,
                    _ => SUB,
                };
                ui.label(RichText::new(dc_line).size(11.5).color(dc_col));
                ui.add_space(4.0);

                ui.horizontal(|ui| {
                    ui.add(
                        egui::TextEdit::singleline(&mut self.dc_id)
                            .desired_width(185.0)
                            .hint_text(tr("dc_id")),
                    );
                    ui.add(
                        egui::TextEdit::singleline(&mut self.dc_secret)
                            .password(true)
                            .desired_width(185.0)
                            .hint_text(tr("dc_secret")),
                    );
                });
                ui.add_space(5.0);
                ui.horizontal(|ui| {
                    let valid = !self.dc_id.trim().is_empty()
                        && self.dc_id.trim().bytes().all(|b| b.is_ascii_digit())
                        && !self.dc_secret.trim().is_empty();
                    if ui
                        .add_enabled(
                            valid,
                            egui::Button::new(RichText::new(tr("dc_connect")).size(11.5).color(BG))
                                .fill(ACCENT)
                                .corner_radius(7.0),
                        )
                        .clicked()
                    {
                        self.dc_feedback.clear();
                        self.agent.discord.request_auth(self.dc_id.trim().into(), self.dc_secret.trim().into());
                    }
                    let dc_configured = self.agent.cfg.snapshot().discord_configured();
                    if dc_configured
                        && ui
                            .add(
                                egui::Button::new(RichText::new(tr("dc_disconnect")).size(11.5).color(RED))
                                    .corner_radius(7.0),
                            )
                            .clicked()
                    {
                        self.dc_id.clear();
                        self.dc_secret.clear();
                        self.dc_feedback.clear();
                        self.agent.discord.disconnect();
                    }
                });
                ui.add_space(3.0);
                ui.label(RichText::new(tr("dc_help")).size(10.5).color(MUTED));

                ui.add_space(10.0);
                ui.separator();
                ui.add_space(8.0);

                // ---- VALORANT Live Match (OFF by default) ----
                ui.label(RichText::new(tr("sec_valorant")).size(12.0).strong().color(TEXT));
                let mut live_on = snap.live_enabled;
                if ui.checkbox(&mut live_on, RichText::new(tr("m_live")).size(12.0).color(TEXT)).changed() {
                    self.agent.set_live_enabled(live_on);
                }
                if live_on {
                    ui.label(
                        RichText::new(format_game(&snap.game_kind, snap.game_score))
                            .size(11.5)
                            .color(SUB),
                    );
                    if !snap.board_live_enabled && snap.status == "connected" {
                        ui.label(RichText::new(tr("live_disabled_board")).size(11.0).color(AMBER));
                    }
                }
            }
        });
    }

    fn render_pairing(&mut self, ui: &mut egui::Ui) {
        Self::card_frame().show(ui, |ui| {
            ui.horizontal(|ui| {
                ui.label(RichText::new(tr("d_pair_title")).size(14.5).strong().color(TEXT));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if self.agent.cfg.snapshot().paired()
                        && ui.add(egui::Button::new(tr("btn_back")).corner_radius(7.0)).clicked()
                    {
                        self.mode = ViewMode::Dashboard;
                    }
                });
            });
            ui.label(RichText::new(tr("d_intro")).size(11.5).color(SUB));
            ui.add_space(8.0);

            // Step 1
            ui.horizontal(|ui| {
                ui.label(RichText::new(tr("d_step1")).size(12.0).strong().color(TEXT));
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if ui
                        .add_enabled(!self.scanning, egui::Button::new(tr("d_search")).corner_radius(7.0))
                        .clicked()
                    {
                        self.start_scan();
                    }
                });
            });
            ui.add_space(4.0);
            for b in self.boards.clone() {
                let selected = self.pair_ip == b.ip;
                let border = if selected { ACCENT } else { BORDER };
                Frame::new()
                    .fill(ELEV)
                    .stroke(Stroke::new(1.0, border))
                    .corner_radius(CornerRadius::same(8))
                    .inner_margin(Margin::symmetric(10, 6))
                    .show(ui, |ui| {
                        ui.horizontal(|ui| {
                            let label = format!("{}  ({})", b.name, b.ip);
                            if ui.selectable_label(selected, RichText::new(label).size(12.0).color(TEXT)).clicked() {
                                self.pair_ip = b.ip.clone();
                            }
                            if !b.fw.is_empty() {
                                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                                    ui.label(RichText::new(format!("v{}", b.fw)).size(11.0).monospace().color(MUTED));
                                });
                            }
                        });
                    });
                ui.add_space(3.0);
            }
            ui.horizontal(|ui| {
                ui.label(RichText::new(tr("d_manual")).size(11.5).color(SUB));
                ui.add(
                    egui::TextEdit::singleline(&mut self.pair_ip)
                        .desired_width(180.0)
                        .hint_text("192.168.0.105"),
                );
            });

            ui.add_space(10.0);
            ui.separator();
            ui.add_space(8.0);

            // Step 2
            ui.label(RichText::new(tr("d_step2")).size(12.0).strong().color(TEXT));
            ui.add_space(5.0);
            ui.horizontal(|ui| {
                if ui
                    .add_enabled(!self.pair_busy, egui::Button::new(tr("d_show")).corner_radius(8.0))
                    .clicked()
                {
                    self.start_show_code();
                }
                ui.add(
                    egui::TextEdit::singleline(&mut self.pair_pin)
                        .desired_width(90.0)
                        .char_limit(PIN_LENGTH)
                        .hint_text("0000"),
                );
                if ui
                    .add_enabled(
                        !self.pair_busy,
                        egui::Button::new(RichText::new(tr("d_connect")).color(BG).strong())
                            .fill(ACCENT)
                            .corner_radius(8.0),
                    )
                    .clicked()
                {
                    self.start_pair();
                }
            });
            ui.add_space(6.0);
            if cfg!(windows) {
                ui.checkbox(&mut self.pair_autostart, RichText::new(tr("d_autostart")).size(11.5).color(SUB));
            }
            if !self.pair_msg.is_empty() {
                ui.add_space(4.0);
                let c = if self.pair_err { RED } else { GREEN };
                ui.label(RichText::new(&self.pair_msg).size(11.5).color(c));
            }
        });
    }
}

impl eframe::App for ControlCenterApp {
    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        // Intercept window X button -> minimize to tray unless Quitting from tray menu
        if ctx.input(|i| i.viewport().close_requested()) && !self.quitting {
            ctx.send_viewport_cmd(ViewportCommand::CancelClose);
            ctx.send_viewport_cmd(ViewportCommand::Visible(false));
        }

        self.poll_pair_bg();
        let snap = self.agent.snapshot();
        self.drain_tray_actions(ctx, &snap);

        if self.last_tray_sync.elapsed() >= Duration::from_secs(1) {
            if let Some(ref mut tray) = self.tray {
                tray.sync(&snap.status, &snap.ip, self.autostart_on);
            }
            self.last_tray_sync = Instant::now();
        }

        // Fixed footer bar (never clipped regardless of expanded sections)
        egui::TopBottomPanel::bottom("footer")
            .frame(Frame::new().fill(BG).inner_margin(Margin::symmetric(14, 10)))
            .show(ctx, |ui| {
                ui.horizontal(|ui| {
                    if cfg!(windows) {
                        if ui
                            .checkbox(&mut self.autostart_on, RichText::new(tr("m_autostart")).size(12.0).color(SUB))
                            .changed()
                        {
                            self.agent.set_autostart(self.autostart_on);
                            self.autostart_on = autostart::is_enabled();
                        }
                    }
                    ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                        if ui.add(egui::Button::new(tr("btn_hide")).corner_radius(8.0)).clicked() {
                            ctx.send_viewport_cmd(ViewportCommand::Visible(false));
                        }
                        if ui.add(egui::Button::new(tr("btn_logs")).corner_radius(8.0)).clicked() {
                            if let Some(dir) = log_path().parent() {
                                open_folder(dir);
                            }
                        }
                    });
                });
            });

        egui::CentralPanel::default()
            .frame(Frame::new().fill(BG).inner_margin(Margin::symmetric(14, 12)))
            .show(ctx, |ui| {
                self.render_header(ui, &snap);
                ui.add_space(10.0);
                egui::ScrollArea::vertical().show(ui, |ui| match self.mode {
                    ViewMode::Dashboard => self.render_dashboard(ui, &snap),
                    ViewMode::Pairing => self.render_pairing(ui),
                });
            });

        // Smooth 1s refresh while visible (low CPU in tray)
        ctx.request_repaint_after(Duration::from_secs(1));
    }

    fn on_exit(&mut self, _gl: Option<&eframe::glow::Context>) {
        self.agent.stop();
        if let Some(h) = self.agent_thread.take() {
            let _ = h.join();
        }
    }
}
