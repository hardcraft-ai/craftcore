// SPDX-License-Identifier: Apache-2.0
//! Multicast DNS (RFC 6762) and DNS-SD (RFC 6763), the answering side only: a device answers to `<name>.local`, and
//! when it has a service on its TCP port, to that service too, so that a computer finds it by name without a DNS
//! server. Packets in and out are plain bytes: the firmware owns the UDP socket on port 5353, joins 224.0.0.251, gives
//! each packet that comes in to [`Host::reply`] and sends what comes back.
//!
//! ```
//! use craftcore::mdns::{Host, To};
//! let host = Host { name: "hello-e327da", addr: [10, 0, 0, 7], service: None, port: 5025 };
//! // a query for hello-e327da.local, type A
//! let mut q = vec![0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0];
//! q.extend_from_slice(b"\x0chello-e327da\x05local\x00\x00\x01\x00\x01");
//! let mut out = [0u8; 512];
//! let (n, to) = host.reply(&q, 5353, &mut out).unwrap();
//! assert_eq!(to, To::Group);
//! // the answer: the name, type A, class, time to live, length, then the address
//! assert_eq!(&out[12 + 30..12 + 34], &[10, 0, 0, 7]);
//! assert!(n > 12 + 34); // and after it, that the name has no IPv6 address
//! ```
//!
//! Left out: probing for a name already taken (the name is hashed from the chip's own id) and known-answer
//! suppression (a few answers too many cost nothing on a small network).

/// The mDNS group and port.
pub const GROUP: [u8; 4] = [224, 0, 0, 251];
pub const PORT: u16 = 5353;

const A: u16 = 1;
const PTR: u16 = 12;
const TXT: u16 = 16;
const SRV: u16 = 33;
const AAAA: u16 = 28;
const NSEC: u16 = 47;
const ANY: u16 = 255;
/// Class IN with the cache-flush bit: the record is this device's alone.
const UNIQUE: u16 = 0x8001;
const SHARED: u16 = 1;

/// Where a reply goes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum To {
    /// To the group, 224.0.0.251 port 5353.
    Group,
    /// Back to the address and port the query came from: a plain DNS resolver asking port 5353 directly.
    Sender,
}

/// What the device answers for.
#[derive(Debug, Clone, Copy)]
pub struct Host<'a> {
    /// The device's name without `.local`, e.g. `hello-e327da`.
    pub name: &'a str,
    /// Its IPv4 address.
    pub addr: [u8; 4],
    /// The DNS-SD service type of its TCP port, e.g. `_scpi-raw`; `None` for none.
    pub service: Option<&'a str>,
    /// The TCP port the service is on.
    pub port: u16,
}

// The records a reply can hold, as bits.
const R_A: u8 = 1;
const R_PTR: u8 = 2;
const R_SRV: u8 = 4;
const R_TXT: u8 = 8;
const R_SERVICES: u8 = 16;
/// "This name has an IPv4 address and nothing else" (RFC 6762 6.1): a computer asking for IPv6 too need not wait.
const R_NSEC: u8 = 32;

