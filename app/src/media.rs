//! Windows SMTC (GlobalSystemMediaTransportControls) watcher + RGB565 56x56 album art encoder.
//! Single Mutex protects both snapshot and art (fixing unlocked art race).
#![cfg_attr(not(windows), allow(dead_code))]

use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};
#[cfg(windows)]
use std::time::{SystemTime, UNIX_EPOCH};

use image::imageops::FilterType;
use serde::Serialize;

#[cfg(windows)]
use crate::utils::board_text;

#[cfg(windows)]
pub const ART_SIZE: u32 = 56;
#[cfg(windows)]
const MAX_TITLE_LEN: usize = 46;
#[cfg(windows)]
const MAX_ARTIST_LEN: usize = 34;
const MAX_MEDIA_SEC: u32 = 36_000;
const WINRT_TICKS_PER_SEC: f64 = 10_000_000.0;
const WINRT_EPOCH_DIFF_SEC: f64 = 11_644_473_600.0; // 1601-01-01 -> 1970-01-01
#[cfg(windows)]
const ART_MAX_RAW_BYTES: usize = 4 * 1024 * 1024;
#[cfg(windows)]
const ART_MAX_RETRIES: u32 = 3;

#[derive(Debug, Clone, Serialize)]
pub struct MediaPayload {
    pub title: String,
    pub artist: String,
    pub playing: bool,
    pub pos: u32,
    pub dur: u32,
}

#[derive(Clone)]
struct MediaSnap {
    title: String,
    artist: String,
    playing: bool,
    pos_f: f64,
    dur: u32,
    rate: f64,
    at: Instant,
}

#[derive(Default)]
struct Inner {
    enabled: bool,
    snap: Option<MediaSnap>,
    art_key: Option<(String, String)>,
    art_bytes: Vec<u8>,
    art_tries: u32,
}

/// Center-crop and convert raw image bytes into LVGL RGB565 (LV_COLOR_16_SWAP=1, big-endian).
pub fn encode_album_art(raw: &[u8], size: u32) -> Vec<u8> {
    if raw.is_empty() {
        return Vec::new();
    }
    let Ok(im) = image::load_from_memory(raw) else {
        return Vec::new();
    };
    let rgb = im.resize_to_fill(size, size, FilterType::Lanczos3).to_rgb8();
    let mut out = Vec::with_capacity((size * size * 2) as usize);
    for p in rgb.pixels() {
        let [r, g, b] = p.0;
        let v: u16 = (((r as u16) & 0xF8) << 8) | (((g as u16) & 0xFC) << 3) | ((b as u16) >> 3);
        out.push((v >> 8) as u8);
        out.push((v & 0xFF) as u8);
    }
    out
}

/// Extrapolate SMTC timeline position using WinRT universal_time ticks (100ns since 1601-01-01).
pub fn extrapolate_timeline_pos(pos_ticks: i64, last_upd_ticks: i64, playing: bool, rate: f64, now_unix: f64) -> f64 {
    let mut pos = (pos_ticks.max(0) as f64) / WINRT_TICKS_PER_SEC;
    if playing && last_upd_ticks > 0 {
        let upd_ts = (last_upd_ticks as f64) / WINRT_TICKS_PER_SEC - WINRT_EPOCH_DIFF_SEC;
        if upd_ts > 946_684_800.0 {
            let elapsed = now_unix - upd_ts;
            if elapsed > 0.0 && elapsed < 86_400.0 {
                pos += elapsed * rate;
            }
        }
    }
    pos.max(0.0)
}

#[derive(Clone)]
pub struct MediaWatcher {
    inner: Arc<Mutex<Inner>>,
    stop: Arc<AtomicBool>,
    wake: Arc<(Mutex<bool>, Condvar)>,
}

impl MediaWatcher {
    pub fn new() -> Self {
        Self {
            inner: Arc::new(Mutex::new(Inner::default())),
            stop: Arc::new(AtomicBool::new(false)),
            wake: Arc::new((Mutex::new(false), Condvar::new())),
        }
    }

    pub fn set_enabled(&self, enabled: bool) {
        let changed = {
            let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
            let ch = g.enabled != enabled;
            g.enabled = enabled;
            if !enabled {
                g.snap = None;
                g.art_key = None;
                g.art_bytes.clear();
                g.art_tries = 0;
            }
            ch
        };
        if changed {
            self.nudge();
        }
    }

    pub fn nudge(&self) {
        let (lock, cvar) = &*self.wake;
        *lock.lock().unwrap_or_else(|e| e.into_inner()) = true;
        cvar.notify_all();
    }

