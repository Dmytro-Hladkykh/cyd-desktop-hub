//! Headless tray daemon: owns `Agent`, system tray icon, single-instance listener, and IPC server.
//! Zero OpenGL/egui runs in this process; the `--ui` window is spawned on demand and destroyed on close.

use std::collections::VecDeque;
use std::process::Child;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use crate::agent::Agent;
use crate::autostart;
use crate::ipc::{DaemonEvent, IpcServer};
use crate::single_instance;
use crate::tray::{TrayAction, TrayController};

#[derive(Clone)]
struct DaemonWake {
    #[cfg(windows)]
    tid: u32,
    #[cfg(windows)]
    dirty: Arc<AtomicBool>,
    #[cfg(not(windows))]
    sig: Arc<(Mutex<bool>, std::sync::Condvar)>,
}

impl DaemonWake {
    fn new() -> Self {
        #[cfg(windows)]
        unsafe {
            use windows::Win32::System::Threading::GetCurrentThreadId;
            use windows::Win32::UI::WindowsAndMessaging::{PeekMessageW, MSG, PM_NOREMOVE};
            let mut msg = MSG::default();
            let _ = PeekMessageW(&mut msg, None, 0, 0, PM_NOREMOVE);
            Self {
                tid: GetCurrentThreadId(),
                dirty: Arc::new(AtomicBool::new(false)),
            }
        }
        #[cfg(not(windows))]
        {
            Self {
                sig: Arc::new((Mutex::new(false), std::sync::Condvar::new())),
            }
        }
    }

    fn wake(&self) {
        #[cfg(windows)]
        if !self.dirty.swap(true, Ordering::AcqRel) {
            unsafe {
                use windows::Win32::Foundation::{LPARAM, WPARAM};
                use windows::Win32::UI::WindowsAndMessaging::{PostThreadMessageW, WM_APP};
                if PostThreadMessageW(self.tid, WM_APP + 1, WPARAM(0), LPARAM(0)).is_err() {
                    self.dirty.store(false, Ordering::Release); // let the next wake try again
                }
            }
        }
        #[cfg(not(windows))]
        {
            let (lock, cv) = &*self.sig;
            let mut dirty = lock.lock().unwrap_or_else(|e| e.into_inner());
            *dirty = true;
            cv.notify_one();
        }
    }
}

