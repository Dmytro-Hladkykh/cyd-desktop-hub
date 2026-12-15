//! Read-only VALORANT process watcher & optional Live Match tracker (OFF by default).
//! Reads only Riot Client's local lockfile + ShooterGame.log and public/Riot REST APIs.

use std::collections::{HashMap, HashSet};
use std::fs::{self, File};
use std::io::Read;
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use base64::Engine;
use serde::Serialize;
use serde_json::Value;
use sysinfo::{ProcessRefreshKind, ProcessesToUpdate, System};

use crate::config::cache_path;
use crate::utils::{board_text, parse_iso_ts, USER_AGENT};

const MAX_PLAYERS: usize = 10;
const MAX_TIER: i32 = 27;
const AGENT_MAX_LEN: usize = 11;
const MAP_MAX_LEN: usize = 15;
const MODE_MAX_LEN: usize = 15;
const KD_LOADING: f64 = -1.0;
const KD_NONE: f64 = -2.0;
const KD_HIDDEN: f64 = -3.0;
const TOKEN_TTL_SEC: u64 = 300;
const ACTS_TTL_SEC: u64 = 6 * 3600;
const EP5_START: f64 = 1_655_856_000.0;

#[derive(Debug, Clone, Serialize)]
pub struct LivePlayer {
    pub t: i32,
    pub a: String,
    pub me: i32,
    pub r: i32,
    pub p: i32,
    pub k: f64,
}

#[derive(Debug, Clone, Serialize)]
pub struct LivePayload {
    pub state: String,
    pub map: String,
    pub mode: String,
    pub ally: i32,
    pub enemy: i32,
    pub players: Vec<LivePlayer>,
}

pub fn find_key<'a>(val: &'a Value, key: &str) -> Option<&'a Value> {
    match val {
        Value::Object(map) => {
            if let Some(v) = map.get(key) {
                return Some(v);
            }
            for v in map.values() {
                if let Some(r) = find_key(v, key) {
                    return Some(r);
                }
            }
            None
        }
        Value::Array(arr) => {
            for v in arr {
                if let Some(r) = find_key(v, key) {
                    return Some(r);
                }
            }
            None
        }
        _ => None,
    }
}

pub fn queue_display_name(q: &str) -> String {
    match q {
        "competitive" => "COMPETITIVE".into(),
        "unrated" => "UNRATED".into(),
        "swiftplay" => "SWIFTPLAY".into(),
        "spikerush" => "SPIKE RUSH".into(),
        "deathmatch" => "DEATHMATCH".into(),
        "ggteam" => "ESCALATION".into(),
        "onefa" => "REPLICATION".into(),
        "hurm" => "TEAM DEATHMATCH".into(),
        "premier" => "PREMIER".into(),
        "snowball" => "SNOWBALL FIGHT".into(),
        "newmap" => "NEW MAP".into(),
        "" => "CUSTOM".into(),
        other => other.to_ascii_uppercase(),
    }
}

pub fn fallback_map_name(map_id: &str) -> String {
    let code = map_id.trim_end_matches('/').rsplit('/').next().unwrap_or("").to_ascii_lowercase();
    match code.as_str() {
        "ascent" => "ASCENT".into(),
        "bonsai" => "SPLIT".into(),
        "triad" => "HAVEN".into(),
        "duality" => "BIND".into(),
        "port" => "ICEBOX".into(),
        "foxtrot" => "BREEZE".into(),
        "canyon" => "FRACTURE".into(),
        "pitt" => "PEARL".into(),
        "jam" => "LOTUS".into(),
        "juliett" => "SUNSET".into(),
        "infinity" => "ABYSS".into(),
        "rook" => "CORRODE".into(),
        "range" => "RANGE".into(),
        _ => code.to_ascii_uppercase(),
    }
}

pub fn parse_glz_url(text: &str) -> Option<(String, String)> {
    let idx = text.find("https://glz-")?;
    let rest = &text[idx + 12..];
    let (region, rest2) = rest.split_once("-1.")?;
    let (shard, _) = rest2.split_once(".a.pvp.net")?;
    if region.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
        && shard.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-')
        && !region.is_empty()
        && !shard.is_empty()
    {
        Some((region.to_string(), shard.to_string()))
    } else {
        None
    }
}

pub fn parse_ci_version(text: &str) -> Option<String> {
    let idx = text.find("CI server version: ")?;
    let rest = &text[idx + 19..];
    let ver = rest.split_whitespace().next()?;
    if ver.is_empty() { None } else { Some(ver.to_string()) }
}

pub fn compute_ranks(mmr: &Value, act_id: Option<&str>, season_start: &HashMap<String, f64>) -> (i32, i32) {
    let seasons = mmr
        .get("QueueSkills")
        .and_then(|v| v.get("competitive"))
        .and_then(|v| v.get("SeasonalInfoBySeasonID"))
        .and_then(|v| v.as_object());

    let cur = if let Some(aid) = act_id {
        seasons
            .and_then(|m| m.get(aid))
            .and_then(|v| v.get("CompetitiveTier"))
            .and_then(|v| v.as_i64())
            .unwrap_or(0) as i32
    } else {
        mmr.get("LatestCompetitiveUpdate")
            .and_then(|v| v.get("TierAfterUpdate"))
            .and_then(|v| v.as_i64())
            .unwrap_or(0) as i32
    };

    let mut peak = cur;
    if let Some(map) = seasons {
        for (sid, info) in map {
            let st = season_start.get(sid).copied().unwrap_or(0.0);
            let old = st > 0.0 && st < EP5_START;
            if let Some(wins_map) = info.get("WinsByTier").and_then(|v| v.as_object()) {
                for (tier_s, wins) in wins_map {
                    if wins.as_i64().unwrap_or(0) > 0 {
                        if let Ok(t) = tier_s.parse::<i32>() {
                            let adj = t + if old && t > 20 { 3 } else { 0 };
                            peak = peak.max(adj);
                        }
                    }
                }
            }
        }
    }
    (cur.clamp(0, MAX_TIER), peak.clamp(0, MAX_TIER))
}

