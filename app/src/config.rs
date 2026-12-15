use std::fs::{self, File, OpenOptions};
use std::io::Write;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

use crate::utils::normalize_host;

pub const APP_NAME: &str = "CYD Desktop Hub";
pub const APP_VERSION: &str = env!("CYD_APP_VERSION");
const LOG_MAX_BYTES: u64 = 512_000;
const LOG_BACKUPS: usize = 2;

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

pub fn log_path() -> PathBuf {
    data_dir().join("agent.log")
}

/// Persisted settings — matches the exact JSON keys of the previous Python companion
/// so upgrading preserves board pairing and Discord tokens seamlessly.
/// shortcut: Windows ignores POSIX 0o600 mode bits; tokens rely on %APPDATA% user ACLs (no DPAPI).
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ConfigData {
    #[serde(default)]
    pub ip: String,
    #[serde(default)]
    pub id: String,
    #[serde(default)]
    pub token: String,
    #[serde(default = "default_true")]
    pub autostart: bool,
    /// VALORANT Live Match stats are OFF by default (opt-in inside Integrations).
    #[serde(default)]
    pub live: bool,
    #[serde(default)]
    pub lang: String,
    #[serde(default)]
    pub discord_id: String,
    #[serde(default)]
    pub discord_secret: String,
    #[serde(default)]
    pub discord_token: String,
    #[serde(default)]
    pub discord_refresh: String,
    #[serde(default)]
    pub discord_expires: i64,
    #[serde(default = "default_region")]
    pub riot_region: String,
    #[serde(default)]
    pub riot_name: String,
    #[serde(default)]
    pub riot_tag: String,
    #[serde(default)]
    pub henrik_key: String,
}

fn default_region() -> String {
    "eu".to_string()
}

fn default_true() -> bool {
    true
}

impl Default for ConfigData {
    fn default() -> Self {
        Self {
            ip: String::new(),
            id: String::new(),
            token: String::new(),
            autostart: true,
            live: false,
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

    /// Tolerant load: tolerates corrupted/null field values without crashing (e.g. `discord_expires: null`).
    pub fn from_json_str(raw: &str) -> Self {
        let mut cfg = Self::default();
        let Ok(serde_json::Value::Object(map)) = serde_json::from_str::<serde_json::Value>(raw) else {
            return cfg;
        };
        if let Some(s) = map.get("ip").and_then(|v| v.as_str()) {
            cfg.ip = normalize_host(s);
        }
        if let Some(s) = map.get("id").and_then(|v| v.as_str()) {
            cfg.id = s.to_string();
        }
        if let Some(s) = map.get("token").and_then(|v| v.as_str()) {
            cfg.token = s.to_string();
        }
        if let Some(b) = map.get("autostart").and_then(|v| v.as_bool()) {
            cfg.autostart = b;
        }
        if let Some(b) = map.get("live").and_then(|v| v.as_bool()) {
            cfg.live = b;
        }
        if let Some(s) = map.get("lang").and_then(|v| v.as_str()) {
            cfg.lang = s.to_string();
        }
        if let Some(s) = map.get("discord_id").and_then(|v| v.as_str()) {
            cfg.discord_id = s.to_string();
        }
        if let Some(s) = map.get("discord_secret").and_then(|v| v.as_str()) {
            cfg.discord_secret = s.to_string();
        }
        if let Some(s) = map.get("discord_token").and_then(|v| v.as_str()) {
            cfg.discord_token = s.to_string();
        }
        if let Some(s) = map.get("discord_refresh").and_then(|v| v.as_str()) {
            cfg.discord_refresh = s.to_string();
        }
        if let Some(n) = map.get("discord_expires").and_then(|v| v.as_i64().or_else(|| v.as_f64().map(|f| f as i64))) {
            cfg.discord_expires = n;
        }
        if let Some(s) = map.get("riot_region").and_then(|v| v.as_str()) {
            if ["eu", "na", "ap", "kr", "latam", "br"].contains(&s) {
                cfg.riot_region = s.to_string();
            }
        }
        if let Some(s) = map.get("riot_name").and_then(|v| v.as_str()) {
            cfg.riot_name = s.to_string();
        }
        if let Some(s) = map.get("riot_tag").and_then(|v| v.as_str()) {
            cfg.riot_tag = s.to_string();
        }
        if let Some(s) = map.get("henrik_key").and_then(|v| v.as_str()) {
            cfg.henrik_key = s.to_string();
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
        if let Err(e) = save_atomic(&self.path, &*g) {
            log::warn!("config save failed: {e}");
        }
    }
}

fn save_atomic(path: &PathBuf, cfg: &ConfigData) -> std::io::Result<()> {
    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let payload = serde_json::to_string_pretty(cfg)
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

    // Retry briefly for transient Windows Defender locks on config.json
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
        let cfg = ConfigData::from_json_str(r#"{"ip":"http://192.168.0.5/","discord_expires":null,"live":true}"#);
        assert_eq!(cfg.ip, "192.168.0.5");
        assert_eq!(cfg.discord_expires, 0);
        assert!(cfg.live);

        let def = ConfigData::default();
        assert!(!def.live, "VALORANT Live must be off by default");
        assert!(def.autostart);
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
