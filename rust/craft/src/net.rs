// SPDX-License-Identifier: Apache-2.0
//! The Pico W on a Wi-Fi network, as a device of craftcore's: `++wifi NAME PASSWORD` once, kept sealed; then the line
//! protocol on TCP port 5025 and on the console page the board serves at http://NAME.local/, `++id` on UDP 5025, and
//! the name on the network by mDNS. The program's own sockets go on the same network: [`net`].
//!
//! The tasks are those of rust/hello-pico-w, as plain futures.
use core::cell::Cell;
use core::fmt::Write as _;
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};

use craftcore::mdns::{self, Host as MdnsHost, To};
use craftcore::web::{self, Event, Frames, Request};
use craftcore::{Input, Reply, Str};
use craftcore_store::{Fault, Random, Seal, Store};
use cyw43::JoinOptions;
use embassy_futures::select::{select, select3, Either, Either3};
use embassy_net::tcp::{State, TcpSocket};
use embassy_net::udp::{PacketMetadata, UdpSocket};
use embassy_net::{IpAddress, IpEndpoint, Ipv4Address, Stack};
use embassy_rp::clocks::RoscRng;
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::blocking_mutex::Mutex;
use embassy_sync::pipe::Pipe;
use embassy_sync::signal::Signal;
use embassy_sync::watch::Watch;
use embassy_time::{with_timeout, Duration, Instant, Timer};
use embedded_storage::nor_flash::NorFlash;

/// The line protocol's TCP port, and the UDP port that answers "++id": the C firmware's
const PORT: u16 = 5025;
type M = CriticalSectionRawMutex;

/// A network to join; an empty name leaves the one joined
#[derive(Clone, Copy)]
struct Network {
    ssid: Str<32>,
    pass: Str<64>,
}

/// How the link is, as `++wifi` says it
#[derive(Clone, Copy, PartialEq)]
enum Link {
    Off,
    Joining,
    NotFound,
    WrongPassword,
    /// The join failed with the radio's status code, or (`LINK_LOST`) the link went down after it
    Failed(u8),
    NoAddress,
    Up([u8; 4]),
}

static NETWORK: Signal<M, Network> = Signal::new();
static LINK: Mutex<M, Cell<Link>> = Mutex::new(Cell::new(Link::Off));
/// `Link::Failed`'s code for a link that went down after joining
const LINK_LOST: u8 = 0xff;
/// `Link::Failed`'s code for a join that never ended
const JOIN_TIMEOUT: u8 = 0xfe;
/// Joins tried since the network was last up, said by `++wifi` while it is not
static TRIES: AtomicU32 = AtomicU32::new(0);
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

/// The network's name, for `++wifi`
static SSID: Mutex<M, Cell<Str<32>>> = Mutex::new(Cell::new(Str::new()));

/// The console page, gzipped by build.rs from console/index.html
static PAGE: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/page.html.gz"));
const WEB_PORT: u16 = 80;

fn link() -> Link {
    LINK.lock(|l| l.get())
}

fn set_link(v: Link) {
    LINK.lock(|l| l.set(v));
}

/// The network, once the board is on one: sockets of the program's own are made on it
/// (`embassy_net::tcp::TcpSocket::new(net, ..)`), and names looked up. Four at a time.
pub fn net() -> Option<Stack<'static>> {
    match link() {
        Link::Up(_) => STACK.lock(|s| s.0.get()),
        _ => None,
    }
}

/// The board's address on the network, once it has one.
pub fn ip() -> Option<[u8; 4]> {
    match link() {
        Link::Up(ip) => Some(ip),
        _ => None,
    }
}

