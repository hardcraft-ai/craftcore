// SPDX-License-Identifier: Apache-2.0
//! The Ethernet of a NUCLEO-H563ZI: embassy-stm32's driver, with a PHY of craft's own beside it, which goes by the speed that
//! was agreed on and does without a PHY that does not answer. An address comes by DHCP; what the board does on the network is
//! net.rs's.
use core::fmt::Write;
use core::mem::MaybeUninit;
use core::ptr::addr_of_mut;
use core::sync::atomic::{AtomicU32, AtomicU8, Ordering::Relaxed};
use core::task::Context;

use embassy_futures::join::join3;
use embassy_net::StackResources;
use embassy_stm32::eth::{self, Ethernet, PacketQueue, Phy, Sma, StationManagement};
use embassy_stm32::peripherals::{ETH, ETH_SMA, PA1, PA2, PA7, PB15, PC1, PC4, PC5, PG11, PG13, RNG};
use embassy_stm32::{bind_interrupts, pac, rng, Peri};
use embassy_time::{Duration, Instant, Timer};

use crate::net::PORT;

bind_interrupts!(struct Irqs {
    ETH => eth::InterruptHandler;
    RNG => rng::InterruptHandler<RNG>;
});

/// What the Ethernet takes of the chip: the pins of the PHY's RMII, as the board wires them
pub struct Parts {
    pub eth: Peri<'static, ETH>,
    pub station: Peri<'static, ETH_SMA>,
    pub random: Peri<'static, RNG>,
    pub clock: Peri<'static, PA1>,
    pub mdio: Peri<'static, PA2>,
    pub mdc: Peri<'static, PC1>,
    pub carrier: Peri<'static, PA7>,
    pub received: (Peri<'static, PC4>, Peri<'static, PC5>),
    pub sent: (Peri<'static, PG13>, Peri<'static, PB15>),
    pub sending: Peri<'static, PG11>,
}

/// How the link is, for `++net`: bits of it
static LINK: AtomicU8 = AtomicU8::new(0);
const PHY: u8 = 1;
const UP: u8 = 2;
const FAST: u8 = 4;
const FULL: u8 = 8;

/// The PHY, by the registers that every one has (IEEE 802.3's 0 to 5)
struct AnyPhy<'d> {
    line: Sma<'d, ETH_SMA>,
    at: Option<u8>,
    look: Instant,
}

impl Phy for AnyPhy<'_> {
    fn phy_reset(&mut self) {
        self.at = (0..32).find(|at| !matches!(self.line.smi_read(*at, 2), 0 | 0xffff));
        let Some(at) = self.at else { return };
        LINK.store(PHY, Relaxed);
        self.line.smi_write(at, 0, 0x8000);
        let from = Instant::now();
        while self.line.smi_read(at, 0) & 0x8000 != 0 && from.elapsed() < Duration::from_millis(500) {}
    }

    fn phy_init(&mut self) {
        if let Some(at) = self.at {
            self.line.smi_write(at, 4, 0x01e1); // 10 and 100 Mbit/s, half and full duplex
            self.line.smi_write(at, 0, 0x1200); // agree on one of them
        }
    }

    fn poll_link(&mut self, _: &mut Context) -> bool {
        // looked at five times a second. No waker: the timer in run() wakes the core, and everything is looked at then
        let Some(at) = self.at.filter(|_| Instant::now() >= self.look) else { return LINK.load(Relaxed) & UP != 0 };
        self.look = Instant::now() + Duration::from_millis(200);
        let state = self.line.smi_read(at, 1); // a link that was lost meanwhile reads as down once
        let up = state != 0xffff && state & 0x24 == 0x24; // the link, and the speed agreed on
        if up && LINK.load(Relaxed) & UP == 0 {
            let both = self.line.smi_read(at, 4) & self.line.smi_read(at, 5);
            let fast = both & 0x180 != 0;
            let full = both & if fast { 0x100 } else { 0x40 } != 0;
            pac::ETH.ethernet_mac().maccr().modify(|w| {
                w.set_fes(fast);
                w.set_dm(full);
            });
            LINK.store(PHY | UP | if fast { FAST } else { 0 } | if full { FULL } else { 0 }, Relaxed);
        } else if !up {
            LINK.store(PHY, Relaxed);
        }
        up
    }
}

