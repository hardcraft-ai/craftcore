// SPDX-License-Identifier: Apache-2.0
//! The device's web page and its WebSocket, as the C craftcore serves them: `GET /` is the console page, and `GET /ws`
//! with a WebSocket upgrade (RFC 6455) is a line link like the TCP socket. This module is the protocol only, bytes in
//! and out: reading a request's head, the upgrade's answer, taking frames from a browser apart and the head of a frame
//! going back. The firmware owns the sockets.
//!
//! ```
//! use craftcore::web::{self, Event, Frames};
//! let head = b"GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
//! let req = web::Request::parse(head).unwrap();
//! assert_eq!(req.path, "/ws");
//! assert_eq!(web::accept(req.ws_key.unwrap()).as_str(), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
//!
//! // a browser's frame: text "hi", masked
//! let mut frames = Frames::new();
//! let mut got = Vec::new();
//! assert!(frames.feed(&[0x81, 0x82, 1, 2, 3, 4, b'h' ^ 1, b'i' ^ 2], |e| if let Event::Data(d) = e { got.extend_from_slice(d) }));
//! assert_eq!(got, b"hi");
//! ```

use crate::Str;

/// The head of a request, as far as the device needs it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Request<'a> {
    pub method: &'a str,
    pub path: &'a str,
    /// `Sec-WebSocket-Key`, when the request asks to become a WebSocket.
    pub ws_key: Option<&'a str>,
}

/// Where a request's head ends: the length up to and including the empty line, once it has come.
pub fn head_end(buf: &[u8]) -> Option<usize> {
    buf.windows(4).position(|w| w == b"\r\n\r\n").map(|i| i + 4)
}

impl<'a> Request<'a> {
    /// Reads a request's head (up to its empty line). `None` when it is not HTTP the device understands.
    pub fn parse(head: &'a [u8]) -> Option<Self> {
        let head = core::str::from_utf8(head).ok()?;
        let mut lines = head.split("\r\n");
        let mut first = lines.next()?.split(' ');
        let (method, path, version) = (first.next()?, first.next()?, first.next()?);
        if !version.starts_with("HTTP/1.") || path.is_empty() {
            return None;
        }
        let mut ws_key = None;
        for line in lines {
            let Some((name, value)) = line.split_once(':') else { continue };
            if name.trim().eq_ignore_ascii_case("sec-websocket-key") {
                ws_key = Some(value.trim()).filter(|v| !v.is_empty() && v.len() <= 64);
            }
        }
        Some(Request { method, path, ws_key })
    }
}

