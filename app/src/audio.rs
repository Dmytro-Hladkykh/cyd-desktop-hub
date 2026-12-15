//! Windows CoreAudio COM helper for reading & toggling speaker/microphone mute.
//! Initializes COM + IMMDeviceEnumerator once per poll (instead of twice).

#[derive(Debug, Default, Clone, Copy)]
pub struct MuteStates {
    pub audio_muted: Option<bool>,
    pub mic_muted: Option<bool>,
}

#[cfg(windows)]
mod win_audio {
    use super::MuteStates;
    use windows::Win32::Media::Audio::Endpoints::IAudioEndpointVolume;
    use windows::Win32::Media::Audio::{
        eCapture, eCommunications, eConsole, eRender, EDataFlow, ERole, IMMDeviceEnumerator, MMDeviceEnumerator,
    };
    use windows::Win32::System::Com::{
        CoCreateInstance, CoInitializeEx, CoUninitialize, CLSCTX_ALL, COINIT_MULTITHREADED,
    };

    struct ComGuard(bool);
    impl ComGuard {
        fn init() -> Self {
            let hr = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
            // S_OK (0) or S_FALSE (1) must be paired with CoUninitialize
            Self(hr.0 == 0 || hr.0 == 1)
        }
    }
    impl Drop for ComGuard {
        fn drop(&mut self) {
            if self.0 {
                unsafe { CoUninitialize() };
            }
        }
    }

    fn endpoint_volume(enum_: &IMMDeviceEnumerator, flow: EDataFlow, role: ERole) -> Option<IAudioEndpointVolume> {
        let dev = unsafe { enum_.GetDefaultAudioEndpoint(flow, role) }
            .or_else(|_| {
                if role != eConsole {
                    unsafe { enum_.GetDefaultAudioEndpoint(flow, eConsole) }
                } else {
                    Err(windows::core::Error::empty())
                }
            })
            .ok()?;
        unsafe { dev.Activate::<IAudioEndpointVolume>(CLSCTX_ALL, None) }.ok()
    }

    pub fn get_mute_states() -> MuteStates {
        let _com = ComGuard::init();
        let Ok(enum_) = (unsafe { CoCreateInstance::<_, IMMDeviceEnumerator>(&MMDeviceEnumerator, None, CLSCTX_ALL) })
        else {
            return MuteStates::default();
        };
        let audio_muted = endpoint_volume(&enum_, eRender, eConsole)
            .and_then(|v| unsafe { v.GetMute() }.ok())
            .map(|b| b.as_bool());
        let mic_muted = endpoint_volume(&enum_, eCapture, eCommunications)
            .and_then(|v| unsafe { v.GetMute() }.ok())
            .map(|b| b.as_bool());
        MuteStates { audio_muted, mic_muted }
    }

    pub fn toggle(flow: EDataFlow, role: ERole) -> bool {
        let _com = ComGuard::init();
        let Ok(enum_) = (unsafe { CoCreateInstance::<_, IMMDeviceEnumerator>(&MMDeviceEnumerator, None, CLSCTX_ALL) })
        else {
            return false;
        };
        let Some(epv) = endpoint_volume(&enum_, flow, role) else {
            return false;
        };
        let Ok(cur) = (unsafe { epv.GetMute() }) else {
            return false;
        };
        unsafe { epv.SetMute(!cur.as_bool(), std::ptr::null()) }.is_ok()
    }

    pub fn toggle_audio_mute() -> bool {
        toggle(eRender, eConsole)
    }

    pub fn toggle_mic_mute() -> bool {
        toggle(eCapture, eCommunications)
    }
}

pub fn get_mute_states() -> MuteStates {
    #[cfg(windows)]
    {
        return win_audio::get_mute_states();
    }
    #[cfg(not(windows))]
    {
        MuteStates::default()
    }
}

pub fn toggle_audio_mute() -> bool {
    #[cfg(windows)]
    {
        return win_audio::toggle_audio_mute();
    }
    #[cfg(not(windows))]
    {
        false
    }
}

pub fn toggle_mic_mute() -> bool {
    #[cfg(windows)]
    {
        return win_audio::toggle_mic_mute();
    }
    #[cfg(not(windows))]
    {
        false
    }
}
