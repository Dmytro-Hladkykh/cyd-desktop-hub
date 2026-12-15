#[cfg(windows)]
pub struct SingleInstance {
    handle: windows::Win32::Foundation::HANDLE,
}

#[cfg(windows)]
unsafe impl Send for SingleInstance {}

#[cfg(windows)]
impl Drop for SingleInstance {
    fn drop(&mut self) {
        if !self.handle.is_invalid() {
            unsafe {
                let _ = windows::Win32::Foundation::CloseHandle(self.handle);
            }
        }
    }
}

#[cfg(not(windows))]
pub struct SingleInstance {
    _file: std::fs::File,
}

const MUTEX_NAME: &str = "Local\\CYDDesktopHubAgent";
#[cfg(windows)]
const SHOW_EVENT_NAME: &str = "Local\\CYDDesktopHubShow";

pub fn acquire() -> Option<SingleInstance> {
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        use windows::core::PCWSTR;
        use windows::Win32::Foundation::{CloseHandle, GetLastError, ERROR_ALREADY_EXISTS};
        use windows::Win32::System::Threading::CreateMutexW;

        let name: Vec<u16> = std::ffi::OsStr::new(MUTEX_NAME)
            .encode_wide()
            .chain(std::iter::once(0))
            .collect();
        let handle = unsafe { CreateMutexW(None, false, PCWSTR(name.as_ptr())) }.ok()?;
        if unsafe { GetLastError() } == ERROR_ALREADY_EXISTS {
            unsafe { let _ = CloseHandle(handle); }
            return None;
        }
        Some(SingleInstance { handle })
    }
    #[cfg(not(windows))]
    {
        let lock_path = crate::config::data_dir().join("CYDDesktopHubAgent.lock");
        let file = std::fs::OpenOptions::new().create(true).write(true).open(lock_path).ok()?;
        Some(SingleInstance { _file: file })
    }
}

/// Signal the already-running instance to show & focus its Control Center window.
pub fn signal_existing_show() -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        use windows::core::PCWSTR;
        use windows::Win32::Foundation::CloseHandle;
        use windows::Win32::System::Threading::{OpenEventW, SetEvent, EVENT_MODIFY_STATE};

        let name: Vec<u16> = std::ffi::OsStr::new(SHOW_EVENT_NAME)
            .encode_wide()
            .chain(std::iter::once(0))
            .collect();
        if let Ok(h) = unsafe { OpenEventW(EVENT_MODIFY_STATE, false, PCWSTR(name.as_ptr())) } {
            let ok = unsafe { SetEvent(h).is_ok() };
            unsafe { let _ = CloseHandle(h); }
            return ok;
        }
        false
    }
    #[cfg(not(windows))]
    {
        let _ = MUTEX_NAME;
        false
    }
}

/// Background waiter that fires `on_show` whenever a second launch signals the show event.
#[cfg(windows)]
pub fn spawn_show_listener<F: Fn() + Send + 'static>(on_show: F) {
    use std::os::windows::ffi::OsStrExt;
    use windows::core::PCWSTR;
    use windows::Win32::Foundation::WAIT_OBJECT_0;
    use windows::Win32::System::Threading::{CreateEventW, WaitForSingleObject, INFINITE};

    let name: Vec<u16> = std::ffi::OsStr::new(SHOW_EVENT_NAME)
        .encode_wide()
        .chain(std::iter::once(0))
        .collect();
    let Ok(h) = (unsafe { CreateEventW(None, false, false, PCWSTR(name.as_ptr())) }) else {
        return;
    };
    let raw = h.0 as usize;
    std::thread::Builder::new()
        .name("show-listen".into())
        .spawn(move || {
            let handle = windows::Win32::Foundation::HANDLE(raw as *mut _);
            loop {
                let rc = unsafe { WaitForSingleObject(handle, INFINITE) };
                if rc == WAIT_OBJECT_0 {
                    on_show();
                } else {
                    break;
                }
            }
        })
        .ok();
}

#[cfg(not(windows))]
pub fn spawn_show_listener<F: Fn() + Send + 'static>(_on_show: F) {}
