//! Minimal RFC 6455 synchronous WebSocket client over `std::net::TcpStream` for local LAN ESP32 link.

use std::io::{self, Read, Write};
use std::net::{SocketAddr, TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use base64::Engine;

use crate::utils::{is_lan_ipv4, USER_AGENT};

const WS_GUID: &str = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
const WS_CLOSE_UNAUTH: u16 = 4001;
const MAX_FRAME_BYTES: usize = 16_384;
const MAX_HTTP_HDR: usize = 4_096;

#[derive(Debug)]
pub enum WsError {
    Unauthorized,
    Closed,
    Io(String),
    Protocol(String),
}

impl std::fmt::Display for WsError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            WsError::Unauthorized => write!(f, "unauthorized"),
            WsError::Closed => write!(f, "closed"),
            WsError::Io(s) => write!(f, "io: {s}"),
            WsError::Protocol(s) => write!(f, "protocol: {s}"),
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
pub enum WsFrame {
    #[allow(dead_code)]
    Text(String),
    Binary(Vec<u8>),
    Pong,
}

pub struct WsClient {
    stream: TcpStream,
    buf: Vec<u8>,
}

fn next_mask_bytes() -> [u8; 4] {
    static CTR: AtomicU64 = AtomicU64::new(1);
    let n = CTR.fetch_add(1, Ordering::Relaxed);
    let t = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos() as u64)
        .unwrap_or(0x9E37_79B9_7F4A_7C15);
    let mut x = t ^ n.wrapping_mul(0x9E37_79B9_7F4A_7C15);
    x ^= x >> 30;
    x = x.wrapping_mul(0xBF58_476D_1CE4_E5B9);
    x ^= x >> 27;
    (x as u32).to_be_bytes()
}

fn make_ws_key() -> String {
    let mut raw = [0u8; 16];
    for chunk in raw.chunks_exact_mut(4) {
        chunk.copy_from_slice(&next_mask_bytes());
    }
    base64::engine::general_purpose::STANDARD.encode(raw)
}

/// Pure-Rust SHA-1 (FIPS 180-4) used strictly for RFC 6455 Sec-WebSocket-Accept verification.
pub fn sha1(data: &[u8]) -> [u8; 20] {
    let mut h0: u32 = 0x67452301;
    let mut h1: u32 = 0xEFCDAB89;
    let mut h2: u32 = 0x98BADCFE;
    let mut h3: u32 = 0x10325476;
    let mut h4: u32 = 0xC3D2E1F0;

    let bit_len = (data.len() as u64) * 8;
    let mut msg = data.to_vec();
    msg.push(0x80);
    while msg.len() % 64 != 56 {
        msg.push(0);
    }
    msg.extend_from_slice(&bit_len.to_be_bytes());

    for block in msg.chunks_exact(64) {
        let mut w = [0u32; 80];
        for i in 0..16 {
            w[i] = u32::from_be_bytes([block[i * 4], block[i * 4 + 1], block[i * 4 + 2], block[i * 4 + 3]]);
        }
        for i in 16..80 {
            w[i] = (w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]).rotate_left(1);
        }
        let (mut a, mut b, mut c, mut d, mut e) = (h0, h1, h2, h3, h4);
        for (i, &wi) in w.iter().enumerate() {
            let (f, k) = match i {
                0..=19 => ((b & c) | ((!b) & d), 0x5A827999u32),
                20..=39 => (b ^ c ^ d, 0x6ED9EBA1u32),
                40..=59 => ((b & c) | (b & d) | (c & d), 0x8F1BBCDCu32),
                _ => (b ^ c ^ d, 0xCA62C1D6u32),
            };
            let temp = a
                .rotate_left(5)
                .wrapping_add(f)
                .wrapping_add(e)
                .wrapping_add(k)
                .wrapping_add(wi);
            e = d;
            d = c;
            c = b.rotate_left(30);
            b = a;
            a = temp;
        }
        h0 = h0.wrapping_add(a);
        h1 = h1.wrapping_add(b);
        h2 = h2.wrapping_add(c);
        h3 = h3.wrapping_add(d);
        h4 = h4.wrapping_add(e);
    }

    let mut out = [0u8; 20];
    for (i, h) in [h0, h1, h2, h3, h4].iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&h.to_be_bytes());
    }
    out
}

