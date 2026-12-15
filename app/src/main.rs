#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod agent;
mod audio;
mod autostart;
mod board;
mod config;
mod discord;
mod i18n;
mod icon;
mod macros;
mod media;
mod single_instance;
mod telemetry;
mod tray;
mod ui;
mod utils;
mod valorant;
mod winsensors;

use std::sync::Arc;
use std::time::Duration;

use crate::agent::Agent;
use crate::config::{init_logging, SharedConfig, APP_NAME, APP_VERSION};
use crate::i18n::{set_lang, system_lang, tr};

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let background = args.iter().any(|a| a == "--background");
    let headless = args.iter().any(|a| a == "--headless");
    let verbose = args.iter().any(|a| a == "--verbose");
    let sensor_smoke = args.iter().any(|a| a == "--sensor-smoke");

    #[cfg(windows)]
    if verbose || headless || sensor_smoke {
        unsafe {
            let _ = windows::Win32::System::Console::AttachConsole(
                windows::Win32::System::Console::ATTACH_PARENT_PROCESS,
            );
        }
    }

    if sensor_smoke {
        run_sensor_smoke();
        return;
    }

    init_windows_runtime();
    init_logging(verbose);

    let cfg = SharedConfig::load();
    let snap = cfg.snapshot();
    set_lang(if snap.lang.is_empty() { system_lang() } else { &snap.lang });

    let _guard = match single_instance::acquire() {
        Some(g) => g,
        None => {
            if !background && !single_instance::signal_existing_show() {
                show_already_running();
            }
            return;
        }
    };

    log::info!("{APP_NAME} {APP_VERSION} starting (paired={})", snap.paired());
    disable_power_throttling();

    let agent = Agent::new(cfg, Arc::new(|| {}));

    if headless {
        let h = agent.start();
        let _ = h.join();
        return;
    }

    let start_visible = !snap.paired() || !background;
    if let Err(e) = ui::run_gui(agent, start_visible) {
        log::error!("GUI exited with error: {e}");
    }
}

fn run_sensor_smoke() {
    let mut t = telemetry::Telemetry::new();
    println!("sensors: {}", t.sensor_summary());
    for i in 0..3 {
        let s = t.sample();
        println!(
            "tick {i}: cpu={:.1}% ({:.1}C src={}) gpu={:.1}% ({:.1}C) ram={:.1}% ({})",
            s.cpu, s.cpu_t, t.cpu_temp_source, s.gpu, s.gpu_t, s.ram, s.ram_gb
        );
        std::thread::sleep(Duration::from_millis(500));
    }
}

fn init_windows_runtime() {
    #[cfg(windows)]
    unsafe {
        use windows::Win32::UI::HiDpi::{SetProcessDpiAwareness, PROCESS_SYSTEM_DPI_AWARE};
        let _ = SetProcessDpiAwareness(PROCESS_SYSTEM_DPI_AWARE);
    }
}

/// Opt out of Windows 11 EcoQoS efficiency throttling so tray-only background polling stays under the board's 5s timeout.
fn disable_power_throttling() {
    #[cfg(windows)]
    unsafe {
        use windows::Win32::System::Threading::{
            GetCurrentProcess, ProcessPowerThrottling, SetProcessInformation, PROCESS_POWER_THROTTLING_CURRENT_VERSION,
            PROCESS_POWER_THROTTLING_EXECUTION_SPEED, PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
            PROCESS_POWER_THROTTLING_STATE,
        };
        let state = PROCESS_POWER_THROTTLING_STATE {
            Version: PROCESS_POWER_THROTTLING_CURRENT_VERSION,
            ControlMask: PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
            StateMask: 0,
        };
        if SetProcessInformation(
            GetCurrentProcess(),
            ProcessPowerThrottling,
            &state as *const _ as *const _,
            std::mem::size_of::<PROCESS_POWER_THROTTLING_STATE>() as u32,
        )
        .is_err()
        {
            log::info!("power throttling opt-out unavailable");
        }
    }
}

fn show_already_running() {
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        use windows::core::PCWSTR;
        use windows::Win32::UI::WindowsAndMessaging::{MessageBoxW, MB_ICONINFORMATION};

        let text: Vec<u16> = std::ffi::OsStr::new(tr("already")).encode_wide().chain(std::iter::once(0)).collect();
        let title: Vec<u16> = std::ffi::OsStr::new(APP_NAME).encode_wide().chain(std::iter::once(0)).collect();
        unsafe {
            MessageBoxW(None, PCWSTR(text.as_ptr()), PCWSTR(title.as_ptr()), MB_ICONINFORMATION);
        }
        return;
    }
    #[cfg(not(windows))]
    {
        println!("{}", tr("already"));
    }
}
