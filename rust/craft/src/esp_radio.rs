// SPDX-License-Identifier: Apache-2.0
//! An ESP32's Wi-Fi, on Espressif's esp-radio. Its library runs in threads of its own, beside the program, and takes some
//! memory: both are there only once the board has a network to join (`++wifi NAME PASSWORD`), and a program on no network
//! runs as it would without them.
use core::cell::Cell;
use core::mem::MaybeUninit;
use core::ptr::addr_of_mut;

use embassy_futures::join::join;
use embassy_net::StackResources;
use embassy_time::{with_timeout, Duration};
use esp_hal::peripherals::{BT, TIMG0, WIFI};
use esp_radio::ble::controller::BleConnector;
use esp_hal::timer::timg::TimerGroup;
use esp_radio::wifi::sta::StationConfig;
use esp_radio::wifi::{AuthenticationMethodConfig, Config, ConnectionError, ControllerConfig, DisconnectReason, Interface, PowerSaveMode, WifiController};

use crate::wifi::{set_link, Link, Radio};

/// What the radio takes of the chip
pub(crate) struct Parts {
    pub radio: WIFI<'static>,
    pub ble: BT<'static>,
    /// for its threads' turns
    pub timer: TIMG0<'static>,
}

impl Radio for WifiController<'static> {
    async fn join(&mut self, name: &str, password: &str) -> Result<(), Link> {
        let method = if password.is_empty() {
            AuthenticationMethodConfig::Open
        } else {
            // WPA2 or better
            AuthenticationMethodConfig::Wpa2Personal(password.try_into().map_err(|_| Link::WrongPassword)?)
        };
        let station = StationConfig::default().with_ssid(name.try_into().map_err(|_| Link::NotFound)?).with_authentication(method);
        // a password that no network could have, too short a one, is refused here
        self.set_config(&Config::Station(station)).map_err(|_| Link::WrongPassword)?;
        match self.connect_async().await {
            Ok(_) => Ok(()),
            Err(ConnectionError::Failed(why)) => Err(match why.reason {
                DisconnectReason::NoAccessPointFound
                | DisconnectReason::NoAccessPointFoundWithCompatibleSecurity
                | DisconnectReason::NoAccessPointFoundInAuthmodeThreshold
                | DisconnectReason::NoAccessPointFoundInRssiThreshold => Link::NotFound,
                DisconnectReason::FourWayHandshakeTimeout | DisconnectReason::HandshakeTimeout | DisconnectReason::AuthenticationFailed => {
                    Link::WrongPassword
                }
                other => Link::Failed(other as u8),
            }),
            Err(_) => Err(Link::Failed(0)),
        }
    }
    async fn leave(&mut self) {
        // it waits for the radio to say so, which one that had not joined may never do
        let _ = with_timeout(Duration::from_secs(2), self.disconnect_async()).await;
    }
    fn share(&mut self, with: bool) {
        // Espressif's library stops a program whose Wi-Fi never sleeps when Bluetooth wants its turn
        let _ = self.set_power_saving(if with { PowerSaveMode::Minimum } else { PowerSaveMode::None });
    }
}

/// Is there a network to join, or Bluetooth to be on?
async fn wanted() {
    embassy_futures::select::select(crate::wifi::wanted(), crate::ble::switched(true)).await;
}

/// Says over a restart that the radio was being started. One that stops the program there would do it at every start, and
/// the board would answer to nothing: the start after such a one leaves the radio off, and the next tries again
#[esp_hal::ram(unstable(rtc_fast, persistent))]
static mut STARTING: u32 = 0;
const STARTED_IT: u32 = 0x5741_4954;

/// Notes whether the radio is being started, and says what was there
fn starting(now: bool) -> bool {
    let p = &raw mut STARTING;
    // SAFETY: only from the program itself, which is one future at a time. What is there is a number, whatever it is
    unsafe {
        let before = p.read_volatile() == STARTED_IT;
        p.write_volatile(if now { STARTED_IT } else { 0 });
        before
    }
}

/// Starts the radio once there is a network to join or Bluetooth is to be on, and looks after both from then on.
///
/// To be called once: what the network keeps is in statics of its own. `name` is the board's on the network, `id` the
/// answer to who is there; `title` and `full` are its names in the air.
pub(crate) async fn run(p: Parts, name: &str, id: &str, title: &str, full: &str) {
    if starting(false) {
        crate::ble::set_state(crate::ble::State::NoRadio);
        loop {
            crate::wifi::wanted().await;
            set_link(Link::NoRadio);
        }
    }
    wanted().await;
    starting(true);
    // The memory that the chip's own start-up and the bootloader had, which nothing else here uses, and some more
    esp_alloc::heap_allocator!(#[esp_hal::ram(reclaimed)] size: 64 * 1024);
    esp_alloc::heap_allocator!(size: MORE);
    esp_rtos::start(TimerGroup::new(p.timer).timer0);
    starting(false);
    // The Wi-Fi is there: Bluetooth waits for it to take turns
    let there = Cell::new(false);
    join(network(p.radio, name, id, &there), bluetooth(p.ble, name, title, full, &there)).await;
}

async fn network(radio: WIFI<'static>, name: &str, id: &str, there: &Cell<bool>) {
    crate::wifi::wanted().await;
    let config = ControllerConfig::default()
        .with_rx_queue_size(8)
        .with_tx_queue_size(8)
        .with_static_rx_buf_num(6)
        .with_dynamic_rx_buf_num(16)
        .with_dynamic_tx_buf_num(16);
    starting(true);
    let radio = WifiController::new(radio, config);
    starting(false);
    let Ok(mut radio) = radio else {
        return set_link(Link::NoRadio);
    };
    there.set(true);
    // Powered from USB: the radio stays awake, for answers without delay, as long as it has the radio to itself
    let _ = radio.set_power_saving(PowerSaveMode::None);

    static mut NET: MaybeUninit<StackResources<{ crate::net::SOCKETS }>> = MaybeUninit::uninit();
    // SAFETY: the one call of this function has it to itself
    let resources = unsafe { (*addr_of_mut!(NET)).write(StackResources::new()) };
    let mut seed = [0u8; 8];
    crate::chip::random(&mut seed);
    let (stack, mut runner) = embassy_net::new(Interface::station(), crate::net::dhcp(name), resources, u64::from_le_bytes(seed));
    join(runner.run(), crate::wifi::run(radio, stack, name, id, || false)).await;
}

async fn bluetooth(mut ble: BT<'static>, name: &str, title: &str, full: &str, there: &Cell<bool>) {
    let mut id = [0u8; 6];
    id.copy_from_slice(esp_hal::efuse::base_mac_address().as_bytes());
    let Some(server) = crate::ble::server(full) else { return };
    loop {
        crate::ble::switched(true).await;
        crate::ble::set_state(crate::ble::State::Starting);
        crate::wifi::shared(|| there.get()).await;
        // one client at a time; the advertising takes a place of its own of these
        let config = esp_radio::ble::Config::default().with_max_connections(3);
        crate::ble::running(true);
        starting(true);
        let radio = BleConnector::new(ble.reborrow(), config);
        starting(false);
        let Ok(radio) = radio else {
            return crate::ble::set_state(crate::ble::State::NoRadio);
        };
        // off again, its controller stops and gives its memory back, and the Wi-Fi has the radio to itself
        crate::ble::run(radio, &server, id, name, title, full).await;
        crate::ble::running(false);
    }
}

/// The heap beside the reclaimed memory, in bytes
const MORE: usize = 24 * 1024;