// ---- Local-only self-signed TLS verifier ONLY for Riot's 127.0.0.1 lockfile port ----

#[derive(Debug)]
struct LoopbackRiotVerifier;

impl rustls::client::danger::ServerCertVerifier for LoopbackRiotVerifier {
    fn verify_server_cert(
        &self,
        _end_entity: &rustls::pki_types::CertificateDer<'_>,
        _intermediates: &[rustls::pki_types::CertificateDer<'_>],
        server_name: &rustls::pki_types::ServerName<'_>,
        _ocsp: &[u8],
        _now: rustls::pki_types::UnixTime,
    ) -> Result<rustls::client::danger::ServerCertVerified, rustls::Error> {
        // Strictly restrict self-signed acceptance to loopback 127.0.0.1
        match server_name {
            rustls::pki_types::ServerName::IpAddress(ip)
                if matches!(ip, rustls::pki_types::IpAddr::V4(v4) if *v4.as_ref() == [127, 0, 0, 1]) =>
            {
                Ok(rustls::client::danger::ServerCertVerified::assertion())
            }
            _ => Err(rustls::Error::InvalidCertificate(rustls::CertificateError::ApplicationVerificationFailure)),
        }
    }

    fn verify_tls12_signature(
        &self,
        _msg: &[u8],
        _cert: &rustls::pki_types::CertificateDer<'_>,
        _dss: &rustls::DigitallySignedStruct,
    ) -> Result<rustls::client::danger::HandshakeSignatureValid, rustls::Error> {
        Ok(rustls::client::danger::HandshakeSignatureValid::assertion())
    }

    fn verify_tls13_signature(
        &self,
        _msg: &[u8],
        _cert: &rustls::pki_types::CertificateDer<'_>,
        _dss: &rustls::DigitallySignedStruct,
    ) -> Result<rustls::client::danger::HandshakeSignatureValid, rustls::Error> {
        Ok(rustls::client::danger::HandshakeSignatureValid::assertion())
    }

    #[allow(deprecated)]
    fn supported_verify_schemes(&self) -> Vec<rustls::SignatureScheme> {
        rustls::crypto::ring::default_provider()
            .signature_verification_algorithms
            .supported_schemes()
    }
}

#[allow(deprecated)]
fn build_local_riot_agent() -> ureq::Agent {
    let tls = rustls::ClientConfig::builder_with_provider(Arc::new(rustls::crypto::ring::default_provider()))
        .with_safe_default_protocol_versions()
        .expect("tls versions")
        .dangerous()
        .with_custom_certificate_verifier(Arc::new(LoopbackRiotVerifier))
        .with_no_client_auth();
    ureq::AgentBuilder::new()
        .tls_config(Arc::new(tls))
        .redirects(0)
        .timeout_connect(Duration::from_secs(2))
        .timeout_read(Duration::from_secs(2))
        .user_agent(USER_AGENT)
        .build()
}

pub struct GameWatcher {
    sys: System,
    next_check: Option<Instant>,
    pub running: bool,
}

impl GameWatcher {
    pub fn new() -> Self {
        Self {
            sys: System::new(),
            next_check: None,
            running: false,
        }
    }

    pub fn is_running(&mut self) -> bool {
        let now = Instant::now();
        if self.next_check.map_or(true, |t| now >= t) {
            self.next_check = Some(now + Duration::from_secs(4));
            self.sys.refresh_processes_specifics(ProcessesToUpdate::All, true, ProcessRefreshKind::nothing());
            let found = self.sys.processes().values().any(|p| {
                let n = p.name().to_string_lossy().to_ascii_lowercase();
                n == "valorant-win64-shipping.exe" || n == "valorant-win64-shipping"
            });
            if found != self.running {
                log::info!("VALORANT {}", if found { "started" } else { "closed" });
            }
            self.running = found;
        }
        self.running
    }
}

struct RiotClient {
    local_http: ureq::Agent,
    remote_http: ureq::Agent,
    port: Option<String>,
    password: Option<String>,
    puuid: Option<String>,
    access: Option<String>,
    entitlement: Option<String>,
    tokens_at: Option<Instant>,
    region: Option<String>,
    shard: Option<String>,
    act_id: Option<String>,
    act_start: f64,
    season_start: HashMap<String, f64>,
    acts_at: Option<Instant>,
    version: Option<String>,
    agents: HashMap<String, String>,
    maps: HashMap<String, String>,
    cache_refresh_at: Option<Instant>,
}

impl RiotClient {
    fn new() -> Self {
        let mut c = Self {
            local_http: build_local_riot_agent(),
            remote_http: ureq::AgentBuilder::new()
                .redirects(0)
                .timeout_connect(Duration::from_secs(4))
                .timeout_read(Duration::from_secs(12))
                .user_agent(USER_AGENT)
                .build(),
            port: None,
            password: None,
            puuid: None,
            access: None,
            entitlement: None,
            tokens_at: None,
            region: None,
            shard: None,
            act_id: None,
            act_start: 0.0,
            season_start: HashMap::new(),
            acts_at: None,
            version: None,
            agents: HashMap::new(),
            maps: HashMap::new(),
            cache_refresh_at: None,
        };
        c.load_disk_cache();
        c
    }