impl Host<'_> {
    /// The reply to a packet that came in from `port`, written into `out`: its length and where it goes. `None` when
    /// the packet is not a query, asks nothing of this device, or the reply does not fit.
    pub fn reply(&self, packet: &[u8], port: u16, out: &mut [u8]) -> Option<(usize, To)> {
        if packet.len() < 12 || packet[2] & 0x80 != 0 || packet[2] & 0x78 != 0 {
            return None; // a response, or not a standard query
        }
        let questions = u16::from_be_bytes([packet[4], packet[5]]);
        let (mut answers, mut at) = (0u8, 12);
        for _ in 0..questions {
            let end = skip_name(packet, at)?;
            if end + 4 > packet.len() {
                return None;
            }
            let kind = u16::from_be_bytes([packet[end], packet[end + 1]]);
            answers |= self.answers(packet, at, kind);
            at = end + 4;
        }
        if answers == 0 {
            return None;
        }
        let legacy = port != PORT;
        let mut w = Writer { out, at: 12, full: false };
        if legacy {
            // RFC 6762 6.7: the id back, and the questions as they were (names compressed in them point to the same
            // places, since the header before them is as long)
            w.bytes(&packet[12..at]);
        }
        let mut more = 0;
        if answers & (R_PTR | R_SRV) != 0 && self.service.is_some() {
            more |= R_SRV | R_TXT | R_A;
        }
        if (answers | more) & R_A != 0 {
            more |= R_NSEC;
        }
        if answers & R_NSEC != 0 {
            more |= R_A;
        }
        if legacy {
            more = 0; // a plain resolver gets what it asked for
        }
        let more = more & !answers;
        let an = self.records(&mut w, answers, legacy);
        let ar = self.records(&mut w, more, legacy);
        if w.full {
            return None;
        }
        let n = w.at;
        let id = if legacy { [packet[0], packet[1]] } else { [0, 0] };
        let qd = if legacy { questions } else { 0 };
        out[..12].copy_from_slice(&[id[0], id[1], 0x84, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
        out[4..6].copy_from_slice(&qd.to_be_bytes());
        out[6..8].copy_from_slice(&an.to_be_bytes());
        out[10..12].copy_from_slice(&ar.to_be_bytes());
        Some((n, if legacy { To::Sender } else { To::Group }))
    }

    /// An unsolicited response with every record, sent to the group when the device gets its address (twice, a
    /// second apart, RFC 6762 8.3), so that caches that held an old address learn the new one.
    pub fn announce(&self, out: &mut [u8]) -> Option<usize> {
        let all = if self.service.is_some() { R_A | R_NSEC | R_PTR | R_SRV | R_TXT | R_SERVICES } else { R_A | R_NSEC };
        let mut w = Writer { out, at: 12, full: false };
        let an = self.records(&mut w, all, false);
        if w.full {
            return None;
        }
        let n = w.at;
        out[..12].copy_from_slice(&[0, 0, 0x84, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
        out[6..8].copy_from_slice(&an.to_be_bytes());
        Some(n)
    }

    /// The records a question asks for.
    fn answers(&self, p: &[u8], at: usize, kind: u16) -> u8 {
        let mut r = 0;
        if name_is(p, at, &[self.name, "local"]) {
            r |= match kind {
                A => R_A,
                ANY => R_A | R_NSEC,
                AAAA => R_NSEC,
                _ => 0,
            };
        }
        if let Some(s) = self.service {
            if (kind == PTR || kind == ANY) && name_is(p, at, &[s, "_tcp", "local"]) {
                r |= R_PTR;
            }
            if name_is(p, at, &[self.name, s, "_tcp", "local"]) {
                r |= match kind {
                    SRV => R_SRV,
                    TXT => R_TXT,
                    ANY => R_SRV | R_TXT,
                    _ => 0,
                };
            }
            if (kind == PTR || kind == ANY) && name_is(p, at, &["_services", "_dns-sd", "_udp", "local"]) {
                r |= R_SERVICES;
            }
        }
        r
    }

    /// Writes the records named by the bits; their number.
    fn records(&self, w: &mut Writer, which: u8, legacy: bool) -> u16 {
        // a plain resolver keeps answers 10 s at most (RFC 6762 6.7)
        // and no cache-flush bit (RFC 6762 10.2): it would read it as another class
        let (short, long) = if legacy { (10, 10) } else { (120, 4500) };
        let unique = if legacy { SHARED } else { UNIQUE };
        let host = [self.name, "local"];
        let mut n = 0;
        if which & R_A != 0 {
            w.record(&host, A, unique, short);
            w.rdata(|w| w.bytes(&self.addr));
            n += 1;
        }
        if which & R_NSEC != 0 {
            w.record(&host, NSEC, unique, short);
            w.rdata(|w| {
                w.name(&host);
                w.bytes(&[0, 1, 0x40]); // window 0, one byte: type 1 (A) alone
            });
            n += 1;
        }
        if let Some(s) = self.service {
            let kind = [s, "_tcp", "local"];
            let instance = [self.name, s, "_tcp", "local"];
            if which & R_PTR != 0 {
                w.record(&kind, PTR, SHARED, long);
                w.rdata(|w| w.name(&instance));
                n += 1;
            }
            if which & R_SRV != 0 {
                w.record(&instance, SRV, unique, short);
                w.rdata(|w| {
                    w.bytes(&[0, 0, 0, 0]);
                    w.bytes(&self.port.to_be_bytes());
                    w.name(&host);
                });
                n += 1;
            }
            if which & R_TXT != 0 {
                w.record(&instance, TXT, unique, long);
                w.rdata(|w| w.bytes(&[0])); // no keys: one empty string
                n += 1;
            }
            if which & R_SERVICES != 0 {
                w.record(&["_services", "_dns-sd", "_udp", "local"], PTR, SHARED, long);
                w.rdata(|w| w.name(&kind));
                n += 1;
            }
        }
        n
    }
}

struct Writer<'a> {
    out: &'a mut [u8],
    at: usize,
    full: bool,
}

impl Writer<'_> {
    fn bytes(&mut self, b: &[u8]) {
        if self.full || self.at + b.len() > self.out.len() {
            self.full = true;
            return;
        }
        self.out[self.at..self.at + b.len()].copy_from_slice(b);
        self.at += b.len();
    }
    fn name(&mut self, labels: &[&str]) {
        for l in labels {
            let l = &l.as_bytes()[..l.len().min(63)];
            self.bytes(&[l.len() as u8]);
            self.bytes(l);
        }
        self.bytes(&[0]);
    }
    fn record(&mut self, name: &[&str], kind: u16, class: u16, ttl: u32) {
        self.name(name);
        self.bytes(&kind.to_be_bytes());
        self.bytes(&class.to_be_bytes());
        self.bytes(&ttl.to_be_bytes());
    }
    /// The record's data, with its length before it.
    fn rdata(&mut self, f: impl FnOnce(&mut Self)) {
        let len_at = self.at;
        self.bytes(&[0, 0]);
        f(self);
        if !self.full {
            let len = (self.at - len_at - 2) as u16;
            self.out[len_at..len_at + 2].copy_from_slice(&len.to_be_bytes());
        }
    }
}

/// Where the name at `at` ends (after its zero or its pointer).
fn skip_name(p: &[u8], mut at: usize) -> Option<usize> {
    loop {
        let len = *p.get(at)? as usize;
        match len {
            0 => return Some(at + 1),
            l if l & 0xc0 == 0xc0 => return if at + 1 < p.len() { Some(at + 2) } else { None },
            l if l & 0xc0 != 0 => return None,
            l => at += 1 + l,
        }
    }
}

/// Whether the name at `at` is `labels`, letters of either case, following compression pointers.
fn name_is(p: &[u8], mut at: usize, labels: &[&str]) -> bool {
    let (mut i, mut hops) = (0, 0);
    loop {
        let Some(&len) = p.get(at) else { return false };
        if len & 0xc0 == 0xc0 {
            let Some(&lo) = p.get(at + 1) else { return false };
            hops += 1;
            if hops > 8 {
                return false;
            }
            at = ((len as usize & 0x3f) << 8) | lo as usize;
            continue;
        }
        if len & 0xc0 != 0 {
            return false;
        }
        if len == 0 {
            return i == labels.len();
        }
        let Some(label) = p.get(at + 1..at + 1 + len as usize) else { return false };
        match labels.get(i) {
            Some(want) if want.as_bytes().eq_ignore_ascii_case(label) => {}
            _ => return false,
        }
        i += 1;
        at += 1 + len as usize;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    extern crate std;
    use std::vec::Vec;

    fn query(id: u16, qs: &[(&[&str], u16)]) -> Vec<u8> {
        let mut p = Vec::from(id.to_be_bytes());
        p.extend_from_slice(&[0, 0]);
        p.extend_from_slice(&(qs.len() as u16).to_be_bytes());
        p.extend_from_slice(&[0, 0, 0, 0, 0, 0]);
        for (name, kind) in qs {
            for l in *name {
                p.push(l.len() as u8);
                p.extend_from_slice(l.as_bytes());
            }
            p.push(0);
            p.extend_from_slice(&kind.to_be_bytes());
            p.extend_from_slice(&[0x80, 1]); // QU bit set, class IN
        }
        p
    }

    const PLAIN: Host = Host { name: "hello-e327da", addr: [10, 10, 10, 111], service: None, port: 5025 };
    const SCPI: Host = Host { name: "buscraft-1a2b3c", addr: [192, 168, 1, 9], service: Some("_scpi-raw"), port: 5025 };

    fn counts(r: &[u8]) -> [u16; 4] {
        [0, 1, 2, 3].map(|i| u16::from_be_bytes([r[4 + 2 * i], r[5 + 2 * i]]))
    }

    #[test]
    fn a_record() {
        let mut out = [0u8; 512];
        let q = query(0, &[(&["HELLO-E327DA", "local"], A)]);
        let (n, to) = PLAIN.reply(&q, PORT, &mut out).unwrap();
        assert_eq!(to, To::Group);
        assert_eq!(counts(&out), [0, 1, 0, 1]); // A, then NSEC
        assert_eq!(&out[2..4], &[0x84, 0]);
        let mut want = Vec::from(&b"\x0chello-e327da\x05local\x00\x00\x01\x80\x01\x00\x00\x00\x78\x00\x04"[..]);
        want.extend_from_slice(&[10, 10, 10, 111]);
        want.extend_from_slice(b"\x0chello-e327da\x05local\x00\x00\x2f\x80\x01\x00\x00\x00\x78\x00\x17");
        want.extend_from_slice(b"\x0chello-e327da\x05local\x00\x00\x01\x40");
        assert_eq!(&out[12..n], &want[..]);
        // IPv6 asked: no such address, said by NSEC, and the IPv4 one beside it
        PLAIN.reply(&query(0, &[(&["hello-e327da", "local"], AAAA)]), PORT, &mut out).unwrap();
        assert_eq!(counts(&out), [0, 1, 0, 1]);
        assert_eq!(&out[32..34], &[0, 47]);
    }

    #[test]
    fn not_ours() {
        let mut out = [0u8; 512];
        assert!(PLAIN.reply(&query(0, &[(&["other-000000", "local"], A)]), PORT, &mut out).is_none());
        assert!(PLAIN.reply(&query(0, &[(&["hello-e327da", "local"], TXT)]), PORT, &mut out).is_none());
        assert!(PLAIN.reply(&query(0, &[(&["hello-e327da", "local", "x"], A)]), PORT, &mut out).is_none());
        let mut resp = query(0, &[(&["hello-e327da", "local"], A)]);
        resp[2] = 0x84; // a response, not a query
        assert!(PLAIN.reply(&resp, PORT, &mut out).is_none());
        assert!(PLAIN.reply(&query(0, &[(&["_scpi-raw", "_tcp", "local"], PTR)]), PORT, &mut out).is_none());
    }

    #[test]
    fn plain_resolver_gets_id_and_question_back() {
        let mut out = [0u8; 512];
        let q = query(0x1234, &[(&["hello-e327da", "local"], A)]);
        let (n, to) = PLAIN.reply(&q, 49152, &mut out).unwrap();
        assert_eq!(to, To::Sender);
        assert_eq!(&out[..2], &[0x12, 0x34]);
        assert_eq!(counts(&out), [1, 1, 0, 0]);
        assert_eq!(&out[12..q.len()], &q[12..]);
        assert_eq!(&out[n - 10..n - 6], &[0, 0, 0, 10]); // ttl 10 s
        assert_eq!(&out[n - 12..n - 10], &[0, 1]); // class IN, no cache-flush bit
    }

    #[test]
    fn compressed_question() {
        // the second question names "local" by a pointer into the first
        let mut q = query(0, &[(&["other-000000", "local"], A)]);
        q[5] = 2;
        q.extend_from_slice(b"\x0chello-e327da\xc0\x19\x00\x01\x00\x01");
        let mut out = [0u8; 512];
        let (_, _) = PLAIN.reply(&q, PORT, &mut out).unwrap();
        assert_eq!(counts(&out), [0, 1, 0, 1]);
        // a pointer loop is no answer, not a hang
        let mut bad = Vec::from(&q[..12]);
        bad[5] = 1;
        bad.extend_from_slice(b"\xc0\x0c\x00\x01\x00\x01");
        assert!(PLAIN.reply(&bad, PORT, &mut out).is_none());
    }

    #[test]
    fn service() {
        let mut out = [0u8; 512];
        let (n, _) = SCPI.reply(&query(0, &[(&["_scpi-raw", "_tcp", "local"], PTR)]), PORT, &mut out).unwrap();
        assert_eq!(counts(&out), [0, 1, 0, 4]); // PTR, then SRV, TXT, A and NSEC
        let r = &out[..n];
        let has = |b: &[u8]| r.windows(b.len()).any(|w| w == b);
        assert!(has(b"\x0fbuscraft-1a2b3c\x09_scpi-raw\x04_tcp\x05local\x00\x00\x21\x80\x01"));
        assert!(has(&[0, 0, 0, 0, 0x13, 0xa1])); // SRV priority, weight, port 5025
        assert!(has(&[192, 168, 1, 9]));
        let (_, _) =
            SCPI.reply(&query(0, &[(&["_services", "_dns-sd", "_udp", "local"], PTR)]), PORT, &mut out).unwrap();
        assert_eq!(counts(&out), [0, 1, 0, 0]);
        let (_, _) =
            SCPI.reply(&query(0, &[(&["buscraft-1a2b3c", "_scpi-raw", "_tcp", "local"], SRV)]), PORT, &mut out).unwrap();
        assert_eq!(counts(&out), [0, 1, 0, 3]); // SRV, then TXT, A and NSEC
    }

    #[test]
    fn announce_and_short_buffer() {
        let mut out = [0u8; 512];
        let n = PLAIN.announce(&mut out).unwrap();
        assert_eq!(counts(&out), [0, 2, 0, 0]);
        assert_eq!(n, 12 + (20 + 10 + 4) + (20 + 10 + 23));
        SCPI.announce(&mut out).unwrap();
        assert_eq!(counts(&out), [0, 6, 0, 0]);
        let mut small = [0u8; 40];
        assert!(SCPI.announce(&mut small).is_none());
        assert!(PLAIN.reply(&query(0, &[(&["hello-e327da", "local"], A)]), PORT, &mut small).is_none());
        // truncated packets are no answer
        let q = query(0, &[(&["hello-e327da", "local"], A)]);
        for cut in 0..q.len() {
            assert!(PLAIN.reply(&q[..cut], PORT, &mut out).is_none(), "cut at {cut}");
        }
    }
}