    pub fn stop(&self) {
        self.stop.store(true, Ordering::Relaxed);
        self.nudge();
    }

    pub fn latest(&self) -> Option<MediaPayload> {
        let snap = self.inner.lock().unwrap_or_else(|e| e.into_inner()).snap.clone()?;
        let mut pos = snap.pos_f;
        if snap.playing {
            pos += snap.at.elapsed().as_secs_f64() * snap.rate;
        }
        if snap.dur > 0 && pos > snap.dur as f64 {
            pos = snap.dur as f64;
        }
        Some(MediaPayload {
            title: snap.title,
            artist: snap.artist,
            playing: snap.playing,
            pos: (pos as u32).min(MAX_MEDIA_SEC),
            dur: snap.dur.min(MAX_MEDIA_SEC),
        })
    }

    pub fn art_snapshot(&self) -> (Option<(String, String)>, Vec<u8>) {
        let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        (g.art_key.clone(), g.art_bytes.clone())
    }

    pub fn start(&self) -> std::thread::JoinHandle<()> {
        let me = self.clone();
        std::thread::Builder::new()
            .name("media".into())
            .spawn(move || me.run_loop())
            .expect("spawn media thread")
    }

    fn wait_or_wake(&self, dur: Duration) -> bool {
        let (lock, cvar) = &*self.wake;
        let mut w = lock.lock().unwrap_or_else(|e| e.into_inner());
        if *w {
            *w = false;
            return true;
        }
        let (mut w2, _) = cvar.wait_timeout(w, dur).unwrap_or_else(|e| e.into_inner());
        let woke = *w2;
        *w2 = false;
        woke
    }

    #[cfg(not(windows))]
    fn run_loop(&self) {
        while !self.stop.load(Ordering::Relaxed) {
            self.wait_or_wake(Duration::from_secs(3));
        }
    }