    /// Clear per-session account & region state when VALORANT exits (fixes Riot account switch).
    fn reset_session(&mut self) {
        self.port = None;
        self.password = None;
        self.puuid = None;
        self.access = None;
        self.entitlement = None;
        self.tokens_at = None;
        self.region = None;
        self.shard = None;
        self.acts_at = None;
    }

    fn load_disk_cache(&mut self) {
        let Ok(raw) = fs::read_to_string(cache_path()) else { return };
        let Ok(val) = serde_json::from_str::<Value>(&raw) else { return };
        if let Some(map) = val.get("agents").and_then(|v| v.as_object()) {
            for (k, v) in map {
                if let Some(s) = v.as_str() {
                    self.agents.insert(k.to_ascii_lowercase(), s.to_string());
                }
            }
        }
        if let Some(map) = val.get("maps").and_then(|v| v.as_object()) {
            for (k, v) in map {
                if let Some(s) = v.as_str() {
                    self.maps.insert(k.clone(), s.to_string());
                }
            }
        }
    }

    fn read_lockfile(&mut self) -> Result<(), String> {
        let base = std::env::var_os("LOCALAPPDATA").ok_or("LOCALAPPDATA missing")?;
        let path = PathBuf::from(base).join("Riot Games").join("Riot Client").join("Config").join("lockfile");
        let text = fs::read_to_string(path).map_err(|e| e.to_string())?;
        let parts: Vec<&str> = text.trim().split(':').collect();
        if parts.len() != 5 || parts[2].is_empty() || !parts[2].bytes().all(|b| b.is_ascii_digit()) {
            return Err("invalid lockfile".into());
        }
        self.port = Some(parts[2].to_string());
        self.password = Some(parts[3].to_string());
        Ok(())
    }

    fn local_get(&mut self, path: &str) -> Result<Value, String> {
        if self.port.is_none() {
            self.read_lockfile()?;
        }
        let port = self.port.clone().unwrap();
        let pass = self.password.clone().unwrap_or_default();
        let auth = base64::engine::general_purpose::STANDARD.encode(format!("riot:{pass}"));
        let url = format!("https://127.0.0.1:{port}{path}");
        match self.local_http.get(&url).set("Authorization", &format!("Basic {auth}")).call() {
            Ok(r) => r.into_json::<Value>().map_err(|e| e.to_string()),
            Err(e) => {
                self.port = None;
                Err(e.to_string())
            }
        }
    }

    fn ensure_tokens(&mut self) -> Result<(), String> {
        if self.access.is_some()
            && self.tokens_at.map_or(false, |t| t.elapsed() < Duration::from_secs(TOKEN_TTL_SEC))
        {
            return Ok(());
        }
        let tok = self.local_get("/entitlements/v1/token")?;
        self.access = tok.get("accessToken").and_then(|v| v.as_str()).map(String::from);
        self.entitlement = tok.get("token").and_then(|v| v.as_str()).map(String::from);
        self.puuid = tok.get("subject").and_then(|v| v.as_str()).map(String::from);
        if self.access.is_none() || self.entitlement.is_none() || self.puuid.is_none() {
            return Err("incomplete Riot entitlement token".into());
        }
        self.tokens_at = Some(Instant::now());
        Ok(())
    }

    fn ensure_region(&mut self) -> Result<(), String> {
        if self.region.is_some() && self.version.is_some() {
            return Ok(());
        }
        let base = std::env::var_os("LOCALAPPDATA").ok_or("LOCALAPPDATA missing")?;
        let path = PathBuf::from(base).join("VALORANT").join("Saved").join("Logs").join("ShooterGame.log");
        let mut f = File::open(path).map_err(|e| e.to_string())?;
        let mut ci_ver: Option<String> = None;
        let mut buf = vec![0u8; 65536];
        let mut tail = String::new();
        loop {
            let n = f.read(&mut buf).map_err(|e| e.to_string())?;
            if n == 0 {
                break;
            }
            let chunk = String::from_utf8_lossy(&buf[..n]);
            let combined = format!("{tail}{chunk}");
            if self.region.is_none() {
                if let Some((reg, sh)) = parse_glz_url(&combined) {
                    self.region = Some(reg);
                    self.shard = Some(sh);
                }
            }
            if ci_ver.is_none() {
                ci_ver = parse_ci_version(&combined);
            }
            if self.region.is_some() && ci_ver.is_some() {
                break;
            }
            let keep = combined.len().saturating_sub(128);
            tail = combined[combined.ceil_char_boundary_compat(keep)..].to_string();
        }
        if self.version.is_none() {
            let fetched = self
                .remote_http
                .get("https://valorant-api.com/v1/version")
                .call()
                .ok()
                .and_then(|r| r.into_json::<Value>().ok())
                .and_then(|v| v.get("data")?.get("riotClientVersion")?.as_str().map(String::from));
            // Only cache a real version so transient failures don't poison the session permanently.
            self.version = fetched.or(ci_ver);
        }
        Ok(())
    }

