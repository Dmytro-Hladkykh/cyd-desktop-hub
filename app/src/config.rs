use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use serde_json::Value;

use crate::utils::normalize_host;

pub const APP_NAME: &str = "CYD Desktop Hub";
pub const APP_VERSION: &str = env!("CYD_APP_VERSION");
const LOG_MAX_BYTES: u64 = 512_000;
const LOG_BACKUPS: usize = 2;
/// Seconds per screen, the same limits as on the board.
pub const SLIDE_SECS: std::ops::RangeInclusive<i64> = 3..=3600;

pub fn data_dir() -> PathBuf {
    let base = std::env::var_os("APPDATA")
        .map(PathBuf::from)
        .or_else(|| {
            std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".config"))
        })
        .unwrap_or_else(|| PathBuf::from("."));
    let dir = base.join(APP_NAME);
    let _ = fs::create_dir_all(&dir);
    dir
}

pub fn config_path() -> PathBuf {
    data_dir().join("config.json")
}

pub fn cache_path() -> PathBuf {
    data_dir().join("valorant_cache.json")
}

pub fn feeds_cache_path() -> PathBuf {
    data_dir().join("feeds_cache.json")
}

pub fn log_path() -> PathBuf {
    data_dir().join("agent.log")
}

/// Persisted settings — matches the exact JSON keys of the previous Python companion
/// so upgrading preserves board pairing and Discord tokens seamlessly.
/// shortcut: Windows ignores POSIX 0o600 mode bits; tokens rely on %APPDATA% user ACLs (no DPAPI).
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ConfigData {
    pub ip: String,
    pub id: String,
    pub token: String,
    /// VALORANT Live Match stats are OFF by default (opt-in inside Integrations).
    pub live: bool,
    /// Board slideshow: sent to the board after every connect.
    pub slideshow: bool,
    pub slide_secs: i64,
    pub lang: String,
    pub discord_id: String,
    pub discord_secret: String,
    pub discord_token: String,
    pub discord_refresh: String,
    pub discord_expires: i64,
    pub riot_region: String,
    pub riot_name: String,
    pub riot_tag: String,
    pub henrik_key: String,
    /// EcoFlow developer keys. The board gets a copy to read the station while the PC is off.
    pub eco_access: String,
    pub eco_secret: String,
    pub eco_sn: String,
    /// API region where the station was found, -1 = not looked up yet.
    pub eco_host: i64,
    /// The board does not have the latest keys yet.
    pub eco_pending: bool,
    pub board_variant: String,
}

impl Default for ConfigData {
    fn default() -> Self {
        Self {
            ip: String::new(),
            id: String::new(),
            token: String::new(),
            live: false,
            slideshow: false,
            slide_secs: 15,
            lang: String::new(),
            discord_id: String::new(),
            discord_secret: String::new(),
            discord_token: String::new(),
            discord_refresh: String::new(),
            discord_expires: 0,
            riot_region: "eu".to_string(),
            riot_name: String::new(),
            riot_tag: String::new(),
            henrik_key: String::new(),
            eco_access: String::new(),
            eco_secret: String::new(),
            eco_sn: String::new(),
            eco_host: -1,
            eco_pending: false,
            board_variant: String::new(),
        }
    }
}

impl ConfigData {
    pub fn paired(&self) -> bool {
        !self.token.is_empty() && !self.ip.is_empty()
    }

    pub fn discord_configured(&self) -> bool {
        !self.discord_id.is_empty() && !self.discord_secret.is_empty()
    }

    pub fn valorant_configured(&self) -> bool {
        !self.riot_name.trim().is_empty() && !self.riot_tag.trim().is_empty() && !self.henrik_key.trim().is_empty()
    }

    pub fn ecoflow_configured(&self) -> bool {
        !self.eco_access.is_empty() && !self.eco_secret.is_empty()
    }

