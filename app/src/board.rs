//! ESP32 board HTTP client, LAN UDP discovery (`CYDHUB?`), and UDP button wake listener (`CYDHUB+`/`CYDHUB!`).

use std::collections::{HashMap, HashSet};
use std::net::{IpAddr, Ipv4Addr, SocketAddr, ToSocketAddrs, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};

use base64::Engine;
use serde_json::{json, Value};

use crate::utils::{is_lan_ipv4, normalize_host, MAX_PC_NAME_LEN, USER_AGENT};

pub const DISCOVERY_PORT: u16 = 47321;
const DISCOVERY_PROBE: &[u8] = b"CYDHUB?";
const WAKE_SUBSCRIBE: &[u8] = b"CYDHUB+";
const WAKE_MSG: &[u8] = b"CYDHUB!";
const MDNS_NAME: &str = "cyd-desktop-hub.local";

#[derive(Debug, Clone)]
pub struct DiscoveredBoard {
    pub id: String,
    pub name: String,
    pub ip: String,
    pub fw: String,
}

#[derive(Debug)]
pub enum BoardError {
    Unauthorized,
    PairRejected(String),
    Other(String),
}

impl std::fmt::Display for BoardError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            BoardError::Unauthorized => write!(f, "unauthorized"),
            BoardError::PairRejected(r) => write!(f, "pair rejected: {r}"),
            BoardError::Other(s) => write!(f, "{s}"),
        }
    }
}

fn resolve_ipv4(host: &str) -> Option<Ipv4Addr> {
    if let Ok(ip) = host.parse::<Ipv4Addr>() {
        return Some(ip);
    }
    (host, 80u16)
        .to_socket_addrs()
        .ok()?
        .find_map(|sa| match sa.ip() {
            IpAddr::V4(v4) => Some(v4),
            _ => None,
        })
}

pub fn discover_boards() -> Vec<DiscoveredBoard> {
    let mut found: HashMap<String, DiscoveredBoard> = HashMap::new();
    if let Ok(sock) = UdpSocket::bind("0.0.0.0:0") {
        let _ = sock.set_broadcast(true);
        let _ = sock.set_read_timeout(Some(Duration::from_millis(200)));

        let mut targets: HashSet<SocketAddr> = HashSet::new();
        targets.insert(SocketAddr::from(([255, 255, 255, 255], DISCOVERY_PORT)));
        for target in targets {
            let _ = sock.send_to(DISCOVERY_PROBE, target);
        }

        let end = Instant::now() + Duration::from_millis(1500);
        let mut buf = [0u8; 1024];
        while Instant::now() < end {
            match sock.recv_from(&mut buf) {
                Ok((n, addr)) => {
                    let Ok(info) = serde_json::from_slice::<Value>(&buf[..n]) else { continue };
                    if info.get("cydhub").and_then(|v| v.as_i64()) != Some(1) {
                        continue;
                    }
                    let src_ip = normalize_host(&addr.ip().to_string());
                    if is_lan_ipv4(&src_ip) {
                        let id = info.get("id").and_then(|v| v.as_str()).unwrap_or("").to_string();
                        let key = if id.is_empty() { src_ip.clone() } else { id.clone() };
                        found.insert(
                            key,
                            DiscoveredBoard {
                                id,
                                name: info.get("name").and_then(|v| v.as_str()).unwrap_or("cyd-desktop-hub").to_string(),
                                ip: src_ip,
                                fw: info.get("fw").and_then(|v| v.as_str()).unwrap_or("").to_string(),
                            },
                        );
                    }
                }
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock || e.kind() == std::io::ErrorKind::TimedOut => {
                    continue
                }
                Err(_) => break,
            }
        }
    }

    if found.is_empty() {
        if let Some(ip4) = resolve_ipv4(MDNS_NAME) {
            let ip = ip4.to_string();
            if is_lan_ipv4(&ip) {
                let agent = ureq::AgentBuilder::new()
                    .redirects(0)
                    .timeout(Duration::from_secs(2))
                    .user_agent(USER_AGENT)
                    .build();
                if let Ok(r) = agent.get(&format!("http://{ip}/api/state")).call() {
                    if let Ok(val) = r.into_json::<Value>() {
                        let st = val.get("status");
                        let id = st.and_then(|s| s.get("id")).and_then(|v| v.as_str()).unwrap_or("").to_string();
                        let fw = st.and_then(|s| s.get("fw")).and_then(|v| v.as_str()).unwrap_or("").to_string();
                        let key = if id.is_empty() { ip.clone() } else { id.clone() };
                        found.insert(
                            key,
                            DiscoveredBoard {
                                id,
                                name: "cyd-desktop-hub".into(),
                                ip,
                                fw,
                            },
                        );
                    }
                }
            }
        }
    }

    found.into_values().collect()
}

pub struct BoardClient {
    pub ip: String,
    pub token: String,
    http: ureq::Agent,
}

impl BoardClient {
    pub fn new(raw_ip: &str, token: String) -> Result<Self, BoardError> {
        let ip = normalize_host(raw_ip);
        if ip.is_empty() {
            return Err(BoardError::Other(format!("invalid board host: {raw_ip:?}")));
        }
        let http = ureq::AgentBuilder::new()
            .redirects(0)
            .timeout_connect(Duration::from_secs(2))
            .timeout_read(Duration::from_secs(4))
            .user_agent(USER_AGENT)
            .build();
        Ok(Self { ip, token, http })
    }