    fn remote_get(&mut self, host: &str, path: &str) -> Result<Value, (u16, String)> {
        let access = self.access.as_deref().unwrap_or("");
        let ent = self.entitlement.as_deref().unwrap_or("");
        let ver = self.version.as_deref().unwrap_or("release-00.00-shipping-0-0");
        const PLATFORM_B64: &str = "eyJwbGF0Zm9ybVR5cGUiOiJQQyIsInBsYXRmb3JtT1MiOiJXaW5kb3dzIiwicGxhdGZvcm1PU1ZlcnNpb24iOiIxMC4wLjE5MDQyLjEuMjU2LjY0Yml0IiwicGxhdGZvcm1DaGlwc2V0IjoiVW5rbm93biJ9";
        let url = format!("https://{host}{path}");
        let req = self
            .remote_http
            .get(&url)
            .set("Authorization", &format!("Bearer {access}"))
            .set("X-Riot-Entitlements-JWT", ent)
            .set("X-Riot-ClientPlatform", PLATFORM_B64)
            .set("X-Riot-ClientVersion", ver);
        match req.call() {
            Ok(r) => r.into_json::<Value>().map_err(|e| (0, e.to_string())),
            Err(ureq::Error::Status(code, _)) => {
                if code == 401 {
                    self.tokens_at = None;
                }
                Err((code, format!("HTTP {code}")))
            }
            Err(e) => Err((0, e.to_string())),
        }
    }

    fn glz(&mut self, path: &str) -> Result<Value, (u16, String)> {
        let host = format!(
            "glz-{}-1.{}.a.pvp.net",
            self.region.as_deref().unwrap_or(""),
            self.shard.as_deref().unwrap_or("")
        );
        self.remote_get(&host, path)
    }

    fn pd(&mut self, path: &str) -> Result<Value, (u16, String)> {
        let host = format!("pd.{}.a.pvp.net", self.shard.as_deref().unwrap_or(""));
        self.remote_get(&host, path)
    }

    fn ensure_acts(&mut self) {
        if self.acts_at.map_or(false, |t| t.elapsed() < Duration::from_secs(ACTS_TTL_SEC)) {
            return;
        }
        let host = format!("shared.{}.a.pvp.net", self.shard.as_deref().unwrap_or(""));
        let Ok(val) = self.remote_get(&host, "/content-service/v3/content") else { return };
        let Some(seasons) = val.get("Seasons").and_then(|v| v.as_array()) else { return };
        self.season_start.clear();
        self.act_id = None;
        self.act_start = 0.0;
        for s in seasons {
            if let Some(id) = s.get("ID").and_then(|v| v.as_str()) {
                let ts = s.get("StartTime").and_then(|v| v.as_str()).map(parse_iso_ts).unwrap_or(0.0);
                self.season_start.insert(id.to_string(), ts);
                if s.get("IsActive").and_then(|v| v.as_bool()) == Some(true)
                    && s.get("Type").and_then(|v| v.as_str()).map_or(false, |t| t.eq_ignore_ascii_case("act"))
                {
                    self.act_id = Some(id.to_string());
                    self.act_start = ts;
                }
            }
        }
        self.acts_at = Some(Instant::now());
    }

    fn my_presence(&mut self) -> Result<Option<Value>, String> {
        let puuid = self.puuid.clone().unwrap_or_default();
        let val = self.local_get("/chat/v4/presences")?;
        let Some(arr) = val.get("presences").and_then(|v| v.as_array()) else { return Ok(None) };
        for p in arr {
            if p.get("puuid").and_then(|v| v.as_str()) == Some(puuid.as_str())
                && p.get("product").and_then(|v| v.as_str()) == Some("valorant")
            {
                if let Some(priv_b64) = p.get("private").and_then(|v| v.as_str()) {
                    if let Ok(bytes) = base64::engine::general_purpose::STANDARD.decode(priv_b64) {
                        if let Ok(v) = serde_json::from_slice::<Value>(&bytes) {
                            return Ok(Some(v));
                        }
                    }
                }
            }
        }
        Ok(None)
    }

    fn load_names(&mut self, force: bool) {
        if !force && !self.agents.is_empty() && !self.maps.is_empty() {
            return;
        }
        if force && self.cache_refresh_at.map_or(false, |t| t.elapsed() < Duration::from_secs(3600)) {
            return;
        }
        self.cache_refresh_at = Some(Instant::now());
        let ag = self
            .remote_http
            .get("https://valorant-api.com/v1/agents?isPlayableCharacter=true")
            .call()
            .ok()
            .and_then(|r| r.into_json::<Value>().ok());
        let mp = self
            .remote_http
            .get("https://valorant-api.com/v1/maps")
            .call()
            .ok()
            .and_then(|r| r.into_json::<Value>().ok());
        if let (Some(ag), Some(mp)) = (ag, mp) {
            if let Some(arr) = ag.get("data").and_then(|v| v.as_array()) {
                self.agents.clear();
                for a in arr {
                    if let (Some(u), Some(n)) = (
                        a.get("uuid").and_then(|v| v.as_str()),
                        a.get("displayName").and_then(|v| v.as_str()),
                    ) {
                        self.agents.insert(u.to_ascii_lowercase(), n.to_string());
                    }
                }
            }
            if let Some(arr) = mp.get("data").and_then(|v| v.as_array()) {
                self.maps.clear();
                for m in arr {
                    if let (Some(u), Some(n)) = (
                        m.get("mapUrl").and_then(|v| v.as_str()),
                        m.get("displayName").and_then(|v| v.as_str()),
                    ) {
                        self.maps.insert(u.to_string(), n.to_string());
                    }
                }
            }
            let obj = serde_json::json!({"agents": &self.agents, "maps": &self.maps});
            if let Ok(s) = serde_json::to_string(&obj) {
                let p = cache_path();
                let tmp = p.with_extension("json.tmp");
                if fs::write(&tmp, s).is_ok() {
                    let _ = fs::rename(&tmp, &p);
                }
            }
        }
    }

