#[cfg(windows)]
const RUN_KEY: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
#[cfg(windows)]
const VALUE_NAME: &str = "CYD Desktop Hub";

#[cfg(windows)]
fn to_wide(s: &str) -> Vec<u16> {
    use std::os::windows::ffi::OsStrExt;
    std::ffi::OsStr::new(s).encode_wide().chain(std::iter::once(0)).collect()
}

pub fn is_enabled() -> bool {
    #[cfg(windows)]
    {
        use windows::core::PCWSTR;
        use windows::Win32::System::Registry::{
            RegCloseKey, RegOpenKeyExW, RegQueryValueExW, HKEY, HKEY_CURRENT_USER, KEY_READ, REG_VALUE_TYPE,
        };
        let sub = to_wide(RUN_KEY);
        let val = to_wide(VALUE_NAME);
        let mut hkey = HKEY::default();
        let ok = unsafe { RegOpenKeyExW(HKEY_CURRENT_USER, PCWSTR(sub.as_ptr()), 0, KEY_READ, &mut hkey).0 == 0 };
        if !ok {
            return false;
        }
        let mut ty = REG_VALUE_TYPE::default();
        let mut len = 0u32;
        let exists = unsafe {
            RegQueryValueExW(hkey, PCWSTR(val.as_ptr()), None, Some(&mut ty), None, Some(&mut len)).0 == 0 && len > 2
        };
        unsafe { let _ = RegCloseKey(hkey); }
        exists
    }
    #[cfg(not(windows))]
    {
        false
    }
}

pub fn set_enabled(enabled: bool) -> std::io::Result<()> {
    #[cfg(windows)]
    {
        use windows::core::PCWSTR;
        use windows::Win32::System::Registry::{
            RegCloseKey, RegCreateKeyExW, RegDeleteValueW, RegSetValueExW, HKEY, HKEY_CURRENT_USER, KEY_SET_VALUE,
            REG_OPTION_NON_VOLATILE, REG_SZ,
        };
        let sub = to_wide(RUN_KEY);
        let val = to_wide(VALUE_NAME);
        let mut hkey = HKEY::default();
        let create_rc = unsafe {
            RegCreateKeyExW(
                HKEY_CURRENT_USER,
                PCWSTR(sub.as_ptr()),
                0,
                PCWSTR::null(),
                REG_OPTION_NON_VOLATILE,
                KEY_SET_VALUE,
                None,
                &mut hkey,
                None,
            )
        };
        if create_rc.0 != 0 {
            return Err(std::io::Error::new(
                std::io::ErrorKind::PermissionDenied,
                format!("RegCreateKeyExW failed: {}", create_rc.0),
            ));
        }
        let res = if enabled {
            let exe = std::env::current_exe()?;
            let cmd = format!("\"{}\" --background", exe.display());
            let wcmd = to_wide(&cmd);
            let bytes = unsafe { std::slice::from_raw_parts(wcmd.as_ptr() as *const u8, wcmd.len() * 2) };
            let set_rc = unsafe { RegSetValueExW(hkey, PCWSTR(val.as_ptr()), 0, REG_SZ, Some(bytes)) };
            if set_rc.0 == 0 {
                Ok(())
            } else {
                Err(std::io::Error::new(
                    std::io::ErrorKind::PermissionDenied,
                    format!("RegSetValueExW failed: {}", set_rc.0),
                ))
            }
        } else {
            let _ = unsafe { RegDeleteValueW(hkey, PCWSTR(val.as_ptr())) };
            Ok(())
        };
        unsafe { let _ = RegCloseKey(hkey); }
        return res;
    }
    #[cfg(not(windows))]
    {
        let _ = enabled;
        Ok(())
    }
}
