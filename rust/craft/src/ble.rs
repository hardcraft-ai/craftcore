// SPDX-License-Identifier: Apache-2.0
//! The line protocol on Bluetooth LE, by the service that every Hardcraft device has, so that the console connects to a
//! program in C and to one in Rust alike: a line is written to Command, the replies are notified on Response, and Status
//! is the Wi-Fi line. It is off until `++ble on`, which is kept: a board that nobody has asked is not in the air.
//!
//! A computer or a phone connects without pairing, and its lines are taken as the network's are. What only USB may do
//! (`++ble`, `++wifi NAME PASSWORD`, `++fw`) asks for a pairing first, LE Secure Connections, and is then taken as over USB. No
//! bond is kept: a computer that has changed its address since would come back with a key that the board cannot match.
use core::cell::Cell;
use core::fmt::Write as _;
use core::mem::MaybeUninit;
use core::ptr::addr_of_mut;
use core::sync::atomic::{AtomicBool, Ordering};
use core::task::Poll;

use craftcore::{Reply, Str};
use embassy_futures::select::{select, select3, Either};
use embassy_sync::blocking_mutex::raw::CriticalSectionRawMutex;
use embassy_sync::blocking_mutex::Mutex;
use embassy_sync::pipe::Pipe;
use embassy_sync::signal::Signal;
use embassy_time::Timer;
use trouble_host::prelude::*;

type M = CriticalSectionRawMutex;

/// Bytes from the client to the line protocol, and its replies back
pub(crate) static IN: Pipe<M, 512> = Pipe::new();
pub(crate) static OUT: Pipe<M, 1024> = Pipe::new();
/// Set when a new client has connected: the line that the last one had begun is dropped
pub(crate) static NEW: AtomicBool = AtomicBool::new(false);
/// The link is encrypted: its lines are trusted as USB's are
static SECURE: AtomicBool = AtomicBool::new(false);
/// `++ble on`
static ON: AtomicBool = AtomicBool::new(false);
/// A line of the client's is being taken: a refusal for want of trust asks it to pair
static TAKING: AtomicBool = AtomicBool::new(false);
static ASK: Signal<M, ()> = Signal::new();
static STATE: Mutex<M, Cell<State>> = Mutex::new(Cell::new(State::Starting));

/// How Bluetooth is, for `++ble`
#[derive(Clone, Copy, PartialEq)]
pub(crate) enum State {
    Starting,
    NoRadio,
    Advertising,
    Connected,
    /// The pairing was asked for, and has not been accepted yet
    Asked,
    NotPaired,
    Encrypted,
}

pub(crate) fn set_state(s: State) {
    STATE.lock(|c| c.set(s));
}

pub(crate) fn on() -> bool {
    ON.load(Ordering::Relaxed)
}

pub(crate) fn switch(on: bool) {
    ON.store(on, Ordering::Relaxed);
}

/// The radio is Bluetooth's too, until its controller has stopped
static RUNNING: AtomicBool = AtomicBool::new(false);

/// Is the radio to be shared with Bluetooth?
pub(crate) fn active() -> bool {
    on() || RUNNING.load(Ordering::Relaxed)
}

pub(crate) fn running(now: bool) {
    RUNNING.store(now, Ordering::Relaxed);
}

/// Waits until Bluetooth is to be on, or off
pub(crate) async fn switched(to: bool) {
    core::future::poll_fn(|_| if on() == to { Poll::Ready(()) } else { Poll::Pending }).await
}

/// May the client's next line do what USB's may? To be called before the line is taken
pub(crate) fn take() -> bool {
    TAKING.store(true, Ordering::Relaxed);
    SECURE.load(Ordering::Relaxed)
}

pub(crate) fn taken() {
    TAKING.store(false, Ordering::Relaxed);
}

/// Refuses what only a trusted link may do, in the words of the link it came by. Over Bluetooth that starts the pairing
pub(crate) fn refuse(reply: &mut Reply<'_>, what: &str) {
    let _ = if TAKING.load(Ordering::Relaxed) {
        ASK.signal(());
        writeln!(reply, "error: changing {what} over Bluetooth needs an encrypted link: accept the pairing, then send it again")
    } else {
        writeln!(reply, "error: changing {what} is for USB or a paired Bluetooth link only")
    };
}