    fn agent_name(&mut self, uuid: &str) -> String {
        if uuid.is_empty() {
            return String::new();
        }
        self.load_names(false);
        let low = uuid.to_ascii_lowercase();
        if !self.agents.contains_key(&low) {
            self.load_names(true);
        }
        self.agents.get(&low).cloned().unwrap_or_else(|| "?".into())
    }

    fn map_name(&mut self, map_id: &str) -> String {
        if map_id.is_empty() {
            return String::new();
        }
        self.load_names(false);
        if !self.maps.contains_key(map_id) {
            self.load_names(true);
        }
        self.maps
            .get(map_id)
            .map(|s| s.to_ascii_uppercase())
            .unwrap_or_else(|| fallback_map_name(map_id))
    }
}

trait StrBoundaryCompat {
    fn ceil_char_boundary_compat(&self, idx: usize) -> usize;
}
impl StrBoundaryCompat for str {
    fn ceil_char_boundary_compat(&self, mut idx: usize) -> usize {
        while idx < self.len() && !self.is_char_boundary(idx) {
            idx += 1;
        }
        idx.min(self.len())
    }
}

struct LiveShared {
    enabled: bool,
    board_enabled: bool,
    game_running: bool,
    henrik_key: String,
    henrik_region: String,
    enemy_stats: bool,
    reset_stats: bool,
    reset_stored: bool,
    latest: Option<LivePayload>,
}

#[derive(Clone)]
pub struct LiveMatch {
    shared: Arc<Mutex<LiveShared>>,
    wake: Arc<std::sync::Condvar>,
    stop: Arc<AtomicBool>,
}

impl LiveMatch {
    pub fn new(enabled: bool) -> Self {
        Self {
            shared: Arc::new(Mutex::new(LiveShared {
                enabled,
                board_enabled: false,
                game_running: false,
                henrik_key: String::new(),
                henrik_region: String::new(),
                enemy_stats: false,
                reset_stats: false,
                reset_stored: false,
                latest: None,
            })),
            wake: Arc::new(std::sync::Condvar::new()),
            stop: Arc::new(AtomicBool::new(false)),
        }
    }

    fn wait_interruptible(&self, dur: Duration) {
        let g = self.shared.lock().unwrap_or_else(|e| e.into_inner());
        if !self.stop.load(Ordering::Relaxed) {
            let _ = self.wake.wait_timeout(g, dur);
        }
    }

    pub fn is_enabled(&self) -> bool {
        self.shared.lock().unwrap_or_else(|e| e.into_inner()).enabled
    }

    pub fn is_board_enabled(&self) -> bool {
        self.shared.lock().unwrap_or_else(|e| e.into_inner()).board_enabled
    }

    pub fn set_enabled(&self, enabled: bool) {
        let mut g = self.shared.lock().unwrap_or_else(|e| e.into_inner());
        g.enabled = enabled;
        if !enabled {
            g.latest = None;
        }
    }

    pub fn set_game_running(&self, running: bool) {
        let mut g = self.shared.lock().unwrap_or_else(|e| e.into_inner());
        g.game_running = running;
        if !running {
            g.latest = None;
        }
    }

    pub fn configure(&self, henrik_key: String, region: String, enemy_stats: bool, board_enabled: bool) {
        let mut g = self.shared.lock().unwrap_or_else(|e| e.into_inner());
        if enemy_stats != g.enemy_stats {
            g.reset_stats = true;
        }
        if henrik_key != g.henrik_key {
            g.reset_stored = true;
        }
        g.henrik_key = henrik_key;
        g.henrik_region = region;
        g.enemy_stats = enemy_stats;
        g.board_enabled = board_enabled;
        if !board_enabled {
            g.latest = None;
        }
    }

    pub fn latest(&self) -> Option<LivePayload> {
        self.shared.lock().unwrap_or_else(|e| e.into_inner()).latest.clone()
    }

    pub fn stop(&self) {
        self.stop.store(true, Ordering::Relaxed);
        self.wake.notify_all();
    }

    pub fn start(&self) -> std::thread::JoinHandle<()> {
        let me = self.clone();
        std::thread::Builder::new()
            .name("live".into())
            .spawn(move || me.run_loop())
            .expect("spawn live thread")
    }

