//! System tray icon & menu (`tray-icon`). Updates HICON only when status changes.

use std::collections::VecDeque;
use std::sync::{Arc, Mutex};

use tray_icon::menu::{CheckMenuItem, Menu, MenuEvent, MenuId, MenuItem, PredefinedMenuItem};
use tray_icon::{Icon, MouseButton, TrayIcon, TrayIconBuilder, TrayIconEvent};

use crate::autostart;
use crate::config::APP_NAME;
use crate::i18n::tr;
use crate::icon::render_rgba;
use crate::utils::format_status;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TrayAction {
    ShowDashboard,
    ShowPair,
    OpenWebPanel,
    ToggleAutostart,
    OpenLogs,
    Quit,
}

pub struct TrayController {
    tray: TrayIcon,
    last_status: String,
    last_ip: String,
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
        initial_status: &str,
        initial_ip: &str,
        autostart_on: bool,
        actions: Arc<Mutex<VecDeque<TrayAction>>>,
        wake_ui: Arc<dyn Fn(bool) + Send + Sync>,
    ) -> Result<Self, String> {
        let menu = Menu::new();
        let item_status = MenuItem::new(format_status(initial_status, initial_ip), false, None);
        let item_open = MenuItem::new(tr("m_dashboard"), true, None);
        let item_panel = MenuItem::new(tr("m_open"), !initial_ip.is_empty(), None);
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

        let rgba = render_rgba(32, Some(initial_status));
        let icon = Icon::from_rgba(rgba, 32, 32).map_err(|e| e.to_string())?;
        let tooltip = format!("{APP_NAME} - {}", format_status(initial_status, initial_ip));

        let tray = TrayIconBuilder::new()
            .with_menu(Box::new(menu))
            .with_tooltip(tooltip)
            .with_icon(icon)
            .build()
            .map_err(|e| e.to_string())?;

        // Background listeners for menu & icon click events -> wake UI immediately even when hidden
        let id_open: MenuId = item_open.id().clone();
        let id_panel: MenuId = item_panel.id().clone();
        let id_pair: MenuId = item_pair.id().clone();
        let id_auto: MenuId = item_autostart.id().clone();
        let id_logs: MenuId = item_logs.id().clone();
        let id_quit: MenuId = item_quit.id().clone();

        let act_m = actions.clone();
        let wake_m = wake_ui.clone();
        std::thread::Builder::new()
            .name("tray-menu".into())
            .spawn(move || {
                let rx = MenuEvent::receiver();
                while let Ok(ev) = rx.recv() {
                    let action = if ev.id == id_open {
                        Some((TrayAction::ShowDashboard, true))
                    } else if ev.id == id_panel {
                        Some((TrayAction::OpenWebPanel, false))
                    } else if ev.id == id_pair {
                        Some((TrayAction::ShowPair, true))
                    } else if ev.id == id_auto {
                        Some((TrayAction::ToggleAutostart, false))
                    } else if ev.id == id_logs {
                        Some((TrayAction::OpenLogs, false))
                    } else if ev.id == id_quit {
                        Some((TrayAction::Quit, false))
                    } else {
                        None
                    };
                    if let Some((a, show_win)) = action {
                        act_m.lock().unwrap_or_else(|e| e.into_inner()).push_back(a);
                        wake_m(show_win);
                        if a == TrayAction::Quit {
                            break;
                        }
                    }
                }
            })
            .ok();

        std::thread::Builder::new()
            .name("tray-click".into())
            .spawn(move || {
                let rx = TrayIconEvent::receiver();
                while let Ok(ev) = rx.recv() {
                    let clicked = matches!(
                        ev,
                        TrayIconEvent::DoubleClick { button: MouseButton::Left, .. }
                            | TrayIconEvent::Click {
                                button: MouseButton::Left,
                                button_state: tray_icon::MouseButtonState::Up,
                                ..
                            }
                    );
                    if clicked {
                        actions.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::ShowDashboard);
                        wake_ui(true);
                    }
                }
            })
            .ok();

        Ok(Self {
            tray,
            last_status: initial_status.to_string(),
            last_ip: initial_ip.to_string(),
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
        if status != self.last_status {
            let rgba = render_rgba(32, Some(status));
            if let Ok(icon) = Icon::from_rgba(rgba, 32, 32) {
                let _ = self.tray.set_icon(Some(icon));
            }
            self.last_status = status.to_string();
        }
        let st_text = format_status(status, ip);
        if ip != self.last_ip || self.item_status.text() != st_text {
            self.item_status.set_text(&st_text);
            let _ = self.tray.set_tooltip(Some(format!("{APP_NAME} - {st_text}")));
            self.item_panel.set_enabled(!ip.is_empty());
            self.last_ip = ip.to_string();
        }
        self.item_open.set_text(tr("m_dashboard"));
        self.item_panel.set_text(tr("m_open"));
        self.item_pair.set_text(tr("m_pair"));
        self.item_autostart.set_text(tr("m_autostart"));
        self.item_autostart.set_checked(autostart_on);
        self.item_logs.set_text(tr("m_logs"));
        self.item_quit.set_text(tr("m_quit"));
        let _ = autostart::is_enabled; // keep import used across cfg
    }
}