    fn url(&self, path: &str) -> String {
        format!("http://{}{}", self.ip, path)
    }

    fn handle_resp(res: Result<ureq::Response, ureq::Error>) -> Result<Value, BoardError> {
        match res {
            Ok(r) => r.into_json::<Value>().map_err(|e| BoardError::Other(e.to_string())),
            Err(ureq::Error::Status(401, _)) => Err(BoardError::Unauthorized),
            Err(ureq::Error::Status(code, _)) => Err(BoardError::Other(format!("HTTP {code}"))),
            Err(e) => Err(BoardError::Other(e.to_string())),
        }
    }

    pub fn pair_start(&self) -> Result<Value, BoardError> {
        Self::handle_resp(
            self.http
                .post(&self.url("/api/pair/start"))
                .set("Connection", "close")
                .call(),
        )
    }

    pub fn pair(&mut self, code: &str, name: &str) -> Result<Value, BoardError> {
        let short_name: String = name.chars().take(MAX_PC_NAME_LEN).collect();
        let body = json!({ "code": code, "name": short_name });
        let res = self
            .http
            .post(&self.url("/api/pair"))
            .set("Connection", "close")
            .set("Content-Type", "application/json")
            .send_string(&body.to_string());
        match res {
            Err(ureq::Error::Status(403, r)) => {
                let reason = r
                    .into_json::<Value>()
                    .ok()
                    .and_then(|v| v.get("error")?.as_str().map(String::from))
                    .unwrap_or_else(|| "wrong_code".into());
                Err(BoardError::PairRejected(reason))
            }
            other => {
                let data = Self::handle_resp(other)?;
                if let Some(tok) = data.get("token").and_then(|v| v.as_str()) {
                    self.token = tok.to_string();
                }
                Ok(data)
            }
        }
    }

    pub fn agent_config(&self) -> Result<Value, BoardError> {
        let mut req = self.http.get(&self.url("/api/agent-config")).set("Connection", "close");
        if !self.token.is_empty() {
            req = req.set("X-CYD-Token", &self.token);
        }
        Self::handle_resp(req.call())
    }

    pub fn post_pc(&self, payload: &Value) -> Result<Value, BoardError> {
        let mut req = self
            .http
            .post(&self.url("/api/pc"))
            .timeout(Duration::from_secs(3))
            .set("Connection", "close")
            .set("Content-Type", "application/json");
        if !self.token.is_empty() {
            req = req.set("X-CYD-Token", &self.token);
        }
        Self::handle_resp(req.send_string(&payload.to_string()))
    }

    pub fn post_media_art(&self, rgb565: &[u8]) -> Result<Value, BoardError> {
        let body = if rgb565.is_empty() {
            String::new()
        } else {
            base64::engine::general_purpose::STANDARD.encode(rgb565)
        };
        let mut req = self
            .http
            .post(&self.url("/api/media-art"))
            .timeout(Duration::from_secs(4))
            .set("Connection", "close")
            .set("Content-Type", "text/plain");
        if !self.token.is_empty() {
            req = req.set("X-CYD-Token", &self.token);
        }
        Self::handle_resp(req.send_string(&body))
    }
}

/// Subscribes to UDP button wake datagrams (`CYDHUB+` -> `CYDHUB!`).
/// Fixes review issues: resolves `.local` hostnames to IPv4 and never calls recv_from when unpaired.
pub fn spawn_wake_listener<F, W>(
    get_host: F,
    on_wake: W,
    stop: Arc<AtomicBool>,
) -> std::thread::JoinHandle<()>
where
    F: Fn() -> Option<String> + Send + 'static,
    W: Fn() + Send + 'static,
{
    std::thread::Builder::new()
        .name("wake".into())
        .spawn(move || {
            let Ok(sock) = UdpSocket::bind("0.0.0.0:0") else { return };
            let _ = sock.set_read_timeout(Some(Duration::from_secs(1)));

            let mut last_host = String::new();
            let mut resolved_ip: Option<Ipv4Addr> = None;
            let mut last_sent = Instant::now() - Duration::from_secs(30);
            let mut buf = [0u8; 64];

            while !stop.load(Ordering::Relaxed) {
                let Some(host) = get_host() else {
                    last_host.clear();
                    resolved_ip = None;
                    std::thread::sleep(Duration::from_secs(1));
                    continue;
                };
                if host != last_host || resolved_ip.is_none() {
                    resolved_ip = resolve_ipv4(&host);
                    last_host = host;
                    last_sent = Instant::now() - Duration::from_secs(30);
                }
                let Some(ip4) = resolved_ip else {
                    std::thread::sleep(Duration::from_secs(1));
                    continue;
                };
                if last_sent.elapsed() >= Duration::from_secs(10) {
                    let _ = sock.send_to(WAKE_SUBSCRIBE, SocketAddr::from((ip4, DISCOVERY_PORT)));
                    last_sent = Instant::now();
                }
                if let Ok((n, addr)) = sock.recv_from(&mut buf) {
                    if &buf[..n] == WAKE_MSG && addr.ip() == IpAddr::V4(ip4) {
                        on_wake();
                    }
                }
            }
        })
        .expect("spawn wake thread")
}