/// `++ble`'s answer, in one line
pub(crate) fn status(out: &mut impl core::fmt::Write, name: &str) -> core::fmt::Result {
    if !on() {
        return writeln!(out, "ble off");
    }
    let how = match STATE.lock(|c| c.get()) {
        State::Starting => "starting",
        State::NoRadio => "the radio did not start; ++rst tries again",
        State::Advertising => "advertising",
        State::Connected => "connected",
        State::Asked => "connected, pairing asked for",
        State::NotPaired => "connected, the pairing did not succeed",
        State::Encrypted => "connected, encrypted",
    };
    writeln!(out, "ble on: {how}, as {name}")
}

#[gatt_server]
pub(crate) struct Server {
    craft: CraftService,
}

#[gatt_service(uuid = "b72b0001-ce61-48a9-8a39-81a476335192")]
pub(crate) struct CraftService {
    #[characteristic(uuid = "b72b0002-ce61-48a9-8a39-81a476335192", write, write_without_response)]
    command: heapless::Vec<u8, 244>,
    #[characteristic(uuid = "b72b0003-ce61-48a9-8a39-81a476335192", notify)]
    response: heapless::Vec<u8, 244>,
    #[characteristic(uuid = "b72b0005-ce61-48a9-8a39-81a476335192", read)]
    status: heapless::Vec<u8, 160>,
}

const SERVICE: [u8; 16] = [0x92, 0x51, 0x33, 0x76, 0xa4, 0x81, 0x39, 0x8a, 0xa9, 0x48, 0x61, 0xce, 0x01, 0x00, 0x2b, 0xb7];

type Link<'a, 'b> = GattConnection<'a, 'b, DefaultPacketPool>;

/// What a client sees of the board. To be called once: the values are in statics
pub(crate) fn server(full: &str) -> Option<Server<'_>> {
    Server::new_with_config(GapConfig::Peripheral(PeripheralConfig { name: full, appearance: &appearance::UNKNOWN })).ok()
}