pub fn run_daemon(agent: Agent, open_ui_on_start: bool, verbose: bool) {
    let wake = DaemonWake::new();
    let quitting = Arc::new(AtomicBool::new(false));
    let q_ipc = quitting.clone();
    let w_ipc = wake.clone();
    let ipc = match IpcServer::start(agent.clone(), move || {
        q_ipc.store(true, Ordering::Release);
        w_ipc.wake();
    }) {
        Ok(s) => Arc::new(s),
        Err(e) => {
            log::error!("IPC server failed to start: {e}");
            return;
        }
    };

    let tray_actions = Arc::new(Mutex::new(VecDeque::new()));
    let autostart_on = autostart::is_enabled();
    let w_tray = wake.clone();
    let tray_wake: Arc<dyn Fn() + Send + Sync> = Arc::new(move || w_tray.wake());
    let mut tray = match TrayController::new(agent.clone(), autostart_on, tray_actions.clone(), tray_wake) {
        Ok(t) => Some(t),
        Err(e) => {
            log::warn!("tray init failed: {e}");
            None
        }
    };

    let ag_cb = agent.clone();
    let ipc_cb = ipc.clone();
    let w_cb = wake.clone();
    agent.add_on_change(Arc::new(move || {
        ipc_cb.push_state(&ag_cb);
        w_cb.wake();
    }));

    let act_show = tray_actions.clone();
    let w_show = wake.clone();
    single_instance::spawn_show_listener(move || {
        act_show.lock().unwrap_or_else(|e| e.into_inner()).push_back(TrayAction::ShowDashboard);
        w_show.wake();
    });

    let agent_thread = agent.start();
    let mut ui_child: Option<(Child, Instant)> = None;

    if open_ui_on_start {
        let pairing = !agent.cfg.snapshot().paired();
        open_ui(&ipc, &mut ui_child, pairing, verbose);
    }

    let process_events = |tray: &mut Option<TrayController>, ui_child: &mut Option<(Child, Instant)>| {
        let pending: Vec<TrayAction> = {
            let mut q = tray_actions.lock().unwrap_or_else(|e| e.into_inner());
            q.drain(..).collect()
        };
        for act in pending {
            match act {
                TrayAction::ShowDashboard => open_ui(&ipc, ui_child, false, verbose),
                TrayAction::ShowPair => open_ui(&ipc, ui_child, true, verbose),
                TrayAction::Quit => {
                    if !ipc.send_event(DaemonEvent::QuitRequested) {
                        quitting.store(true, Ordering::Release);
                    }
                }
            }
        }
        let snap = agent.snapshot();
        let auto = autostart::is_enabled();
        if let Some(ref mut t) = tray {
            t.sync(&snap.status, &snap.ip, auto);
        }
    };

    #[cfg(windows)]
    {
        use windows::Win32::UI::WindowsAndMessaging::{
            DispatchMessageW, GetMessageW, PostQuitMessage, TranslateMessage, MSG, WM_APP,
        };
        let mut msg = MSG::default();
        loop {
            let ret = unsafe { GetMessageW(&mut msg, None, 0, 0) }.0;
            if ret <= 0 {
                break;
            }
            if msg.message != WM_APP + 1 {
                unsafe {
                    let _ = TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            // An open tray menu runs its own message loop inside DispatchMessageW, which drops our thread
            // message. So check the flag after every message, or the tray would stay deaf for good.
            if wake.dirty.swap(false, Ordering::AcqRel) {
                process_events(&mut tray, &mut ui_child);
                if quitting.load(Ordering::Acquire) {
                    unsafe { PostQuitMessage(0) };
                }
            }
        }
    }

    #[cfg(not(windows))]
    {
        while !quitting.load(Ordering::Acquire) {
            process_events(&mut tray, &mut ui_child);
            if quitting.load(Ordering::Acquire) {
                break;
            }
            let (lock, cv) = &*wake.sig;
            let mut dirty = lock.lock().unwrap_or_else(|e| e.into_inner());
            while !*dirty && !quitting.load(Ordering::Acquire) {
                dirty = cv.wait(dirty).unwrap_or_else(|e| e.into_inner());
            }
            *dirty = false;
        }
    }

    ipc.shutdown();
    if let Some((mut child, _)) = ui_child.take() {
        let deadline = Instant::now() + Duration::from_millis(300);
        loop {
            match child.try_wait() {
                Ok(Some(_)) => break,
                Ok(None) if Instant::now() < deadline => std::thread::sleep(Duration::from_millis(20)),
                _ => {
                    let _ = child.kill();
                    let _ = child.wait();
                    break;
                }
            }
        }
    }
    agent.stop();
    let _ = agent_thread.join();
}

fn allow_foreground(pid: u32) {
    #[cfg(windows)]
    unsafe {
        let _ = windows::Win32::UI::WindowsAndMessaging::AllowSetForegroundWindow(pid);
    }
    #[cfg(not(windows))]
    let _ = pid;
}

fn open_ui(ipc: &IpcServer, ui_child: &mut Option<(Child, Instant)>, pairing: bool, verbose: bool) {
    if let Some((child, spawned_at)) = ui_child.as_mut() {
        if let Ok(Some(_)) = child.try_wait() {
            *ui_child = None;
        } else {
            allow_foreground(child.id());
            if ipc.send_event(DaemonEvent::Focus { pairing }) {
                return;
            }
            if spawned_at.elapsed() < Duration::from_secs(3) {
                // Child process is still starting and completing IPC handshake.
                return;
            }
            let _ = child.kill();
            let _ = child.wait();
            *ui_child = None;
        }
    }

    let Ok(exe) = std::env::current_exe() else { return };
    let mut cmd = std::process::Command::new(exe);
    cmd.args([
        "--ui",
        "--ipc-port",
        &ipc.port().to_string(),
        "--ipc-mode",
        if pairing { "pairing" } else { "dashboard" },
    ])
    .env("CYD_IPC_TOKEN", ipc.token());
    if verbose {
        cmd.arg("--verbose");
    }
    match cmd.spawn() {
        Ok(child) => {
            allow_foreground(child.id());
            *ui_child = Some((child, Instant::now()));
        }
        Err(e) => log::error!("failed to spawn UI process: {e}"),
    }
}