/// An address of its own, from the chip's serial number, the same as the C craftcore gives the board: marked as made locally,
/// not a maker's
fn mac_address(uid: &[u8; 12]) -> [u8; 6] {
    let (mut h, mut g) = (2166136261u32, 5381u32);
    for b in uid {
        h = (h ^ *b as u32).wrapping_mul(16777619);
        g = g.wrapping_mul(33).wrapping_add(*b as u32);
    }
    let [a, b, c, d] = h.to_be_bytes();
    [2, g as u8, a, b, c, d]
}

/// The Ethernet and the network on it, for ever. To be called once: `name` is the board's on the network, `id` the answer to
/// who is there.
pub async fn run(p: Parts, uid: [u8; 12], name: &str, id: &str) {
    static mut PACKETS: MaybeUninit<PacketQueue<4, 8>> = MaybeUninit::uninit();
    static mut NET: MaybeUninit<StackResources<{ crate::net::SOCKETS }>> = MaybeUninit::uninit();
    // SAFETY: the one call of this function has them to itself; the first is some 18 kB, and made in its place
    let (packets, resources) = unsafe {
        let packets = &mut *addr_of_mut!(PACKETS);
        PacketQueue::init(packets);
        (packets.assume_init_mut(), (*addr_of_mut!(NET)).write(StackResources::new()))
    };
    let phy = AnyPhy { line: Sma::new(p.station, p.mdio, p.mdc), at: None, look: Instant::MIN };
    let mac = mac_address(&uid);
    #[rustfmt::skip]
    let device = Ethernet::new_with_phy(packets, p.eth, Irqs, p.clock, p.carrier, p.received.0, p.received.1, p.sent.0, p.sent.1, p.sending, mac, phy);
    let seed = rng::Rng::new(p.random, Irqs).next_u64();
    let (stack, mut runner) = embassy_net::new(device, crate::net::dhcp(name), resources, seed);
    let address = async {
        loop {
            Timer::after_millis(100).await;
            let on = LINK.load(Relaxed) & UP != 0;
            crate::net::set_address(stack.config_v4().filter(|_| on).map(|c| c.address.address().octets()));
        }
    };
    join3(runner.run(), address, crate::net::run(stack, name, id)).await;
}

/// The address, when there is a new one, and that it is gone, to be told once without anyone asking. Writes the line, and
/// says whether there was one
pub(crate) fn notice(out: &mut impl Write, name: &str) -> bool {
    static TOLD: AtomicU32 = AtomicU32::new(0);
    let now = crate::net::ip().map_or(0, u32::from_be_bytes);
    let tell = TOLD.swap(now, Relaxed) != now;
    if tell {
        status(out, name);
    }
    tell
}

/// `++net`: the address, the port, the name and the speed agreed on, or what is missing
pub(crate) fn status(reply: &mut impl Write, name: &str) {
    let link = LINK.load(Relaxed);
    let speed = if link & FAST != 0 { 100 } else { 10 };
    let _ = match (link & PHY != 0, link & UP != 0, crate::net::ip()) {
        (false, ..) => writeln!(reply, "net: no PHY answers"),
        (_, false, _) => writeln!(reply, "net: no cable"),
        (.., None) => writeln!(reply, "net: no address yet, {speed} Mbit/s"),
        (.., Some([a, b, c, d])) => writeln!(
            reply,
            "net: up, {a}.{b}.{c}.{d} port {PORT} ({name}.local), console http://{name}.local/, {speed} Mbit/s {} duplex{}",
            if link & FULL != 0 { "full" } else { "half" },
            if crate::net::client() { ", client connected" } else { "" }
        ),
    };
}