/// `Sec-WebSocket-Accept` for a client's key: base64 of SHA-1 of the key and the protocol's GUID.
pub fn accept(key: &str) -> Str<28> {
    let mut h = Sha1::new();
    h.update(key.as_bytes());
    h.update(b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    let mut out = Str::new();
    base64(&h.finish(), &mut out);
    out
}

/// The answer that makes a request a WebSocket, written into `out`; its length.
pub fn upgrade_head(key: &str, out: &mut [u8]) -> usize {
    let mut s = Str::<160>::new();
    use core::fmt::Write;
    let _ = write!(
        s,
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {}\r\n\r\n",
        accept(key).as_str()
    );
    let n = s.as_bytes().len().min(out.len());
    out[..n].copy_from_slice(&s.as_bytes()[..n]);
    n
}

/// The head of a frame from the device: final, binary (op 2) or a control op, unmasked; written into `out`, its
/// length. Lengths up to 65535.
pub fn frame_head(op: u8, len: usize, out: &mut [u8; 4]) -> usize {
    out[0] = 0x80 | (op & 0x0f);
    if len < 126 {
        out[1] = len as u8;
        2
    } else {
        out[1] = 126;
        out[2..4].copy_from_slice(&(len.min(0xffff) as u16).to_be_bytes());
        4
    }
}

/// What a browser's frames carry.
#[derive(Debug, PartialEq, Eq)]
pub enum Event<'a> {
    /// Bytes of a text, binary or continuation frame, in pieces as they come.
    Data(&'a [u8]),
    /// A ping: answer it with a pong (op 0xA) carrying the same bytes.
    Ping(&'a [u8]),
    /// The client closes: answer with a close (op 0x8) and drop the connection.
    Close,
}

/// Takes a browser's frames apart, from bytes in any pieces. A frame's data is handed on as it comes, so a frame may
/// be of any length up to 65535; control frames (ping, close) are kept whole, 125 bytes at most.
pub struct Frames {
    head: [u8; 8],
    head_len: usize,
    need: usize,
    op: u8,
    mask: [u8; 4],
    left: usize,
    at: usize,
    ctl: [u8; 125],
    ctl_len: usize,
}

impl Default for Frames {
    fn default() -> Self {
        Self::new()
    }
}

impl Frames {
    pub const fn new() -> Self {
        Frames { head: [0; 8], head_len: 0, need: 2, op: 0, mask: [0; 4], left: 0, at: 0, ctl: [0; 125], ctl_len: 0 }
    }

    /// Feeds bytes from the connection; `false` when the connection is to be dropped (a frame no browser sends:
    /// unmasked, a 64-bit length, a long control frame, an unknown op).
    pub fn feed(&mut self, mut data: &[u8], mut on: impl FnMut(Event<'_>)) -> bool {
        while !data.is_empty() {
            if self.left == 0 && self.need > 0 {
                // the head: 2 bytes, then the length's extension and the mask
                let k = (self.need - self.head_len).min(data.len());
                self.head[self.head_len..self.head_len + k].copy_from_slice(&data[..k]);
                self.head_len += k;
                data = &data[k..];
                if self.head_len < self.need {
                    break;
                }
                if self.head_len == 2 {
                    if self.head[1] & 0x80 == 0 {
                        return false;
                    }
                    self.need = match self.head[1] & 0x7f {
                        126 => 2 + 2 + 4,
                        127 => return false,
                        _ => 2 + 4,
                    };
                    continue;
                }
                let n = match self.head[1] & 0x7f {
                    126 => u16::from_be_bytes([self.head[2], self.head[3]]) as usize,
                    n => n as usize,
                };
                self.mask.copy_from_slice(&self.head[self.head_len - 4..self.head_len]);
                self.op = self.head[0] & 0x0f;
                if !matches!(self.op, 0x0..=0x2 | 0x8..=0xa) || (self.op >= 8 && n > 125) {
                    return false;
                }
                self.left = n;
                self.at = 0;
                self.ctl_len = 0;
                self.need = 0;
                if n == 0 && !self.frame_end(&mut on) {
                    return false;
                }
                continue;
            }
            // the payload, unmasked as it comes
            let k = self.left.min(data.len());
            let mut piece = [0u8; 64];
            for chunk in data[..k].chunks(piece.len()) {
                for (i, &b) in chunk.iter().enumerate() {
                    piece[i] = b ^ self.mask[(self.at + i) & 3];
                }
                self.at += chunk.len();
                if self.op >= 8 {
                    self.ctl[self.ctl_len..self.ctl_len + chunk.len()].copy_from_slice(&piece[..chunk.len()]);
                    self.ctl_len += chunk.len();
                } else {
                    on(Event::Data(&piece[..chunk.len()]));
                }
            }
            self.left -= k;
            data = &data[k..];
            if self.left == 0 && !self.frame_end(&mut on) {
                return false;
            }
        }
        true
    }

    /// A frame is whole: control frames are handed on now, and the next head is waited for.
    fn frame_end(&mut self, on: &mut impl FnMut(Event<'_>)) -> bool {
        self.head_len = 0;
        self.need = 2;
        match self.op {
            0x8 => {
                on(Event::Close);
                false
            }
            0x9 => {
                on(Event::Ping(&self.ctl[..self.ctl_len]));
                true
            }
            _ => true,
        }
    }
}

fn base64<const N: usize>(data: &[u8], out: &mut Str<N>) {
    const A: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for c in data.chunks(3) {
        let b = [c[0], *c.get(1).unwrap_or(&0), *c.get(2).unwrap_or(&0)];
        let v = (b[0] as u32) << 16 | (b[1] as u32) << 8 | b[2] as u32;
        for i in 0..4 {
            let ch = if i <= c.len() { A[(v >> (18 - 6 * i)) as usize & 63] } else { b'=' };
            let _ = core::fmt::Write::write_char(out, ch as char);
        }
    }
}

/// SHA-1 (FIPS 180-4), for the WebSocket handshake only: the protocol asks for it, nothing here relies on it for
/// security.
struct Sha1 {
    h: [u32; 5],
    block: [u8; 64],
    len: usize,
    total: u64,
}

impl Sha1 {
    fn new() -> Self {
        Sha1 { h: [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0], block: [0; 64], len: 0, total: 0 }
    }
    fn update(&mut self, mut data: &[u8]) {
        self.total += data.len() as u64;
        while !data.is_empty() {
            let k = (64 - self.len).min(data.len());
            self.block[self.len..self.len + k].copy_from_slice(&data[..k]);
            self.len += k;
            data = &data[k..];
            if self.len == 64 {
                self.compress();
                self.len = 0;
            }
        }
    }
    fn finish(mut self) -> [u8; 20] {
        let bits = self.total * 8;
        self.update(&[0x80]);
        while self.len != 56 {
            self.update(&[0]);
        }
        self.update(&bits.to_be_bytes());
        let mut out = [0u8; 20];
        for (o, h) in out.chunks_mut(4).zip(self.h) {
            o.copy_from_slice(&h.to_be_bytes());
        }
        out
    }
    fn compress(&mut self) {
        let mut w = [0u32; 80];
        for (i, c) in self.block.chunks(4).enumerate() {
            w[i] = u32::from_be_bytes([c[0], c[1], c[2], c[3]]);
        }
        for i in 16..80 {
            w[i] = (w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]).rotate_left(1);
        }
        let [mut a, mut b, mut c, mut d, mut e] = self.h;
        for (i, &wi) in w.iter().enumerate() {
            let (f, k) = match i {
                0..=19 => ((b & c) | (!b & d), 0x5A827999),
                20..=39 => (b ^ c ^ d, 0x6ED9EBA1),
                40..=59 => ((b & c) | (b & d) | (c & d), 0x8F1BBCDC),
                _ => (b ^ c ^ d, 0xCA62C1D6),
            };
            let t = a.rotate_left(5).wrapping_add(f).wrapping_add(e).wrapping_add(k).wrapping_add(wi);
            e = d;
            d = c;
            c = b.rotate_left(30);
            b = a;
            a = t;
        }
        for (h, v) in self.h.iter_mut().zip([a, b, c, d, e]) {
            *h = h.wrapping_add(v);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    extern crate std;
    use std::vec::Vec;

    fn sha1_hex(data: &[u8]) -> std::string::String {
        let mut h = Sha1::new();
        h.update(data);
        h.finish().iter().map(|b| std::format!("{b:02x}")).collect()
    }

    #[test]
    fn sha1_vectors() {
        assert_eq!(sha1_hex(b""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
        assert_eq!(sha1_hex(b"abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
        assert_eq!(
            sha1_hex(b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
            "84983e441c3bd26ebaae4aa1f95129e5e54670f1"
        );
        assert_eq!(sha1_hex(&[b'a'; 1000]), "291e9a6c66994949b57ba5e650361e98fc36b1ba");
    }

    #[test]
    fn base64_lengths() {
        for (data, want) in [(&b""[..], ""), (b"f", "Zg=="), (b"fo", "Zm8="), (b"foo", "Zm9v"), (b"foob", "Zm9vYg==")] {
            let mut s = Str::<16>::new();
            base64(data, &mut s);
            assert_eq!(s.as_str(), want);
        }
    }

    #[test]
    fn requests() {
        let r = Request::parse(b"GET / HTTP/1.1\r\nHost: hello.local\r\n\r\n").unwrap();
        assert_eq!((r.method, r.path, r.ws_key), ("GET", "/", None));
        let r = Request::parse(b"GET /ws HTTP/1.1\r\nsec-websocket-key:  abc== \r\n\r\n").unwrap();
        assert_eq!(r.ws_key, Some("abc=="));
        assert!(Request::parse(b"GET /\r\n\r\n").is_none());
        assert!(Request::parse(b"\xff\xfe").is_none());
        assert_eq!(head_end(b"GET / HTTP/1.1\r\n\r\nrest"), Some(18));
        assert_eq!(head_end(b"GET / HTTP/1.1\r\n"), None);
        let mut out = [0u8; 200];
        let n = upgrade_head("dGhlIHNhbXBsZSBub25jZQ==", &mut out);
        assert_eq!(std::str::from_utf8(&out[..n]).unwrap(), "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n");
    }

    fn masked(op: u8, payload: &[u8]) -> Vec<u8> {
        let mask = [0x37, 0xfa, 0x21, 0x3d];
        let mut f = std::vec![0x80 | op];
        if payload.len() < 126 {
            f.push(0x80 | payload.len() as u8);
        } else {
            f.push(0x80 | 126);
            f.extend_from_slice(&(payload.len() as u16).to_be_bytes());
        }
        f.extend_from_slice(&mask);
        f.extend(payload.iter().enumerate().map(|(i, b)| b ^ mask[i & 3]));
        f
    }

    #[derive(Debug, PartialEq)]
    enum Got {
        Data(Vec<u8>),
        Ping(Vec<u8>),
        Close,
    }

    fn run(frames: &mut Frames, bytes: &[u8], piece: usize) -> (Vec<Got>, bool) {
        let mut got = Vec::new();
        let mut data = Vec::new();
        let mut ok = true;
        for p in bytes.chunks(piece.max(1)) {
            ok = frames.feed(p, |e| match e {
                Event::Data(d) => data.extend_from_slice(d),
                Event::Ping(d) => got.push(Got::Ping(d.to_vec())),
                Event::Close => got.push(Got::Close),
            });
            if !ok {
                break;
            }
        }
        if !data.is_empty() {
            got.insert(0, Got::Data(data));
        }
        (got, ok)
    }

    #[test]
    fn frames_in_any_pieces() {
        let long: Vec<u8> = (0..1000u32).map(|i| (i * 7) as u8).collect();
        let mut all = masked(1, b"++id\n");
        all.extend(masked(9, b"ping!"));
        all.extend(masked(2, &long));
        all.extend(masked(0, b""));
        let mut want = b"++id\n".to_vec();
        want.extend_from_slice(&long);
        for piece in [1, 2, 3, 7, 64, 5000] {
            let mut f = Frames::new();
            let (got, ok) = run(&mut f, &all, piece);
            assert!(ok, "piece {piece}");
            assert_eq!(got, std::vec![Got::Data(want.clone()), Got::Ping(b"ping!".to_vec())], "piece {piece}");
        }
    }

    #[test]
    fn close_and_bad_frames() {
        let mut f = Frames::new();
        assert_eq!(run(&mut f, &masked(8, &[3, 232]), 3), (std::vec![Got::Close], false));
        // unmasked, a 64-bit length, a long ping, an unknown op
        for bad in [std::vec![0x81, 0x02, b'h', b'i'], std::vec![0x82, 0xff], masked(9, &[0; 126]), masked(3, b"x")] {
            let mut f = Frames::new();
            assert!(!run(&mut f, &bad, 100).1, "{bad:?}");
        }
    }

    #[test]
    fn heads_out() {
        let mut h = [0u8; 4];
        let n = frame_head(2, 5, &mut h);
        assert_eq!(&h[..n], &[0x82, 5]);
        let n = frame_head(2, 1024, &mut h);
        assert_eq!(&h[..n], &[0x82, 126, 4, 0]);
        let n = frame_head(0xa, 0, &mut h);
        assert_eq!(&h[..n], &[0x8a, 0]);
    }
}