    /// Tolerant load: a value of the wrong type (e.g. `discord_expires: null`) keeps its default, the rest still loads.
    pub fn from_json_str(raw: &str) -> Self {
        let (Ok(saved), Ok(mut merged)) = (serde_json::from_str::<Value>(raw), serde_json::to_value(Self::default())) else {
            return Self::default();
        };
        for (key, slot) in merged.as_object_mut().into_iter().flatten() {
            match (&*slot, &saved[key.as_str()]) {
                (Value::Number(_), v) => *slot = v.as_f64().map_or(0, |n| n as i64).into(),
                (Value::String(_), v @ Value::String(_)) | (Value::Bool(_), v @ Value::Bool(_)) => *slot = v.clone(),
                _ => {}
            }
        }
        let mut cfg: Self = serde_json::from_value(merged).unwrap_or_default();
        cfg.ip = normalize_host(&cfg.ip);
        if !["eu", "na", "ap", "kr", "latam", "br"].contains(&cfg.riot_region.as_str()) {
            cfg.riot_region = Self::default().riot_region;
        }
        if !SLIDE_SECS.contains(&cfg.slide_secs) {
            cfg.slide_secs = Self::default().slide_secs; // also when the key is missing (older config)
        }
        if !(0..=1).contains(&cfg.eco_host) || !saved["eco_host"].is_number() {
            cfg.eco_host = -1;
        }
        if !matches!(cfg.board_variant.as_str(), "" | "cyd2usb" | "cyd") {
            cfg.board_variant.clear();
        }
        cfg
    }
}

#[derive(Clone)]
pub struct SharedConfig {
    inner: Arc<Mutex<ConfigData>>,
    path: PathBuf,
}

impl SharedConfig {
    pub fn load() -> Self {
        Self::load_from(config_path())
    }

    pub fn load_from(path: PathBuf) -> Self {
        let data = fs::read_to_string(&path)
            .map(|s| ConfigData::from_json_str(&s))
            .unwrap_or_default();
        Self {
            inner: Arc::new(Mutex::new(data)),
            path,
        }
    }

    pub fn snapshot(&self) -> ConfigData {
        self.inner.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }

    pub fn update_and_save<F: FnOnce(&mut ConfigData)>(&self, f: F) {
        // Hold mutex across atomic write so concurrent callers never reorder disk writes.
        let mut g = self.inner.lock().unwrap_or_else(|e| e.into_inner());
        f(&mut g);
        g.ip = normalize_host(&g.ip);
        if let Err(e) = save_json_atomic(&self.path, &*g) {
            log::warn!("config save failed: {e}");
        }
    }
}

pub fn save_json_atomic<T: Serialize>(path: &std::path::Path, val: &T) -> std::io::Result<()> {
    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let payload = serde_json::to_string_pretty(val)
        .map_err(|e| std::io::Error::new(std::io::ErrorKind::InvalidData, e))?;
    let tmp = path.with_extension(format!(
        "json.{}.{}.tmp",
        std::process::id(),
        uuid::Uuid::new_v4().as_simple()
    ));

    #[cfg(unix)]
    let mut file = {
        use std::os::unix::fs::OpenOptionsExt;
        OpenOptions::new().write(true).create(true).truncate(true).mode(0o600).open(&tmp)?
    };
    #[cfg(not(unix))]
    let mut file = OpenOptions::new().write(true).create(true).truncate(true).open(&tmp)?;

    file.write_all(payload.as_bytes())?;
    file.flush()?;
    file.sync_all()?;
    drop(file);

    // Retry briefly for transient Windows Defender locks on JSON files
    let mut last_err = None;
    for attempt in 0..4 {
        match fs::rename(&tmp, path) {
            Ok(()) => return Ok(()),
            Err(e) => {
                last_err = Some(e);
                std::thread::sleep(Duration::from_millis(25 * (attempt + 1)));
            }
        }
    }
    let _ = fs::remove_file(&tmp);
    Err(last_err.unwrap())
}

// ---- Tiny rotating file logger (zero extra logging crate needed) ----

struct FileLogger {
    verbose: bool,
    lock: Mutex<()>,
    path: PathBuf,
}