/// Bluetooth on the radio's controller, until `++ble off`. To be called again only after that. `id` is the chip's, of which the address is made; `name`
/// the board's on the network, `title` the program's own, and `full` its name with the end of the board's id.
pub(crate) async fn run<T>(radio: T, server: &Server<'_>, id: [u8; 6], name: &str, title: &str, full: &str)
where
    T: bt_hci_transport::Transport<Error: From<bt_hci_transport::ReadHciError<core::convert::Infallible>> + core::fmt::Debug>,
{
    static mut KEPT: MaybeUninit<HostResources<DefaultPacketPool, 1, 4>> = MaybeUninit::uninit();
    // SAFETY: the one call of this function at a time has it to itself
    let kept = unsafe { (*addr_of_mut!(KEPT)).write(HostResources::new()) };
    // a random static address, the same at every start
    let mut address = id;
    address[5] |= 0xc0;
    let radio: ExternalController<T, 10> = ExternalController::new(radio);
    let stack = trouble_host::new(radio, kept)
        .set_random_address(Address::random(address))
        .set_io_capabilities(IoCapabilities::NoInputNoOutput)
        .build();
    let (mut runner, mut peripheral) = (stack.runner(), stack.peripheral());
    // The short name and the service; the whole name in the answer to a scan
    let (mut ad, mut scan) = ([0u8; 31], [0u8; 31]);
    let ad_len = AdStructure::encode_slice(
        &[
            AdStructure::Flags(LE_GENERAL_DISCOVERABLE | BR_EDR_NOT_SUPPORTED),
            AdStructure::ShortenedLocalName(&title.as_bytes()[..title.len().min(8)]),
            AdStructure::CompleteServiceUuids128(&[SERVICE]),
        ],
        &mut ad,
    )
    .unwrap_or(0);
    let scan_len =
        AdStructure::encode_slice(&[AdStructure::CompleteLocalName(&full.as_bytes()[..full.len().min(29)])], &mut scan).unwrap_or(0);

    let serve = async {
        loop {
            let wait = async {
                let ad = Advertisement::ConnectableScannableUndirected { adv_data: &ad[..ad_len], scan_data: &scan[..scan_len] };
                let advertiser = peripheral.advertise(&Default::default(), ad).await.ok()?;
                set_state(State::Advertising);
                advertiser.accept().await.ok()?.with_attribute_server(server).ok()
            };
            let link = match select(wait, switched(false)).await {
                Either::First(Some(link)) => link,
                Either::First(None) => {
                    Timer::after_millis(500).await;
                    continue;
                }
                Either::Second(()) => return,
            };
            let _ = link.raw().set_bondable(false);
            SECURE.store(false, Ordering::Relaxed);
            set_state(State::Connected);
            OUT.clear();
            ASK.reset();
            NEW.store(true, Ordering::Relaxed);
            // `++ble off` over the link itself is answered before the link goes
            let off = async {
                switched(false).await;
                Timer::after_millis(300).await;
            };
            select3(events(server, &link, name), replies(server, &link), off).await;
            SECURE.store(false, Ordering::Relaxed);
            link.raw().disconnect();
            if !on() {
                // the other side is told, if it is still there
                let gone = async { while !matches!(link.next().await, GattConnectionEvent::Disconnected { .. }) {} };
                let _ = embassy_time::with_timeout(embassy_time::Duration::from_secs(1), gone).await;
                return;
            }
        }
    };
    let host = async {
        loop {
            let _ = runner.run().await;
            Timer::after_secs(1).await;
        }
    };
    select(host, serve).await;
}

/// What the client does, until it goes: lines written, Status read, pairings
async fn events(server: &Server<'_>, link: &Link<'_, '_>, name: &str) {
    loop {
        match link.next().await {
            GattConnectionEvent::Disconnected { .. } => return,
            GattConnectionEvent::PairingComplete { security_level, .. } => {
                let secure = security_level != SecurityLevel::NoEncryption;
                SECURE.store(secure, Ordering::Relaxed);
                set_state(if secure { State::Encrypted } else { State::NotPaired });
            }
            GattConnectionEvent::PairingFailed(_) => set_state(State::NotPaired),
            GattConnectionEvent::Gatt { event } => {
                let (mut line, mut len) = ([0u8; 245], 0);
                match &event {
                    GattEvent::Write(e) if e.handle() == server.craft.command.handle => {
                        e.with_data(|_, d| {
                            len = d.len().min(244);
                            line[..len].copy_from_slice(&d[..len]);
                        });
                        // Bluetooth terminals send no line end: every write ends a line
                        if len > 0 && !matches!(line[len - 1], b'\n' | b'\r') {
                            line[len] = b'\n';
                            len += 1;
                        }
                    }
                    GattEvent::Read(e) if e.handle() == server.craft.status.handle => {
                        let mut s = Str::<160>::new();
                        let _ = crate::wifi::wifi_status(&mut s, name);
                        let _ = server.set(&server.craft.status, &heapless::Vec::from_slice(s.as_bytes()).unwrap_or_default());
                    }
                    _ => {}
                }
                if let Ok(answer) = event.accept() {
                    answer.send().await;
                }
                IN.write_all(&line[..len]).await;
            }
            _ => {}
        }
    }
}

/// The replies, in notifications as long as the link's packets allow, and the pairing when one is asked for
async fn replies(server: &Server<'_>, link: &Link<'_, '_>) {
    let mut buf = [0u8; 512];
    loop {
        match select(OUT.read(&mut buf), ASK.wait()).await {
            Either::First(n) => {
                let most = (link.raw().att_mtu() as usize).saturating_sub(3).clamp(20, 244);
                for piece in buf[..n].chunks(most) {
                    if server.craft.response.notify(link, &heapless::Vec::from_slice(piece).unwrap_or_default(), false).await.is_err() {
                        return;
                    }
                }
            }
            Either::Second(()) if !SECURE.load(Ordering::Relaxed) => {
                set_state(if link.raw().request_security().is_ok() { State::Asked } else { State::NotPaired });
            }
            Either::Second(()) => {}
        }
    }
}
