//! Minimal RFC 6455 synchronous WebSocket client over `std::net::TcpStream` for local LAN ESP32 link.

use std::io::{self, Read, Write};
use std::net::{SocketAddr, TcpStream, ToSocketAddrs};
use std::time::Duration;

use base64::Engine;
use uuid::Uuid;

use crate::utils::{is_lan_ipv4, USER_AGENT};

const WS_GUID: &str = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
const WS_CLOSE_UNAUTH: u16 = 4001;
const MAX_FRAME_BYTES: usize = 16_384;
const MAX_HTTP_HDR: usize = 4_096;

#[derive(Debug)]
pub enum WsError {
    Unauthorized,
    /// Text frame: firmware v2 and older talk JSON.
    OldFirmware,
    Closed,
    Io(String),
    Protocol(String),
}

impl std::fmt::Display for WsError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            WsError::Unauthorized => write!(f, "unauthorized"),
            WsError::OldFirmware => write!(f, "display firmware is older than v3"),
            WsError::Closed => write!(f, "closed"),
            WsError::Io(s) => write!(f, "io: {s}"),
            WsError::Protocol(s) => write!(f, "protocol: {s}"),
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
pub enum WsFrame {
    Binary(Vec<u8>),
    Pong,
}

pub struct WsClient {
    stream: TcpStream,
    buf: Vec<u8>,
}

fn expected_accept(key: &str) -> String {
    let sha1 = ring::digest::digest(&ring::digest::SHA1_FOR_LEGACY_USE_ONLY, format!("{key}{WS_GUID}").as_bytes());
    base64::engine::general_purpose::STANDARD.encode(sha1)
}

/// Largest frame we send is album art (6.3 KB), so 64-bit lengths are not supported.
fn encode_client_frame(opcode: u8, payload: &[u8], mask: [u8; 4]) -> Vec<u8> {
    let len = payload.len();
    assert!(len <= MAX_FRAME_BYTES, "frame too large");
    let mut out = Vec::with_capacity(len + 14);
    out.push(0x80 | (opcode & 0x0F));
    if len < 126 {
        out.push(0x80 | (len as u8));
    } else {
        out.push(0x80 | 126);
        out.extend_from_slice(&(len as u16).to_be_bytes());
    }
    out.extend_from_slice(&mask);
    for (i, &b) in payload.iter().enumerate() {
        out.push(b ^ mask[i & 3]);
    }
    out
}

impl WsClient {
    pub fn connect(host: &str, token: &str, timeout: Duration) -> Result<Self, WsError> {
        if token.bytes().any(|b| b <= 0x20 || b == 0x7F) {
            return Err(WsError::Protocol("invalid token characters".into()));
        }
        let addr: SocketAddr = (host, 80u16)
            .to_socket_addrs()
            .map_err(|e| WsError::Io(e.to_string()))?
            .find(|a| a.is_ipv4())
            .ok_or_else(|| WsError::Io("no IPv4 address".into()))?;
        if !is_lan_ipv4(&addr.ip().to_string()) {
            return Err(WsError::Protocol("refusing non-LAN websocket target".into()));
        }

        let mut stream = TcpStream::connect_timeout(&addr, timeout).map_err(|e| WsError::Io(e.to_string()))?;
        let _ = stream.set_nodelay(true);
        let _ = stream.set_write_timeout(Some(Duration::from_secs(3)));
        let _ = stream.set_read_timeout(Some(timeout));

        let key = base64::engine::general_purpose::STANDARD.encode(Uuid::new_v4().into_bytes());
        let req = format!(
            "GET /ws HTTP/1.1\r\n\
             Host: {host}\r\n\
             User-Agent: {USER_AGENT}\r\n\
             Upgrade: websocket\r\n\
             Connection: Upgrade\r\n\
             Sec-WebSocket-Key: {key}\r\n\
             Sec-WebSocket-Version: 13\r\n\
             X-CYD-Token: {token}\r\n\r\n"
        );
        stream.write_all(req.as_bytes()).map_err(|e| WsError::Io(e.to_string()))?;
        stream.flush().map_err(|e| WsError::Io(e.to_string()))?;

        let mut hdr = Vec::with_capacity(512);
        let mut tmp = [0u8; 256];
        let hdr_end = loop {
            let n = stream.read(&mut tmp).map_err(|e| WsError::Io(e.to_string()))?;
            if n == 0 {
                return Err(WsError::Closed);
            }
            hdr.extend_from_slice(&tmp[..n]);
            if let Some(pos) = hdr.windows(4).position(|w| w == b"\r\n\r\n") {
                break pos + 4;
            }
            if hdr.len() > MAX_HTTP_HDR {
                return Err(WsError::Protocol("HTTP header too large".into()));
            }
        };

        let head_str = String::from_utf8_lossy(&hdr[..hdr_end]);
        let mut lines = head_str.lines();
        let status = lines.next().unwrap_or("");
        if status.contains(" 401 ") || status.contains(" 403 ") {
            return Err(WsError::Unauthorized);
        }
        if !status.contains(" 101 ") {
            return Err(WsError::Protocol(format!("unexpected status: {status}")));
        }

        let want = expected_accept(&key);
        let mut accept_ok = false;
        for line in lines {
            if let Some((k, v)) = line.split_once(':') {
                if k.trim().eq_ignore_ascii_case("sec-websocket-accept") && v.trim() == want {
                    accept_ok = true;
                }
            }
        }
        if !accept_ok {
            return Err(WsError::Protocol("Sec-WebSocket-Accept mismatch".into()));
        }

        let leftover = hdr[hdr_end..].to_vec();
        Ok(Self { stream, buf: leftover })
    }

