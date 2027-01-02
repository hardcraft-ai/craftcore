// SPDX-License-Identifier: Apache-2.0
//! A board on a network, as a device of craftcore's: the line protocol on TCP port 5025 and on the console page the
//! board serves at http://NAME.local/, `++id` on UDP 5025, and the name on the network by mDNS. The program's own sockets
//! go on the same network: [`net`]. How the board gets there is wifi.rs's or eth.rs's.
//!
//! The tasks are those of rust/hello-pico-w, as plain futures.
use core::cell::Cell;
use core::fmt::Write as _;
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};

use craftcore::mdns::{self, Host as MdnsHost, To};
use craftcore::web::{self, Event, Frames, Request};
use craftcore::{Input, Str};
use embassy_futures::select::{select, select3, Either, Either3};
use embassy_net::tcp::{State, TcpSocket};
use embassy_net::udp::{PacketMetadata, UdpSocket};
use embassy_net::{IpAddress, IpEndpoint, Ipv4Address, Stack};
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::blocking_mutex::Mutex;
use embassy_sync::pipe::Pipe;
use embassy_sync::watch::Watch;
use embassy_time::{with_timeout, Duration, Timer};

/// The line protocol's TCP port, and the UDP port that answers "++id": the C firmware's
pub(crate) const PORT: u16 = 5025;
type M = CriticalSectionRawMutex;

/// Bytes from the TCP client to the line protocol, and its replies back
static TCP_IN: Pipe<M, 512> = Pipe::new();
static TCP_OUT: Pipe<M, 1024> = Pipe::new();
/// Set when a new client has connected: the line it had begun is dropped
static TCP_NEW: AtomicBool = AtomicBool::new(false);
static TCP_CLIENT: AtomicBool = AtomicBool::new(false);
/// The same for the web page's WebSocket; each new one takes a new number, and an older one sees it and goes
static WS_IN: Pipe<M, 512> = Pipe::new();
static WS_OUT: Pipe<M, 1024> = Pipe::new();
static WS_NEW: AtomicBool = AtomicBool::new(false);
static WS_GEN: AtomicU32 = AtomicU32::new(0);
/// The newest client's number, watched by the older one: it goes at once, before it can take the new one's replies
static WS_NEWEST: Watch<M, u32, WEB_TASKS> = Watch::new();

/// The console page, gzipped by build.rs from console/index.html
static PAGE: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/page.html.gz"));
const WEB_PORT: u16 = 80;

/// The network, once the board is on one: sockets of the program's own are made on it
/// (`embassy_net::tcp::TcpSocket::new(net, ..)`), and names looked up. Four at a time.
pub fn net() -> Option<Stack<'static>> {
    ip().and_then(|_| STACK.lock(|s| s.0.get()))
}

/// The board's address on the network, once it has one.
pub fn ip() -> Option<[u8; 4]> {
    ADDRESS.lock(|a| a.get())
}

static ADDRESS: Mutex<M, Cell<Option<[u8; 4]>>> = Mutex::new(Cell::new(None));

/// The address, or none, as whoever looks after the link has it
pub(crate) fn set_address(ip: Option<[u8; 4]>) {
    ADDRESS.lock(|a| a.set(ip));
}

/// Is somebody on the line protocol's TCP port?
pub(crate) fn client() -> bool {
    TCP_CLIENT.load(Ordering::Relaxed)
}