pub fn expected_accept(key: &str) -> String {
    let mut s = String::with_capacity(key.len() + WS_GUID.len());
    s.push_str(key);
    s.push_str(WS_GUID);
    base64::engine::general_purpose::STANDARD.encode(sha1(s.as_bytes()))
}

pub fn encode_client_frame(opcode: u8, payload: &[u8], mask: [u8; 4]) -> Vec<u8> {
    let len = payload.len();
    let mut out = Vec::with_capacity(len + 14);
    out.push(0x80 | (opcode & 0x0F));
    if len < 126 {
        out.push(0x80 | (len as u8));
    } else if len <= 65535 {
        out.push(0x80 | 126);
        out.extend_from_slice(&(len as u16).to_be_bytes());
    } else {
        out.push(0x80 | 127);
        out.extend_from_slice(&(len as u64).to_be_bytes());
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

        let key = make_ws_key();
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

    #[allow(dead_code)]
    pub fn send_text(&mut self, text: &str) -> Result<(), WsError> {
        self.send_raw(0x1, text.as_bytes())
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
        let frame = encode_client_frame(opcode, payload, next_mask_bytes());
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
        let mut frag_op: Option<u8> = None;
        let mut frag_buf: Vec<u8> = Vec::new();
        loop {
            if !self.ensure_bytes(2, frag_op.is_none())? {
                return Ok(None);
            }
            let _ = self.stream.set_read_timeout(Some(Duration::from_secs(3)));

            let b0 = self.buf[0];
            let b1 = self.buf[1];
            let fin = (b0 & 0x80) != 0;
            let opcode = b0 & 0x0F;
            let masked = (b1 & 0x80) != 0;
            let mut len = (b1 & 0x7F) as usize;
            let mut hdr_len = 2usize;

            if len == 126 {
                self.ensure_bytes(4, false)?;
                len = u16::from_be_bytes([self.buf[2], self.buf[3]]) as usize;
                hdr_len = 4;
            } else if len == 127 {
                self.ensure_bytes(10, false)?;
                let v = u64::from_be_bytes(self.buf[2..10].try_into().unwrap());
                if v > MAX_FRAME_BYTES as u64 {
                    return Err(WsError::Protocol("frame too large".into()));
                }
                len = v as usize;
                hdr_len = 10;
            }
            if len > MAX_FRAME_BYTES {
                return Err(WsError::Protocol("frame exceeds cap".into()));
            }
            let mask_len = if masked { 4 } else { 0 };
            let total = hdr_len + mask_len + len;
            self.ensure_bytes(total, false)?;

            let mut payload = self.buf[hdr_len + mask_len..total].to_vec();
            if masked {
                let mask = &self.buf[hdr_len..hdr_len + 4];
                for (i, b) in payload.iter_mut().enumerate() {
                    *b ^= mask[i & 3];
                }
            }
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
                    if frag_op.is_none() {
                        let _ = self.stream.set_read_timeout(Some(timeout));
                    }
                }
                0xA => {
                    if frag_op.is_none() {
                        return Ok(Some(WsFrame::Pong));
                    }
                }
                0x0 | 0x1 | 0x2 => {
                    let eff_op = if opcode == 0x0 {
                        frag_op.ok_or_else(|| WsError::Protocol("unexpected continuation".into()))?
                    } else {
                        if frag_op.is_some() {
                            return Err(WsError::Protocol("interleaved data frame".into()));
                        }
                        opcode
                    };
                    if frag_buf.len() + payload.len() > MAX_FRAME_BYTES {
                        return Err(WsError::Protocol("fragmented frame exceeds cap".into()));
                    }
                    if fin {
                        let data = if frag_buf.is_empty() {
                            payload
                        } else {
                            frag_buf.extend_from_slice(&payload);
                            frag_buf
                        };
                        return if eff_op == 0x1 {
                            String::from_utf8(data)
                                .map(|s| Some(WsFrame::Text(s)))
                                .map_err(|_| WsError::Protocol("invalid utf-8".into()))
                        } else {
                            Ok(Some(WsFrame::Binary(data)))
                        };
                    } else {
                        frag_op = Some(eff_op);
                        frag_buf.extend_from_slice(&payload);
                    }
                }
                _ => {
                    if frag_op.is_none() {
                        let _ = self.stream.set_read_timeout(Some(timeout));
                    }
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