    pub fn send_binary(&mut self, data: &[u8]) -> Result<(), WsError> {
        self.send_raw(0x2, data)
    }

    pub fn send_ping(&mut self) -> Result<(), WsError> {
        self.send_raw(0x9, &[])
    }

    pub fn close(&mut self) {
        let _ = self.send_raw(0x8, &[]);
        let _ = self.stream.shutdown(std::net::Shutdown::Both);
    }

    fn send_raw(&mut self, opcode: u8, payload: &[u8]) -> Result<(), WsError> {
        let [a, b, c, d, ..] = Uuid::new_v4().into_bytes();
        let mask = [a, b, c, d];
        let frame = encode_client_frame(opcode, payload, mask);
        self.stream.write_all(&frame).map_err(|e| WsError::Io(e.to_string()))
    }

    fn ensure_bytes(&mut self, need: usize, allow_timeout_at_zero: bool) -> Result<bool, WsError> {
        while self.buf.len() < need {
            if !self.buf.is_empty() {
                // Once at least 1 byte of a frame arrived, switch off the short poll slice
                let _ = self.stream.set_read_timeout(Some(Duration::from_secs(3)));
            }
            let mut tmp = [0u8; 1024];
            match self.stream.read(&mut tmp) {
                Ok(0) => return Err(WsError::Closed),
                Ok(n) => self.buf.extend_from_slice(&tmp[..n]),
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e)
                    if (e.kind() == io::ErrorKind::WouldBlock || e.kind() == io::ErrorKind::TimedOut)
                        && allow_timeout_at_zero
                        && self.buf.is_empty() =>
                {
                    return Ok(false);
                }
                Err(e) => return Err(WsError::Io(e.to_string())),
            }
        }
        Ok(true)
    }

    /// Reads the next complete frame within `timeout`, returning `Ok(None)` if idle.
    pub fn poll_frame(&mut self, timeout: Duration) -> Result<Option<WsFrame>, WsError> {
        let _ = self.stream.set_read_timeout(Some(timeout));
        loop {
            if !self.ensure_bytes(2, true)? {
                return Ok(None);
            }
            let _ = self.stream.set_read_timeout(Some(Duration::from_secs(3)));

            let b0 = self.buf[0];
            let b1 = self.buf[1];
            let opcode = b0 & 0x0F;
            // esp_http_server sends every message as one frame, and servers never mask.
            if b0 & 0x80 == 0 || opcode == 0 || b1 & 0x80 != 0 {
                return Err(WsError::Protocol("fragmented or masked frame".into()));
            }
            let mut len = b1 as usize;
            let mut hdr_len = 2usize;

            if len == 126 {
                self.ensure_bytes(4, false)?;
                len = u16::from_be_bytes([self.buf[2], self.buf[3]]) as usize;
                hdr_len = 4;
            } else if len == 127 {
                return Err(WsError::Protocol("frame too large".into()));
            }
            if len > MAX_FRAME_BYTES {
                return Err(WsError::Protocol("frame exceeds cap".into()));
            }
            let total = hdr_len + len;
            self.ensure_bytes(total, false)?;
            let payload = self.buf[hdr_len..total].to_vec();
            self.buf.drain(..total);

            match opcode {
                0x8 => {
                    if payload.len() >= 2 && u16::from_be_bytes([payload[0], payload[1]]) == WS_CLOSE_UNAUTH {
                        return Err(WsError::Unauthorized);
                    }
                    return Err(WsError::Closed);
                }
                0x9 => {
                    self.send_raw(0xA, &payload)?;
                    let _ = self.stream.set_read_timeout(Some(timeout));
                }
                0xA => return Ok(Some(WsFrame::Pong)),
                0x2 => return Ok(Some(WsFrame::Binary(payload))),
                0x1 => return Err(WsError::OldFirmware),
                _ => {
                    let _ = self.stream.set_read_timeout(Some(timeout));
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_sha1_and_rfc6455_accept() {
        assert_eq!(
            expected_accept("dGhlIHNhbXBsZSBub25jZQ=="),
            "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="
        );
    }

    #[test]
    fn test_client_frame_masking_and_extended_len() {
        let mask = [0x37, 0xFA, 0x21, 0x3D];
        let frame = encode_client_frame(0x1, b"Hello", mask);
        assert_eq!(frame, vec![0x81, 0x85, 0x37, 0xFA, 0x21, 0x3D, 0x7F, 0x9F, 0x4D, 0x51, 0x58]);

        // Extended 16-bit length payload (>= 126 bytes, e.g. 6273-byte binary album art frame)
        let big = vec![0xABu8; 6273];
        let enc = encode_client_frame(0x2, &big, [1, 2, 3, 4]);
        assert_eq!(enc[0], 0x82);
        assert_eq!(enc[1], 0x80 | 126);
        assert_eq!(u16::from_be_bytes([enc[2], enc[3]]), 6273);
        assert_eq!(enc.len(), 2 + 2 + 4 + 6273);
        for (i, &b) in enc[8..].iter().enumerate() {
            assert_eq!(b ^ [1, 2, 3, 4][i & 3], 0xAB);
        }
    }
}