struct Shared(Cell<Option<Stack<'static>>>);
// SAFETY: the RP2040's second core is not started, and no interrupt handler uses the stack
unsafe impl Send for Shared {}
static STACK: Mutex<M, Shared> = Mutex::new(Shared(Cell::new(None)));

/// `++wifi`'s settings, in the settings' part of the flash
pub struct Settings<F: NorFlash> {
    /// None: that part could not be used
    store: Option<Store<F, 192>>,
    /// Seals the network's name and password: the key is made from this board's id
    seal: Seal<ChipRandom>,
}

impl<F: NorFlash> Settings<F> {
    pub fn new(flash: F, uid: &[u8]) -> Self {
        Self { store: Store::new(flash).ok(), seal: Seal::new(uid, "craft wifi", ChipRandom) }
    }

    /// Joins the network that was kept, if one was
    pub async fn start(&mut self) {
        let Some(store) = self.store.as_mut() else { return };
        if let Ok(Some(kept)) = store.get_sealed(&self.seal, "wifi").await {
            if let Some(n) = network_from(kept) {
                join(n);
            }
        }
    }

    /// Keeps the network. A board that ran another program before has something else in the settings' place (the C
    /// craftcore's program is there): what is no store is erased, and the settings begin from nothing
    async fn keep(&mut self, n: &Network) -> Result<(), Fault> {
        match self.write(n).await {
            Err(Fault::Flash) => {
                self.store.as_mut().ok_or(Fault::Area)?.erase().await?;
                self.write(n).await
            }
            done => done,
        }
    }

    async fn write(&mut self, n: &Network) -> Result<(), Fault> {
        let store = self.store.as_mut().ok_or(Fault::Area)?;
        if n.ssid.is_empty() {
            return store.remove("wifi").await;
        }
        let (ssid, pass) = (n.ssid.as_bytes(), n.pass.as_bytes());
        let mut kept = [0u8; 97];
        kept[..ssid.len()].copy_from_slice(ssid);
        kept[ssid.len() + 1..][..pass.len()].copy_from_slice(pass);
        let done = store.set_sealed(&mut self.seal, "wifi", &kept[..ssid.len() + 1 + pass.len()]).await;
        kept.fill(0);
        done
    }

    /// `++wifi [NAME PASSWORD | off]`
    pub async fn command(&mut self, a: Option<&str>, host: &str, reply: &mut Reply<'_>) {
        if let Some(a) = a {
            if !reply.trusted() {
                reply.text("error: Wi-Fi settings can only be changed over USB\n");
                return;
            }
            let n = if a == "off" { Network { ssid: Str::new(), pass: Str::new() } } else { parse_wifi(a) };
            if let Err(why) = self.keep(&n).await {
                let _ = writeln!(reply, "error: could not store the network settings ({why:?})");
                return;
            }
            join(n);
        }
        let _ = wifi_status(reply, host);
        let _ = writeln!(reply);
    }
}

fn join(n: Network) {
    TRIES.store(0, Ordering::Relaxed);
    SSID.lock(|s| s.set(n.ssid));
    set_link(if n.ssid.is_empty() { Link::Off } else { Link::Joining });
    NETWORK.signal(n);
}

/// The links beside USB: the TCP client and the console page's WebSocket, neither of them trusted
pub struct Links {
    tcp: Input<512>,
    ws: Input<512>,
}

#[derive(Clone, Copy)]
pub enum From {
    Tcp,
    Ws,
}

impl Links {
    pub const fn new() -> Self {
        Self { tcp: Input::new(false), ws: Input::new(false) }
    }

    /// The line being put together on a link; a new client begins a new one
    pub fn input(&mut self, from: From) -> &mut Input<512> {
        let (input, new) = match from {
            From::Tcp => (&mut self.tcp, &TCP_NEW),
            From::Ws => (&mut self.ws, &WS_NEW),
        };
        if new.load(Ordering::Relaxed) {
            new.store(false, Ordering::Relaxed);
            *input = Input::new(false);
        }
        input
    }
}

/// Bytes from one of the links
pub async fn read(buf: &mut [u8; 128]) -> (From, usize) {
    let mut ws = [0u8; 128];
    match select(TCP_IN.read(buf), WS_IN.read(&mut ws)).await {
        Either::First(n) => (From::Tcp, n),
        Either::Second(n) => {
            buf[..n].copy_from_slice(&ws[..n]);
            (From::Ws, n)
        }
    }
}

/// The replies to a link; what its client does not take within half a second is dropped
pub async fn reply(to: From, data: &[u8]) {
    let pipe = match to {
        From::Tcp => &TCP_OUT,
        From::Ws => &WS_OUT,
    };
    let _ = with_timeout(Duration::from_millis(500), pipe.write_all(data)).await;
}

/// Everything on the network, for ever; `led` is what the radio's LED is to show
pub async fn run(control: cyw43::Control<'_>, stack: Stack<'static>, name: &str, id: &str, led: impl Fn() -> bool) {
    use embassy_futures::join::{join3, join4};
    STACK.lock(|s| s.0.set(Some(stack)));
    join3(
        join3(wifi_task(control, stack, led), tcp_task(stack), finder_task(stack, id)),
        mdns_task(stack, name),
        join4(web_task(stack), web_task(stack), web_task(stack), async {}),
    )
    .await;
}

/// The ring oscillator's random bits, for the nonce of a sealed value
struct ChipRandom;

impl Random for ChipRandom {
    async fn fill(&mut self, bytes: &mut [u8]) -> bool {
        RoscRng.fill_bytes(bytes);
        true
    }
}

/// `NAME PASSWORD`, or `"A NAME" PASSWORD` for a name with spaces in it; a network without a password has none
fn parse_wifi(a: &str) -> Network {
    let (ssid, rest) = match a.strip_prefix('"') {
        Some(q) => q.split_once('"').unwrap_or((q, "")),
        None => a.split_once(' ').unwrap_or((a, "")),
    };
    let mut n = Network { ssid: Str::new(), pass: Str::new() };
    let _ = n.ssid.write_str(ssid);
    let _ = n.pass.write_str(rest.trim_start_matches(' '));
    n
}

/// What is kept: the name, a zero byte, the password
fn network_from(kept: &[u8]) -> Option<Network> {
    let at = kept.iter().position(|&b| b == 0)?;
    let (ssid, pass) = (core::str::from_utf8(&kept[..at]).ok()?, core::str::from_utf8(&kept[at + 1..]).ok()?);
    let mut n = Network { ssid: Str::new(), pass: Str::new() };
    let _ = n.ssid.write_str(ssid);
    let _ = n.pass.write_str(pass);
    Some(n)
}

/// How the Wi-Fi link is, in one line without its end: `++wifi`'s answer
fn wifi_status(out: &mut impl core::fmt::Write, name: &str) -> core::fmt::Result {
    let ssid = SSID.lock(|s| s.get());
    match link() {
        Link::Off => write!(out, "wifi off"),
        Link::Up(ip) => write!(
            out,
            "wifi {}: up, {}.{}.{}.{} port {PORT} ({name}.local), console http://{name}.local/{}",
            ssid.as_str(),
            ip[0],
            ip[1],
            ip[2],
            ip[3],
            if TCP_CLIENT.load(Ordering::Relaxed) { ", client connected" } else { "" }
        ),
        l => {
            write!(out, "wifi {}: ", ssid.as_str())?;
            match l {
                Link::Joining => write!(out, "joining"),
                Link::NotFound => write!(out, "network not found"),
                Link::WrongPassword => write!(out, "wrong password"),
                Link::NoAddress => write!(out, "no address yet"),
                Link::Failed(LINK_LOST) => write!(out, "failed, the link went down after joining"),
                Link::Failed(JOIN_TIMEOUT) => write!(out, "failed, the join did not end in 15 s"),
                Link::Failed(status) => write!(out, "failed, the radio's join status {status}"),
                Link::Off | Link::Up(_) => Ok(()),
            }?;
            match TRIES.load(Ordering::Relaxed) {
                n @ 2.. => write!(out, " (try {n})"),
                _ => Ok(()),
            }
        }
    }
}

/// Joins the network it is given and keeps the link: a lost link, or a network not found, is tried again every ten
/// seconds. Sets the LED, which is the radio chip's.
async fn wifi_task(mut control: cyw43::Control<'_>, stack: Stack<'static>, led: impl Fn() -> bool) -> ! {
    let mut want: Option<Network> = None;
    let mut shown = false;
    let (mut joined, mut again, mut retry_at) = (false, false, Instant::now());
    // The once-a-second look at the link has a deadline of its own: a timer made afresh at every turn of the loop
    // never ran out while the LED blinked faster than that, and the link was then neither watched nor tried again
    let mut tick = Instant::now();
    // when the last join ended: the network stack sees the link up a moment after it, not at once
    let mut joined_at = Instant::now();
    loop {
        if again {
            again = false;
            if joined {
                control.leave().await;
                joined = false;
            }
            match want {
                Some(n) if !n.ssid.is_empty() => {
                    set_link(Link::Joining);
                    TRIES.store(TRIES.load(Ordering::Relaxed) + 1, Ordering::Relaxed);
                    let options =
                        if n.pass.is_empty() { JoinOptions::new_open() } else { JoinOptions::new(n.pass.as_bytes()) };
                    // A join waits for the radio's events: once in sixty starts on the board tried the last never
                    // came, and the join waited for ever
                    let result = with_timeout(Duration::from_secs(15), control.join(n.ssid.as_str(), options)).await;
                    (tick, joined_at) = (Instant::now(), Instant::now());
                    let result = match result {
                        Ok(r) => r,
                        Err(_) => {
                            // the radio may hold half a join: it is left before the next
                            joined = true;
                            Err(cyw43::JoinError::JoinFailure(JOIN_TIMEOUT))
                        }
                    };
                    match result {
                        Ok(()) => {
                            joined = true;
                            // the radio passes multicast frames up only for addresses it is told: mDNS's group
                            let _ = control.add_multicast_address([0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb]).await;
                            set_link(Link::NoAddress);
                        }
                        Err(e) => {
                            let wrong = matches!(e, cyw43::JoinError::AuthenticationFailure);
                            set_link(match e {
                                cyw43::JoinError::NetworkNotFound => Link::NotFound,
                                cyw43::JoinError::AuthenticationFailure => Link::WrongPassword,
                                cyw43::JoinError::JoinFailure(status) => Link::Failed(status),
                            });
                            retry_at = Instant::now() + if wrong { Duration::from_secs(10) } else { retry_after() };
                        }
                    }
                }
                _ => set_link(Link::Off),
            }
        }
        match select3(changed(&led, shown), NETWORK.wait(), Timer::at(tick + Duration::from_secs(1))).await {
            Either3::First(on) => {
                shown = on;
                control.gpio_set(0, on).await;
            }
            Either3::Second(n) => {
                want = Some(n);
                again = true;
            }
            Either3::Third(()) => {
                tick = Instant::now();
                match link() {
                    Link::NoAddress if !stack.is_link_up() && tick < joined_at + Duration::from_secs(5) => {}
                    Link::NoAddress | Link::Up(_) if !stack.is_link_up() => {
                        retry_at = Instant::now() + retry_after();
                        set_link(Link::Failed(LINK_LOST));
                    }
                    Link::NoAddress | Link::Up(_) => {
                        set_link(match stack.config_v4() {
                            Some(c) => {
                                TRIES.store(0, Ordering::Relaxed);
                                Link::Up(c.address.address().octets())
                            }
                            None => Link::NoAddress,
                        });
                    }
                    Link::NotFound | Link::WrongPassword | Link::Failed(_) => again = Instant::now() >= retry_at,
                    Link::Off | Link::Joining => {}
                }
            }
        }
    }
}

/// Waits until the LED is to be other than it is. No waker is kept: led() wakes the core, and the program's futures are
/// then all looked at
async fn changed(led: &impl Fn() -> bool, shown: bool) -> bool {
    core::future::poll_fn(|_| if led() != shown { core::task::Poll::Ready(!shown) } else { core::task::Poll::Pending }).await
}

/// How long to wait before joining again. The first join after a start fails now and then (the radio's status 1,
/// one start in five on the board tried) and the next goes through, so the first tries come soon, then every 10 s
fn retry_after() -> Duration {
    Duration::from_secs(match TRIES.load(Ordering::Relaxed) {
        0 | 1 => 1,
        2 => 2,
        3 => 5,
        _ => 10,
    })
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
