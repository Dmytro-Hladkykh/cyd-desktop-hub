//! System tray icon & menu (`tray-icon`).
//! Non-GUI actions execute directly on the menu thread so they never stall when the window is hidden.

use std::collections::VecDeque;
use std::sync::{Arc, Mutex};

use tray_icon::menu::{CheckMenuItem, Menu, MenuEvent, MenuId, MenuItem, PredefinedMenuItem};
use tray_icon::{Icon, MouseButton, MouseButtonState, TrayIcon, TrayIconBuilder, TrayIconEvent};

use crate::agent::Agent;
use crate::autostart;
use crate::config::{log_path, APP_NAME};
use crate::i18n::{current_lang, tr, Lang};
use crate::icon::render_rgba;
use crate::utils::{format_status, open_board_panel, open_folder};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TrayAction {
    ShowDashboard,
    ShowPair,
    Quit,
}

pub struct TrayController {
    tray: TrayIcon,
    last_status: String,
    last_ip: String,
    last_lang: Lang,
    last_auto: bool,
    item_status: MenuItem,
    item_open: MenuItem,
    item_panel: MenuItem,
    item_pair: MenuItem,
    item_autostart: CheckMenuItem,
    item_logs: MenuItem,
    item_quit: MenuItem,
}

impl TrayController {
    pub fn new(
        agent: Agent,
        autostart_on: bool,
        actions: Arc<Mutex<VecDeque<TrayAction>>>,
        wake_ui: Arc<dyn Fn(bool) + Send + Sync>,
    ) -> Result<Self, String> {
        let snap = agent.snapshot();
        let menu = Menu::new();
        let item_status = MenuItem::new(format_status(&snap.status, &snap.ip), false, None);
        let item_open = MenuItem::new(tr("m_dashboard"), true, None);
        let item_panel = MenuItem::new(tr("m_open"), !snap.ip.is_empty(), None);
        let item_pair = MenuItem::new(tr("m_pair"), true, None);
        let item_autostart = CheckMenuItem::new(tr("m_autostart"), cfg!(windows), autostart_on, None);
        let item_logs = MenuItem::new(tr("m_logs"), true, None);
        let item_quit = MenuItem::new(tr("m_quit"), true, None);

        let _ = menu.append(&item_status);
        let _ = menu.append(&PredefinedMenuItem::separator());
        let _ = menu.append(&item_open);
        let _ = menu.append(&item_panel);
        let _ = menu.append(&item_pair);
        let _ = menu.append(&item_autostart);
        let _ = menu.append(&item_logs);
        let _ = menu.append(&PredefinedMenuItem::separator());
        let _ = menu.append(&item_quit);

        let rgba = render_rgba(32, Some(&snap.status));
        let icon = Icon::from_rgba(rgba, 32, 32).map_err(|e| e.to_string())?;
        let tooltip = format!("{APP_NAME} - {}", format_status(&snap.status, &snap.ip));

        let tray = TrayIconBuilder::new()
            .with_menu(Box::new(menu))
            .with_tooltip(tooltip)
            .with_icon(icon)
            .build()
            .map_err(|e| e.to_string())?;

        let id_open: MenuId = item_open.id().clone();
        let id_panel: MenuId = item_panel.id().clone();
        let id_pair: MenuId = item_pair.id().clone();
        let id_auto: MenuId = item_autostart.id().clone();
        let id_logs: MenuId = item_logs.id().clone();
        let id_quit: MenuId = item_quit.id().clone();

        let act_m = actions.clone();
        let wake_m = wake_ui.clone();
        let agent_m = agent.clone();
        std::thread::Builder::new()
            .name("tray-menu".into())
            .spawn(move || {
                let rx = MenuEvent::receiver();
                while let Ok(ev) = rx.recv() {
                    if ev.id == id_open {
                        act_m.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::ShowDashboard);
                        wake_m(true);
                    } else if ev.id == id_pair {
                        act_m.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::ShowPair);
                        wake_m(true);
                    } else if ev.id == id_panel {
                        let ip = agent_m.snapshot().ip;
                        if !ip.is_empty() {
                            open_board_panel(&ip);
                        }
                    } else if ev.id == id_auto {
                        let cur = if cfg!(windows) { autostart::is_enabled() } else { agent_m.cfg.snapshot().autostart };
                        agent_m.set_autostart(!cur);
                    } else if ev.id == id_logs {
                        if let Some(p) = log_path().parent() {
                            open_folder(p);
                        }
                    } else if ev.id == id_quit {
                        agent_m.stop();
                        act_m.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::Quit);
                        wake_m(false);
                        break;
                    }
                }
            })
            .ok();

        std::thread::Builder::new()
            .name("tray-click".into())
            .spawn(move || {
                let rx = TrayIconEvent::receiver();
                while let Ok(ev) = rx.recv() {
                    if matches!(
                        ev,
                        TrayIconEvent::Click {
                            button: MouseButton::Left,
                            button_state: MouseButtonState::Up,
                            ..
                        }
                    ) {
                        actions.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::ShowDashboard);
                        wake_ui(true);
                    }
                }
            })
            .ok();

        Ok(Self {
            tray,
            last_status: snap.status,
            last_ip: snap.ip,
            last_lang: current_lang(),
            last_auto: autostart_on,
            item_status,
            item_open,
            item_panel,
            item_pair,
            item_autostart,
            item_logs,
            item_quit,
        })
    }

    pub fn sync(&mut self, status: &str, ip: &str, autostart_on: bool) {
        let lang = current_lang();
        if status != self.last_status {
            let rgba = render_rgba(32, Some(status));
            if let Ok(icon) = Icon::from_rgba(rgba, 32, 32) {
                let _ = self.tray.set_icon(Some(icon));
            }
            self.last_status = status.to_string();
        }
        let st_text = format_status(status, ip);
        if ip != self.last_ip || lang != self.last_lang || self.item_status.text() != st_text {
            self.item_status.set_text(&st_text);
            let _ = self.tray.set_tooltip(Some(format!("{APP_NAME} - {st_text}")));
            self.item_panel.set_enabled(!ip.is_empty());
            self.last_ip = ip.to_string();
        }
        if lang != self.last_lang {
            self.item_open.set_text(tr("m_dashboard"));
            self.item_panel.set_text(tr("m_open"));
            self.item_pair.set_text(tr("m_pair"));
            self.item_autostart.set_text(tr("m_autostart"));
            self.item_logs.set_text(tr("m_logs"));
            self.item_quit.set_text(tr("m_quit"));
            self.last_lang = lang;
        }
        if autostart_on != self.last_auto {
            self.item_autostart.set_checked(autostart_on);
            self.last_auto = autostart_on;
        }
    }
}