struct Shared(Cell<Option<Stack<'static>>>);
// SAFETY: the program runs on one core, and no interrupt handler uses the stack
unsafe impl Send for Shared {}
static STACK: Mutex<M, Shared> = Mutex::new(Shared(Cell::new(None)));

/// The links beside USB: the TCP client and the console page's WebSocket, neither of them trusted
pub struct Links {
    tcp: Input<512>,
    ws: Input<512>,
    #[cfg(feature = "ble")]
    ble: Input<512>,
}

#[derive(Clone, Copy)]
pub enum From {
    Tcp,
    Ws,
    #[cfg(feature = "ble")]
    Ble,
}

impl Links {
    pub const fn new() -> Self {
        Self {
            tcp: Input::new(false),
            ws: Input::new(false),
            #[cfg(feature = "ble")]
            ble: Input::new(false),
        }
    }

    /// The line being put together on a link; a new client begins a new one
    pub fn input(&mut self, from: From) -> &mut Input<512> {
        let (input, new) = match from {
            From::Tcp => (&mut self.tcp, &TCP_NEW),
            From::Ws => (&mut self.ws, &WS_NEW),
            #[cfg(feature = "ble")]
            From::Ble => (&mut self.ble, &crate::ble::NEW),
        };
        if new.load(Ordering::Relaxed) {
            new.store(false, Ordering::Relaxed);
            *input = Input::new(false);
        }
        #[cfg(feature = "ble")]
        input.set_trusted(matches!(from, From::Ble) && crate::ble::take());
        input
    }
}

/// Tells the console how joining the network went, once the line has been quiet for a second: not between a command and
/// its answer, nor in the middle of an update
pub struct Teller(u32);

impl Teller {
    pub const fn new() -> Self {
        Self(0)
    }
    /// Something came from the computer
    pub fn heard(&mut self) {
        self.0 = crate::ms();
    }
    pub fn tell(&self, out: &mut impl core::fmt::Write, name: &str) {
        if crate::ms().wrapping_sub(self.0) > 1000 {
            #[cfg(feature = "wifi")]
            crate::wifi::notice(out, name);
            #[cfg(feature = "eth")]
            crate::eth::notice(out, name);
        }
    }
}

/// Bytes from one of the links
pub async fn read(buf: &mut [u8; 128]) -> (From, usize) {
    let mut ws = [0u8; 128];
    let network = select(TCP_IN.read(buf), WS_IN.read(&mut ws));
    #[cfg(feature = "ble")]
    let (network, mut ble) = (network, [0u8; 128]);
    #[cfg(feature = "ble")]
    let network = async {
        match select(network, crate::ble::IN.read(&mut ble)).await {
            Either::First(n) => Ok(n),
            Either::Second(n) => Err(n),
        }
    };
    #[cfg(not(feature = "ble"))]
    let network = async { Ok::<_, usize>(network.await) };
    match network.await {
        Ok(Either::First(n)) => (From::Tcp, n),
        Ok(Either::Second(n)) => {
            buf[..n].copy_from_slice(&ws[..n]);
            (From::Ws, n)
        }
        #[cfg(feature = "ble")]
        Err(n) => {
            buf[..n].copy_from_slice(&ble[..n]);
            (From::Ble, n)
        }
        #[cfg(not(feature = "ble"))]
        Err(n) => (From::Tcp, n), // never
    }
}

/// The replies to a link; what its client does not take within half a second is dropped
pub async fn reply(to: From, data: &[u8]) {
    let pipe = match to {
        From::Tcp => &TCP_OUT,
        From::Ws => &WS_OUT,
        #[cfg(feature = "ble")]
        From::Ble => {
            crate::ble::taken();
            &crate::ble::OUT
        }
    };
    let _ = with_timeout(Duration::from_millis(500), pipe.write_all(data)).await;
}

/// DHCP, names, the line protocol's two, the console page's three, `++id`'s and mDNS, and four for the program
pub(crate) const SOCKETS: usize = 13;

/// DHCP asks again after 2 s, not 10: the first DISCOVER after a link comes up is lost now and then (one start in ten on
/// the Pico W tried), and the address then came 11 s after it
pub(crate) fn dhcp(name: &str) -> embassy_net::Config {
    let mut dhcp = embassy_net::DhcpConfig::default();
    dhcp.retry_config.discover_timeout /= 5;
    dhcp.hostname = name.try_into().ok(); // as a router lists the board
    dhcp.retry_config.initial_request_timeout /= 2;
    embassy_net::Config::dhcpv4(dhcp)
}

/// What the board does on a network, for ever
pub(crate) async fn run(stack: Stack<'static>, name: &str, id: &str) {
    use embassy_futures::join::{join3, join4};
    STACK.lock(|s| s.0.set(Some(stack)));
    join4(tcp_task(stack), finder_task(stack, id), mdns_task(stack, name), join3(web_task(stack), web_task(stack), web_task(stack)))
        .await;
}

/// Waits for a client on the socket that listens. `accept` puts it to listen; when that wait was given up for
/// something else, the socket listens still, and is watched until a client has come.
async fn incoming(socket: &mut TcpSocket<'_>) -> bool {
    if socket.state() == State::Closed {
        return socket.accept(PORT).await.is_ok();
    }
    while matches!(socket.state(), State::Listen | State::SynReceived) {
        Timer::after_millis(20).await;
    }
    socket.state() == State::Established
}

/// The line protocol's TCP port, one client at a time: a new client takes the place of the last, as in the C
/// firmware. Two sockets: one serves, the other listens. Bytes go through the pipes to the main loop and back.
async fn tcp_task(stack: Stack<'static>) -> ! {
    let (mut rx_a, mut tx_a, mut rx_b, mut tx_b) = ([0u8; 1024], [0u8; 1024], [0u8; 1024], [0u8; 1024]);
    let mut a = TcpSocket::new(stack, &mut rx_a, &mut tx_a);
    let mut b = TcpSocket::new(stack, &mut rx_b, &mut tx_b);
    let (mut buf, mut reply) = ([0u8; 128], [0u8; 128]);
    let mut swapped = false;
    loop {
        let (serving, listening) = if swapped { (&mut b, &mut a) } else { (&mut a, &mut b) };
        let client = TCP_CLIENT.load(Ordering::Relaxed);
        let new = if !client {
            incoming(listening).await
        } else {
            match select3(serving.read(&mut buf), TCP_OUT.read(&mut reply), incoming(listening)).await {
                Either3::First(Ok(0) | Err(_)) => {
                    serving.abort();
                    let _ = with_timeout(Duration::from_secs(1), serving.flush()).await;
                    TCP_CLIENT.store(false, Ordering::Relaxed);
                    false
                }
                Either3::First(Ok(n)) => {
                    // the main loop takes what fits; a client that sends faster than lines are handled waits
                    let mut rest = &buf[..n];
                    while !rest.is_empty() {
                        let k = TCP_IN.write(rest).await;
                        rest = &rest[k..];
                    }
                    false
                }
                Either3::Second(n) => {
                    let mut rest = &reply[..n];
                    while !rest.is_empty() {
                        match serving.write(rest).await {
                            Ok(k) if k > 0 => rest = &rest[k..],
                            _ => break,
                        }
                    }
                    let _ = serving.flush().await;
                    false
                }
                Either3::Third(ok) => {
                    serving.abort();
                    let _ = with_timeout(Duration::from_millis(200), serving.flush()).await;
                    ok
                }
            }
        };
        if new {
            // the listening socket has its client: it serves from now on, and the other one listens
            let (serving, _) = if swapped { (&mut a, &mut b) } else { (&mut b, &mut a) };
            // a client gone without a word (its Wi-Fi off) is noticed and let go
            serving.set_keep_alive(Some(Duration::from_secs(10)));
            serving.set_timeout(Some(Duration::from_secs(30)));
            serving.set_nagle_enabled(false);
            swapped = !swapped;
            TCP_OUT.clear();
            TCP_NEW.store(true, Ordering::Relaxed);
            TCP_CLIENT.store(true, Ordering::Relaxed);
        } else if !TCP_CLIENT.load(Ordering::Relaxed) && !client {
            // the listening socket failed: a moment, then listen again
            let (_, listening) = if swapped { (&mut b, &mut a) } else { (&mut a, &mut b) };
            listening.abort();
            Timer::after_secs(1).await;
        }
    }
}

/// Answers "++id" on UDP port 5025 with the `++id` line
async fn finder_task(stack: Stack<'static>, id: &str) -> ! {
    let (mut rx_meta, mut tx_meta) = ([PacketMetadata::EMPTY; 2], [PacketMetadata::EMPTY; 2]);
    let (mut rx, mut tx) = ([0u8; 128], [0u8; 128]);
    let mut socket = UdpSocket::new(stack, &mut rx_meta, &mut rx, &mut tx_meta, &mut tx);
    while socket.bind(PORT).is_err() {
        Timer::after_secs(1).await;
    }
    let mut q = [0u8; 16];
    loop {
        if let Ok((n, from)) = socket.recv_from(&mut q).await {
            if (4..=8).contains(&n) && q.starts_with(b"++id") {
                let _ = socket.send_to(id.as_bytes(), from.endpoint).await;
            }
        }
    }
}

/// Answers to `<name>.local` (mDNS), and tells the network the name and address whenever the address is new.
async fn mdns_task(stack: Stack<'static>, name: &str) -> ! {
    let (mut rx_meta, mut tx_meta) = ([PacketMetadata::EMPTY; 4], [PacketMetadata::EMPTY; 4]);
    let (mut rx, mut tx) = ([0u8; 1024], [0u8; 512]);
    let mut socket = UdpSocket::new(stack, &mut rx_meta, &mut rx, &mut tx_meta, &mut tx);
    while socket.bind(mdns::PORT).is_err() {
        Timer::after_secs(1).await;
    }
    let group = IpAddress::Ipv4(Ipv4Address::from(mdns::GROUP));
    let (mut q, mut out) = ([0u8; 512], [0u8; 512]);
    let (mut addr, mut announce) = (None, 0u8);
    loop {
        let now = stack.config_v4().map(|c| c.address.address().octets());
        if now != addr {
            addr = now;
            announce = if now.is_some() { 2 } else { 0 };
            if now.is_some() {
                let _ = stack.join_multicast_group(group);
            }
        }
        let Some(a) = addr else {
            Timer::after_secs(1).await;
            continue;
        };
        let host = MdnsHost { name, addr: a, service: None, port: PORT };
        if announce > 0 {
            announce -= 1;
            if let Some(n) = host.announce(&mut out) {
                let _ = socket.send_to(&out[..n], IpEndpoint::new(group, mdns::PORT)).await;
            }
        }
        if let Ok(Ok((n, meta))) = with_timeout(Duration::from_secs(1), socket.recv_from(&mut q)).await {
            if let Some((m, to)) = host.reply(&q[..n], meta.endpoint.port, &mut out) {
                let back = match to {
                    To::Group => IpEndpoint::new(group, mdns::PORT),
                    To::Sender => meta.endpoint,
                };
                let _ = socket.send_to(&out[..m], back).await;
            }
        }
    }
}

// ---- The web page ----

const WEB_TASKS: usize = 3;

async fn write_all(socket: &mut TcpSocket<'_>, mut data: &[u8]) -> bool {
    while !data.is_empty() {
        match socket.write(data).await {
            Ok(k) if k > 0 => data = &data[k..],
            _ => return false,
        }
    }
    true
}

/// http://NAME.local/ is the console page; /ws a WebSocket that is a line link like the TCP socket, one at a time,
/// the newest taking the place of the last, and not trusted. A few of these tasks listen on port 80 together, so that a
/// browser fetching the page while the WebSocket is open is served.
async fn web_task(stack: Stack<'static>) -> ! {
    let (mut rx, mut tx) = ([0u8; 1024], [0u8; 2048]);
    let mut head = [0u8; 768];
    loop {
        let mut socket = TcpSocket::new(stack, &mut rx, &mut tx);
        socket.set_timeout(Some(Duration::from_secs(10)));
        if socket.accept(WEB_PORT).await.is_err() {
            Timer::after_secs(1).await;
            continue;
        }
        let mut n = 0;
        let end = loop {
            match socket.read(&mut head[n..]).await {
                Ok(0) | Err(_) => break None,
                Ok(k) => {
                    n += k;
                    if let Some(e) = web::head_end(&head[..n]) {
                        break Some(e);
                    }
                    if n == head.len() {
                        break None;
                    }
                }
            }
        };
        if let Some(req) = end.and_then(|e| Request::parse(&head[..e])) {
            let mut reply = [0u8; 192];
            match (req.method, req.path, req.ws_key) {
                ("GET", "/ws", Some(key)) => {
                    let k = web::upgrade_head(key, &mut reply);
                    if write_all(&mut socket, &reply[..k]).await {
                        websocket(&mut socket).await;
                    }
                }
                ("GET", "/" | "/index.html", _) => {
                    let mut h = Str::<192>::new();
                    let _ = write!(
                        h,
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Encoding: gzip\r\n\
                         Cache-Control: no-cache\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        PAGE.len()
                    );
                    if write_all(&mut socket, h.as_bytes()).await {
                        write_all(&mut socket, PAGE).await;
                    }
                }
                ("GET", ..) => {
                    write_all(&mut socket, b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").await;
                }
                _ => {
                    write_all(&mut socket, b"HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                        .await;
                }
            }
        }
        socket.close();
        let _ = with_timeout(Duration::from_secs(2), socket.flush()).await;
        socket.abort();
        let _ = with_timeout(Duration::from_millis(200), socket.flush()).await;
    }
}

/// A WebSocket client, until it goes or a newer one comes.
async fn websocket(socket: &mut TcpSocket<'_>) {
    let gen = WS_GEN.load(Ordering::Relaxed).wrapping_add(1);
    WS_GEN.store(gen, Ordering::Relaxed);
    let Some(mut newest) = WS_NEWEST.receiver() else { return };
    WS_NEWEST.sender().send(gen);
    let _ = newest.try_changed();
    socket.set_nagle_enabled(false);
    socket.set_keep_alive(Some(Duration::from_secs(10)));
    socket.set_timeout(Some(Duration::from_secs(30)));
    WS_OUT.clear();
    WS_NEW.store(true, Ordering::Relaxed);
    let mut frames = Frames::new();
    let (mut buf, mut reply) = ([0u8; 256], [0u8; 512]);
    loop {
        match select3(socket.read(&mut buf), WS_OUT.read(&mut reply), newest.changed()).await {
            Either3::First(Ok(0) | Err(_)) => return,
            Either3::First(Ok(n)) => {
                // the frames' bytes are taken out first, and sent on after: the pipe is waited on
                let (mut data, mut len) = ([0u8; 256], 0);
                let (mut pong, mut pong_len, mut close) = ([0u8; 125], None, false);
                let ok = frames.feed(&buf[..n], |e| match e {
                    Event::Data(d) => {
                        data[len..len + d.len()].copy_from_slice(d);
                        len += d.len();
                    }
                    Event::Ping(d) => {
                        pong[..d.len()].copy_from_slice(d);
                        pong_len = Some(d.len());
                    }
                    Event::Close => close = true,
                });
                let mut rest = &data[..len];
                while !rest.is_empty() {
                    let k = WS_IN.write(rest).await;
                    rest = &rest[k..];
                }
                let mut h = [0u8; 4];
                if let Some(k) = pong_len {
                    let hn = web::frame_head(0xa, k, &mut h);
                    let _ = write_all(socket, &h[..hn]).await && write_all(socket, &pong[..k]).await;
                }
                if close || !ok {
                    let hn = web::frame_head(0x8, 0, &mut h);
                    write_all(socket, &h[..hn]).await;
                    return;
                }
            }
            Either3::Second(n) => {
                let mut h = [0u8; 4];
                let hn = web::frame_head(2, n, &mut h);
                if !(write_all(socket, &h[..hn]).await && write_all(socket, &reply[..n]).await) {
                    return;
                }
            }
            Either3::Third(g) => {
                if g != gen {
                    return;
                }
            }
        }
    }
}