    fn run_loop(&self) {
        let mut riot = RiotClient::new();
        let mut match_id: Option<String> = None;
        let mut map_id = String::new();
        let mut match_players: Vec<(String, bool, String)> = Vec::new(); // (subject, is_ally, agent_uuid)
        let mut ranks: HashMap<String, (i32, i32)> = HashMap::new();
        let mut kd: HashMap<String, Option<f64>> = HashMap::new();
        let mut stored_tried: HashSet<String> = HashSet::new();
        let mut match_kd: HashMap<String, HashMap<String, (i32, i32)>> = HashMap::new();
        let mut henrik_pause_until: Option<Instant> = None;
        let mut warned = false;
        let mut was_active = false;

        while !self.stop.load(Ordering::Relaxed) {
            let (active, henrik_key, henrik_region, enemy_stats, reset_stats, reset_stored) = {
                let mut g = self.shared.lock().unwrap_or_else(|e| e.into_inner());
                let act = cfg!(windows) && g.enabled && g.board_enabled && g.game_running;
                let rs = g.reset_stats;
                let rt = g.reset_stored;
                g.reset_stats = false;
                g.reset_stored = false;
                (act, g.henrik_key.clone(), g.henrik_region.clone(), g.enemy_stats, rs, rt)
            };

            if !active {
                if was_active {
                    riot.reset_session();
                    was_active = false;
                }
                match_id = None;
                map_id.clear();
                match_players.clear();
                ranks.clear();
                kd.clear();
                stored_tried.clear();
                match_kd.clear();
                self.shared.lock().unwrap_or_else(|e| e.into_inner()).latest = None;
                self.wait_interruptible(Duration::from_secs(1));
                continue;
            }
            was_active = true;

            if reset_stats {
                ranks.clear();
                kd.clear();
                stored_tried.clear();
            }
            if reset_stored {
                stored_tried.clear();
                henrik_pause_until = None;
            }

            let res = poll_live_once(
                &mut riot,
                &henrik_key,
                &henrik_region,
                enemy_stats,
                &mut match_id,
                &mut map_id,
                &mut match_players,
                &mut ranks,
                &mut kd,
                &mut stored_tried,
                &mut match_kd,
                &mut henrik_pause_until,
            );

            match res {
                Ok(payload) => {
                    warned = false;
                    let mut g = self.shared.lock().unwrap_or_else(|e| e.into_inner());
                    let still = cfg!(windows) && g.enabled && g.board_enabled && g.game_running;
                    g.latest = if still { payload } else { None };
                }
                Err((code, msg)) => {
                    if !warned {
                        log::warn!("live match data unavailable: {msg}");
                        warned = true;
                    }
                    self.shared.lock().unwrap_or_else(|e| e.into_inner()).latest = None;
                    if code == 429 {
                        self.wait_interruptible(Duration::from_secs(10));
                    }
                }
            }
            self.wait_interruptible(Duration::from_secs(3));
        }
    }
}

#[allow(clippy::too_many_arguments)]
fn poll_live_once(
    riot: &mut RiotClient,
    henrik_key: &str,
    henrik_region: &str,
    enemy_stats: bool,
    match_id: &mut Option<String>,
    map_id: &mut String,
    match_players: &mut Vec<(String, bool, String)>,
    ranks: &mut HashMap<String, (i32, i32)>,
    kd: &mut HashMap<String, Option<f64>>,
    stored_tried: &mut HashSet<String>,
    match_kd: &mut HashMap<String, HashMap<String, (i32, i32)>>,
    henrik_pause_until: &mut Option<Instant>,
) -> Result<Option<LivePayload>, (u16, String)> {
    riot.ensure_tokens().map_err(|e| (0, e))?;
    let pres = riot.my_presence().map_err(|e| (0, e))?;
    let state = pres
        .as_ref()
        .and_then(|p| find_key(p, "sessionLoopState"))
        .and_then(|v| v.as_str())
        .unwrap_or("");
    if state != "PREGAME" && state != "INGAME" {
        *match_id = None;
        map_id.clear();
        match_players.clear();
        ranks.clear();
        kd.clear();
        stored_tried.clear();
        match_kd.clear();
        return Ok(None);
    }
    riot.ensure_region().map_err(|e| (0, e))?;
    if riot.region.is_none() {
        return Ok(None);
    }
    let puuid = riot.puuid.clone().unwrap_or_default();

    if state == "PREGAME" {
        let mid_v = riot.glz(&format!("/pregame/v1/players/{puuid}"))?;
        let mid = mid_v.get("MatchID").and_then(|v| v.as_str()).unwrap_or("");
        let m = riot.glz(&format!("/pregame/v1/matches/{mid}"))?;
        match_players.clear();
        if let Some(arr) = m.get("AllyTeam").and_then(|t| t.get("Players")).and_then(|p| p.as_array()) {
            for p in arr {
                if let Some(s) = p.get("Subject").and_then(|v| v.as_str()) {
                    let ch = p.get("CharacterID").and_then(|v| v.as_str()).unwrap_or("");
                    match_players.push((s.to_string(), true, ch.to_string()));
                }
            }
        }
        *map_id = m.get("MapID").and_then(|v| v.as_str()).unwrap_or("").to_string();
        *match_id = None;
    } else if match_id.is_none() {
        let mid_v = riot.glz(&format!("/core-game/v1/players/{puuid}"))?;
        let mid = mid_v.get("MatchID").and_then(|v| v.as_str()).unwrap_or("").to_string();
        let m = riot.glz(&format!("/core-game/v1/matches/{mid}"))?;
        let arr = m.get("Players").and_then(|v| v.as_array()).cloned().unwrap_or_default();
        let my_team = arr
            .iter()
            .find(|p| p.get("Subject").and_then(|v| v.as_str()) == Some(puuid.as_str()))
            .and_then(|p| p.get("TeamID").and_then(|v| v.as_str()))
            .unwrap_or("");
        match_players.clear();
        for p in &arr {
            if let Some(s) = p.get("Subject").and_then(|v| v.as_str()) {
                let is_ally = p.get("TeamID").and_then(|v| v.as_str()) == Some(my_team);
                let ch = p.get("CharacterID").and_then(|v| v.as_str()).unwrap_or("");
                match_players.push((s.to_string(), is_ally, ch.to_string()));
            }
        }
        *map_id = m.get("MapID").and_then(|v| v.as_str()).unwrap_or("").to_string();
        *match_id = Some(mid);
    }

    let stat_subjects: Vec<String> = match_players
        .iter()
        .filter(|(_, ally, _)| *ally || enemy_stats)
        .map(|(s, _, _)| s.clone())
        .collect();

    riot.ensure_acts();

    // Up to 4 MMR rank lookups per poll
    let rank_targets: Vec<String> = stat_subjects
        .iter()
        .filter(|s| !ranks.contains_key(*s))
        .take(4)
        .cloned()
        .collect();
    for s in rank_targets {
        let rk = riot
            .pd(&format!("/mmr/v1/players/{s}"))
            .map(|mmr| compute_ranks(&mmr, riot.act_id.as_deref(), &riot.season_start))
            .unwrap_or((0, 0));
        ranks.insert(s, rk);
    }

    // Fill K/D: HenrikDev stored-matches first, Riot history fallback (skip when riot_budget < 3)
    let mut riot_budget: i32 = 8;
    let mut stored_budget: i32 = 4;
    let mut can_stored = !henrik_key.is_empty() && henrik_pause_until.map_or(true, |t| Instant::now() >= t);

    for s in &stat_subjects {
        if kd.contains_key(s) {
            continue;
        }
        if can_stored && !stored_tried.contains(s) && stored_budget > 0 {
            stored_budget -= 1;
            if let Some((kills, deaths, games)) = fetch_kd_stored(riot, s, henrik_key, henrik_region, match_id.as_deref(), henrik_pause_until) {
                stored_tried.insert(s.clone());
                if games >= 3 {
                    let ratio = ((kills as f64) / (deaths.max(1) as f64) * 100.0).round() / 100.0;
                    kd.insert(s.clone(), Some(ratio));
                    continue;
                }
            }
            if henrik_pause_until.map_or(false, |t| Instant::now() < t) {
                can_stored = false;
            }
        }
        if riot_budget < 3 {
            continue;
        }
        if let Ok(hist) = riot.pd(&format!("/match-history/v1/history/{s}?startIndex=0&endIndex=10&queue=competitive")) {
            riot_budget -= 1;
            let act_ms = riot.act_start * 1000.0;
            let ids: Vec<String> = hist
                .get("History")
                .and_then(|v| v.as_array())
                .into_iter()
                .flatten()
                .filter_map(|h| {
                    let id = h.get("MatchID")?.as_str()?;
                    let st = h.get("GameStartTime").and_then(|v| v.as_f64()).unwrap_or(0.0);
                    if Some(id) != match_id.as_deref() && st >= act_ms {
                        Some(id.to_string())
                    } else {
                        None
                    }
                })
                .take(5)
                .collect();
            let missing: Vec<&String> = ids.iter().filter(|m| !match_kd.contains_key(*m)).collect();
            if missing.len() as i32 <= riot_budget {
                let mut kills = 0i32;
                let mut deaths = 0i32;
                for mid in &ids {
                    if !match_kd.contains_key(mid) {
                        riot_budget -= 1;
                        if let Ok(det) = riot.pd(&format!("/match-details/v1/matches/{mid}")) {
                            let mut map = HashMap::new();
                            if let Some(pls) = det.get("players").and_then(|v| v.as_array()) {
                                for p in pls {
                                    if let Some(sub) = p.get("subject").and_then(|v| v.as_str()) {
                                        let st = p.get("stats");
                                        let k = st.and_then(|x| x.get("kills")).and_then(|x| x.as_i64()).unwrap_or(0) as i32;
                                        let d = st.and_then(|x| x.get("deaths")).and_then(|x| x.as_i64()).unwrap_or(0) as i32;
                                        map.insert(sub.to_string(), (k, d));
                                    }
                                }
                            }
                            match_kd.insert(mid.clone(), map);
                        }
                    }
                    if let Some((k, d)) = match_kd.get(mid).and_then(|m| m.get(s)) {
                        kills += k;
                        deaths += d;
                    }
                }
                let val = if ids.is_empty() {
                    None
                } else {
                    Some(((kills as f64) / (deaths.max(1) as f64) * 100.0).round() / 100.0)
                };
                kd.insert(s.clone(), val);
            }
        }
    }

    let mut players = Vec::new();
    for (s, is_ally, agent_uuid) in match_players.iter() {
        let a = board_text(&riot.agent_name(agent_uuid), AGENT_MAX_LEN);
        let me = if *s == puuid { 1 } else { 0 };
        let (r, p, k) = if *is_ally || enemy_stats {
            let (cur, peak) = ranks.get(s).copied().unwrap_or((0, 0));
            let kval = match kd.get(s) {
                None => KD_LOADING,
                Some(None) => KD_NONE,
                Some(Some(v)) => *v,
            };
            (cur, peak, kval)
        } else {
            (0, 0, KD_HIDDEN)
        };
        players.push(LivePlayer { t: if *is_ally { 0 } else { 1 }, a, me, r, p, k });
    }
    players.sort_by(|a, b| (a.t, -a.me, -a.r, -a.p).cmp(&(b.t, -b.me, -b.r, -b.p)));
    players.truncate(MAX_PLAYERS);

    let queue = pres.as_ref().and_then(|p| find_key(p, "queueId")).and_then(|v| v.as_str()).unwrap_or("");
    let ally = pres
        .as_ref()
        .and_then(|p| find_key(p, "partyOwnerMatchScoreAllyTeam"))
        .and_then(|v| v.as_i64())
        .unwrap_or(0) as i32;
    let enemy = pres
        .as_ref()
        .and_then(|p| find_key(p, "partyOwnerMatchScoreEnemyTeam"))
        .and_then(|v| v.as_i64())
        .unwrap_or(0) as i32;

    Ok(Some(LivePayload {
        state: state.to_string(),
        map: board_text(&riot.map_name(map_id), MAP_MAX_LEN),
        mode: board_text(&queue_display_name(queue), MODE_MAX_LEN),
        ally,
        enemy,
        players,
    }))
}

fn fetch_kd_stored(
    riot: &RiotClient,
    subject: &str,
    henrik_key: &str,
    henrik_region: &str,
    cur_match_id: Option<&str>,
    pause_until: &mut Option<Instant>,
) -> Option<(i32, i32, i32)> {
    let reg = riot
        .region
        .as_deref()
        .or(if henrik_region.is_empty() { None } else { Some(henrik_region) })
        .unwrap_or("eu");
    let mut kills = 0i32;
    let mut deaths = 0i32;
    let mut games = 0i32;

    for page in 1..=3 {
        let url = format!(
            "https://api.henrikdev.xyz/valorant/v1/by-puuid/stored-matches/{reg}/{subject}?mode=competitive&size=100&page={page}"
        );
        let resp = riot.remote_http.get(&url).set("Authorization", henrik_key).call();
        let body: Value = match resp {
            Ok(r) => r.into_json().ok()?,
            Err(ureq::Error::Status(429, _)) => {
                *pause_until = Some(Instant::now() + Duration::from_secs(60));
                return None;
            }
            Err(ureq::Error::Status(401 | 403, _)) => {
                log::warn!("HenrikDev rejected the API key");
                *pause_until = Some(Instant::now() + Duration::from_secs(600));
                return None;
            }
            Err(_) => return None,
        };
        let data = body.get("data").and_then(|v| v.as_array())?;
        let mut reached_older = false;
        for m in data {
            let meta = m.get("meta");
            let st = m.get("stats");
            let started = meta
                .and_then(|x| x.get("started_at"))
                .and_then(|x| x.as_str())
                .map(parse_iso_ts)
                .unwrap_or(0.0);
            let in_act = if let Some(ref aid) = riot.act_id {
                meta.and_then(|x| x.get("season"))
                    .and_then(|x| x.get("id"))
                    .and_then(|x| x.as_str())
                    == Some(aid.as_str())
            } else if riot.act_start > 0.0 {
                started >= riot.act_start
            } else {
                true
            };
            if !in_act {
                if riot.act_start > 0.0 && started > 0.0 && started < riot.act_start {
                    reached_older = true;
                }
                continue;
            }
            if meta.and_then(|x| x.get("id")).and_then(|x| x.as_str()) == cur_match_id {
                continue;
            }
            kills += st.and_then(|x| x.get("kills")).and_then(|x| x.as_i64()).unwrap_or(0) as i32;
            deaths += st.and_then(|x| x.get("deaths")).and_then(|x| x.as_i64()).unwrap_or(0) as i32;
            games += 1;
        }
        if reached_older || data.len() < 100 {
            break;
        }
    }
    Some((kills, deaths, games))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_glz_and_version_parsers() {
        let log = "Log: https://glz-eu-1.eu.a.pvp.net/core-game/v1\nCI server version: release-09.08-shipping-10-2854321\n";
        assert_eq!(parse_glz_url(log), Some(("eu".into(), "eu".into())));
        assert_eq!(parse_ci_version(log), Some("release-09.08-shipping-10-2854321".into()));
    }

    #[test]
    fn test_find_key_and_ranks() {
        let v = serde_json::json!({"a": [{"nested": {"sessionLoopState": "INGAME"}}]});
        assert_eq!(find_key(&v, "sessionLoopState").and_then(|x| x.as_str()), Some("INGAME"));

        let mmr = serde_json::json!({
            "QueueSkills": {"competitive": {"SeasonalInfoBySeasonID": {
                "act-cur": {"CompetitiveTier": 15, "WinsByTier": {"15": 3}},
                "act-ep4": {"CompetitiveTier": 21, "WinsByTier": {"21": 1}}
            }}}
        });
        let mut starts = HashMap::new();
        starts.insert("act-cur".into(), 1_700_000_000.0);
        starts.insert("act-ep4".into(), 1_650_000_000.0); // pre-EP5 -> 21 + 3 = 24
        assert_eq!(compute_ranks(&mmr, Some("act-cur"), &starts), (15, 24));
    }
}