    #[cfg(windows)]
    fn run_loop(&self) {
        use windows::Media::Control::{
            GlobalSystemMediaTransportControlsSessionManager as SmtcMgr,
            GlobalSystemMediaTransportControlsSessionPlaybackStatus as PbStatus,
        };
        use windows::Storage::Streams::DataReader;

        // ComGuard declared BEFORE `mgr` so WinRT objects release before CoUninitialize().
        let _com = crate::utils::ComGuard::init_mta();
        let mut mgr: Option<SmtcMgr> = None;

        while !self.stop.load(Ordering::Relaxed) {
            let enabled = self.inner.lock().unwrap_or_else(|e| e.into_inner()).enabled;
            if !enabled {
                mgr = None;
                self.wait_or_wake(Duration::from_secs(3));
                continue;
            }

            if mgr.is_none() {
                mgr = SmtcMgr::RequestAsync().ok().and_then(|op| op.get().ok());
            }

            let mut playing_now = false;
            if let Some(ref m) = mgr {
                match m.GetCurrentSession() {
                    Ok(session) => {
                        let props = session.TryGetMediaPropertiesAsync().ok().and_then(|op| op.get().ok());
                        if let Some(props) = props {
                            let raw_title = props.Title().map(|s| s.to_string()).unwrap_or_default();
                            let title = board_text(&raw_title, MAX_TITLE_LEN);
                            if title.is_empty() {
                                let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                                g.snap = None;
                                g.art_key = None;
                                g.art_bytes.clear();
                                g.art_tries = 0;
                            } else {
                                let raw_artist = props.Artist().map(|s| s.to_string()).unwrap_or_default();
                                let artist = board_text(&raw_artist, MAX_ARTIST_LEN);
                                let key = (title.clone(), artist.clone());

                                let (need_art, is_new_key) = {
                                    let g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                                    if g.art_key.as_ref() != Some(&key) {
                                        (true, true)
                                    } else {
                                        (g.art_bytes.is_empty() && g.art_tries < ART_MAX_RETRIES, false)
                                    }
                                };

                                if need_art {
                                    let bytes = props
                                        .Thumbnail()
                                        .ok()
                                        .and_then(|t| t.OpenReadAsync().ok()?.get().ok())
                                        .and_then(|stream| {
                                            let sz = stream.Size().ok()? as usize;
                                            if sz == 0 || sz > ART_MAX_RAW_BYTES {
                                                return None;
                                            }
                                            let reader = DataReader::CreateDataReader(&stream).ok()?;
                                            let loaded = reader.LoadAsync(sz as u32).ok()?.get().ok()? as usize;
                                            let mut raw = vec![0u8; loaded];
                                            reader.ReadBytes(&mut raw).ok()?;
                                            Some(encode_album_art(&raw, ART_SIZE))
                                        })
                                        .unwrap_or_default();

                                    let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                                    if g.enabled {
                                        if is_new_key {
                                            g.art_key = Some(key);
                                            g.art_bytes = bytes;
                                            g.art_tries = 1;
                                        } else {
                                            g.art_tries += 1;
                                            if !bytes.is_empty() {
                                                g.art_bytes = bytes;
                                            }
                                        }
                                    }
                                }

                                let pb = session.GetPlaybackInfo().ok();
                                let playing = pb
                                    .as_ref()
                                    .and_then(|p| p.PlaybackStatus().ok())
                                    .map_or(false, |s| s == PbStatus::Playing);
                                let rate = pb
                                    .as_ref()
                                    .and_then(|p| p.PlaybackRate().ok())
                                    .and_then(|r| r.Value().ok())
                                    .filter(|&r| (0.1..=4.0).contains(&r))
                                    .unwrap_or(1.0);
                                let tl = session.GetTimelineProperties().ok();
                                let dur = tl
                                    .as_ref()
                                    .and_then(|t| t.EndTime().ok())
                                    .map(|ts| ((ts.Duration.max(0) as f64) / WINRT_TICKS_PER_SEC) as u32)
                                    .unwrap_or(0);
                                let pos_ticks = tl.as_ref().and_then(|t| t.Position().ok()).map(|t| t.Duration).unwrap_or(0);
                                let upd_ticks = tl
                                    .as_ref()
                                    .and_then(|t| t.LastUpdatedTime().ok())
                                    .map(|dt| dt.UniversalTime)
                                    .unwrap_or(0);
                                let now_unix = SystemTime::now()
                                    .duration_since(UNIX_EPOCH)
                                    .map(|d| d.as_secs_f64())
                                    .unwrap_or(0.0);
                                let mut pos_f = extrapolate_timeline_pos(pos_ticks, upd_ticks, playing, rate, now_unix);
                                if dur > 0 && pos_f > dur as f64 {
                                    pos_f = dur as f64;
                                }
                                playing_now = playing;
                                let snap = MediaSnap {
                                    title,
                                    artist,
                                    playing,
                                    pos_f: pos_f.min(MAX_MEDIA_SEC as f64),
                                    dur: dur.min(MAX_MEDIA_SEC),
                                    rate,
                                    at: Instant::now(),
                                };
                                let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                                g.snap = if g.enabled { Some(snap) } else { None };
                            }
                        }
                    }
                    Err(e) => {
                        // S_OK (0) just means no media player is currently active; only reset mgr on real COM/RPC errors
                        if e.code().0 != 0 {
                            mgr = None;
                        }
                        let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
                        g.snap = None;
                        g.art_key = None;
                        g.art_bytes.clear();
                        g.art_tries = 0;
                    }
                }
            }

            let delay = if playing_now { Duration::from_secs(1) } else { Duration::from_secs(3) };
            if self.wait_or_wake(delay) && !self.stop.load(Ordering::Relaxed) {
                std::thread::sleep(Duration::from_millis(250));
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_timeline_extrapolation() {
        let now_unix = 1_700_000_010.0;
        let upd_ticks = ((1_700_000_000.0 + WINRT_EPOCH_DIFF_SEC) * WINRT_TICKS_PER_SEC) as i64;
        let pos = extrapolate_timeline_pos(30 * 10_000_000, upd_ticks, true, 1.5, now_unix);
        assert!((pos - 45.0).abs() < 0.01);
        // Paused does not extrapolate
        let paused = extrapolate_timeline_pos(30 * 10_000_000, upd_ticks, false, 1.5, now_unix);
        assert!((paused - 30.0).abs() < 0.01);
    }

    #[test]
    fn test_encode_album_art_rgb565_swapped() {
        let mut img = image::RgbImage::new(2, 2);
        for p in img.pixels_mut() {
            *p = image::Rgb([0xF8, 0x00, 0x00]); // pure red -> RGB565 0xF800 -> BE [0xF8, 0x00]
        }
        let mut png = std::io::Cursor::new(Vec::new());
        img.write_to(&mut png, image::ImageFormat::Png).unwrap();
        let out = encode_album_art(&png.into_inner(), 4);
        assert_eq!(out.len(), 4 * 4 * 2);
        assert_eq!(&out[0..2], &[0xF8, 0x00]);
    }
}
