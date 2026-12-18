#![cfg_attr(all(windows, not(debug_assertions)), windows_subsystem = "windows")]

mod agent;
mod audio;
mod autostart;
mod board;
mod config;
mod daemon;
mod discord;
mod feeds;
mod i18n;
mod icon;
mod ipc;
mod macros;
mod media;
mod protocol_gen;
#[cfg(test)]
mod protocol_tests;
mod single_instance;
mod telemetry;
mod tray;
mod ui;
mod updater;
mod utils;
mod valorant;
mod winsensors;
mod ws;

use std::time::Duration;

use crate::agent::Agent;
use crate::config::{init_logging, SharedConfig, APP_NAME, APP_VERSION};
use crate::i18n::{set_lang, system_lang, tr};

fn main() {
    let args: Vec<String> = std::env::args().collect();
    let background = args.iter().any(|a| a == "--background");
    let headless = args.iter().any(|a| a == "--headless");
    let ui_child = args.iter().any(|a| a == "--ui");
    let verbose = args.iter().any(|a| a == "--verbose");
    let sensor_smoke = args.iter().any(|a| a == "--sensor-smoke");
    let after_update = args.iter().any(|a| a == "--after-update");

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

    if ui_child {
        if verbose {
            init_ui_stderr_log();
        }
        let port = arg_val(&args, "--ipc-port").and_then(|s| s.parse::<u16>().ok()).unwrap_or(0);
        let pairing = arg_val(&args, "--ipc-mode").is_some_and(|s| s == "pairing");
        let token = std::env::var("CYD_IPC_TOKEN").unwrap_or_default();
        if port == 0 || token.is_empty() {
            return;
        }
        if let Err(e) = ui::run_ui_process(port, token, pairing) {
            log::error!("UI process exited with error: {e}");
            eprintln!("UI process exited with error: {e}");
        }
        return;
    }

    init_logging(verbose);

    let cfg = SharedConfig::load();
    let snap = cfg.snapshot();
    set_lang(if snap.lang.is_empty() { system_lang() } else { &snap.lang });

    let _guard = {
        let mut acquired = single_instance::acquire();
        if acquired.is_none() && after_update {
            // Wait briefly for the previous daemon instance to exit and release its mutex.
            for _ in 0..60 {
                std::thread::sleep(Duration::from_millis(150));
                acquired = single_instance::acquire();
                if acquired.is_some() {
                    break;
                }
            }
        }
        match acquired {
            Some(g) => g,
            None => {
                if !background && !single_instance::signal_existing_show() {
                    show_already_running();
                }
                return;
            }
        }
    };
    updater::cleanup_old_exe(after_update);

    log::info!("{APP_NAME} {APP_VERSION} starting (paired={})", snap.paired());
    disable_power_throttling();

    let agent = Agent::new(cfg);

    if headless {
        let h = agent.start();
        let _ = h.join();
        return;
    }

    let open_ui_on_start = !snap.paired() || !background;
    daemon::run_daemon(agent, open_ui_on_start, verbose);
}

fn arg_val<'a>(args: &'a [String], flag: &str) -> Option<&'a str> {
    args.windows(2).find(|w| w[0] == flag).map(|w| w[1].as_str())
}

fn init_ui_stderr_log() {
    struct StderrLogger;
    impl log::Log for StderrLogger {
        fn enabled(&self, m: &log::Metadata) -> bool {
            m.level() <= log::Level::Debug
        }
        fn log(&self, r: &log::Record) {
            if self.enabled(r.metadata()) {
                eprintln!("[ui {}] {}", r.level(), r.args());
            }
        }
        fn flush(&self) {}
    }
    static LOGGER: StderrLogger = StderrLogger;
    if log::set_logger(&LOGGER).is_ok() {
        log::set_max_level(log::LevelFilter::Debug);
    }
}

fn run_sensor_smoke() {
    let mut t = telemetry::Telemetry::new();
    for i in 0..3 {
        let s = t.sample();
        if i == 0 {
            println!("sensors: {}", t.sensor_summary());
        }
        println!(
            "tick {i}: cpu={:.1}% ({:.1}C src={}) gpu={:.1}% ({:.1}C) ram={:.1}% ({})",
            s.cpu, s.cpu_t, t.cpu_temp_source, s.gpu, s.gpu_t, s.ram, s.ram_gb
        );
        std::thread::sleep(Duration::from_millis(500));
    }
}

/// Opt out of Windows 11 EcoQoS efficiency throttling so tray-only background WS stays responsive.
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
        use windows::core::PCWSTR;
        use windows::Win32::UI::WindowsAndMessaging::{MessageBoxW, MB_ICONINFORMATION};

        let text = crate::utils::to_wide(tr("already"));
        let title = crate::utils::to_wide(APP_NAME);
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