impl log::Log for FileLogger {
    fn enabled(&self, meta: &log::Metadata) -> bool {
        if self.verbose {
            meta.level() <= log::Level::Debug
        } else {
            meta.level() <= log::Level::Info
        }
    }

    fn log(&self, record: &log::Record) {
        if !self.enabled(record.metadata()) {
            return;
        }
        let secs = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        let line = format!("[{secs}] {:5} {}: {}\n", record.level(), record.target(), record.args());
        if self.verbose {
            eprint!("{line}");
        }
        let _g = self.lock.lock();
        if let Ok(meta) = fs::metadata(&self.path) {
            if meta.len() >= LOG_MAX_BYTES {
                rotate_logs(&self.path);
            }
        }
        if let Ok(mut f) = OpenOptions::new().create(true).append(true).open(&self.path) {
            let _ = f.write_all(line.as_bytes());
        }
    }

    fn flush(&self) {}
}

fn rotate_logs(path: &PathBuf) {
    for i in (1..=LOG_BACKUPS).rev() {
        let dst = path.with_extension(format!("log.{i}"));
        let src = if i == 1 {
            path.clone()
        } else {
            path.with_extension(format!("log.{}", i - 1))
        };
        let _ = fs::rename(&src, &dst);
    }
    let _ = File::create(path);
}

pub fn init_logging(verbose: bool) {
    let logger = Box::new(FileLogger {
        verbose,
        lock: Mutex::new(()),
        path: log_path(),
    });
    let max = if verbose { log::LevelFilter::Debug } else { log::LevelFilter::Info };
    if log::set_boxed_logger(logger).is_ok() {
        log::set_max_level(max);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_config_tolerant_load_and_defaults() {
        let cfg = ConfigData::from_json_str(r#"{"ip":"http://192.168.0.5/","discord_expires":null,"live":true,"lang":5,"autostart":true,"riot_region":"mars","token":"t"}"#);
        assert_eq!((cfg.token.as_str(), cfg.lang.as_str(), cfg.riot_region.as_str()), ("t", "", "eu"));
        // The old Python app saved the expiry as a float.
        assert_eq!(ConfigData::from_json_str(r#"{"discord_expires":1765900000.75}"#).discord_expires, 1_765_900_000);
        assert_eq!(ConfigData::from_json_str("[1]").riot_region, "eu");
        assert_eq!(cfg.ip, "192.168.0.5");
        assert_eq!(cfg.discord_expires, 0);
        assert!(cfg.live);

        let def = ConfigData::default();
        assert!(!def.live, "VALORANT Live must be off by default");

        assert_eq!((cfg.slideshow, cfg.slide_secs), (false, 15));
        let slide = ConfigData::from_json_str(r#"{"token":"t","slideshow":true,"slide_secs":40}"#);
        assert_eq!((slide.slideshow, slide.slide_secs), (true, 40));
        let bad = ConfigData::from_json_str(r#"{"token":"t","slide_secs":-5,"board_variant":"other"}"#);
        assert_eq!((bad.token.as_str(), bad.slide_secs, bad.board_variant.as_str()), ("t", 15, ""));
        assert_eq!(ConfigData::from_json_str(r#"{"board_variant":"cyd"}"#).board_variant, "cyd");
        assert_eq!(ConfigData::from_json_str(r#"{"token":"t"}"#).eco_host, -1);
        assert_eq!(ConfigData::from_json_str(r#"{"eco_host":1}"#).eco_host, 1);
    }

    #[test]
    fn test_atomic_save_roundtrip() {
        let p = std::env::temp_dir().join(format!("cyd_cfg_test_{}.json", uuid::Uuid::new_v4().as_simple()));
        let sc = SharedConfig::load_from(p.clone());
        sc.update_and_save(|c| {
            c.ip = "http://192.168.1.42/".into();
            c.token = "abc123".into();
        });
        let loaded = SharedConfig::load_from(p.clone()).snapshot();
        assert_eq!(loaded.ip, "192.168.1.42");
        assert_eq!(loaded.token, "abc123");
        let _ = fs::remove_file(p);
    }
}
