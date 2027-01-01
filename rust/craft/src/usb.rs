// SPDX-License-Identifier: Apache-2.0
//! The chip's own USB port as the link of the line protocol: one serial port (CDC-ACM), numbered by the board's id as
//! `++id` gives it.
use core::fmt::Write as _;
use core::future::Future;

use craftcore::{Craft, Device, Str};
use embassy_futures::join::join3;
use embassy_futures::select::{select, Either};
use embassy_time::{with_timeout, Duration};
use embassy_usb::class::cdc_acm::{CdcAcmClass, ControlChanged, Receiver, Sender, State};
use embassy_usb::driver::Driver;
use embassy_usb::Builder;

use crate::link::{lines, Chip, Event, Link, Once};

/// A computer that sets this speed on the port asks for the board's bootloader
const LOADER_BAUD: u32 = 1200;

struct Buffers {
    config: [u8; 128],
    bos: [u8; 16],
    control: [u8; 64],
    serial: Str<32>,
    state: State<'static>,
}

struct Port<D: Driver<'static>> {
    tx: Sender<'static, D>,
    rx: Receiver<'static, D>,
    control: ControlChanged<'static>,
}

impl<D: Driver<'static>> Link for Port<D> {
    async fn next(&mut self, buf: &mut [u8; 64]) -> Event {
        // nothing is read before a computer has the device in use
        let packet = async {
            self.rx.wait_connection().await;
            self.rx.read_packet(buf).await
        };
        let changed = match select(packet, self.control.control_changed()).await {
            Either::First(Ok(n)) => return Event::Bytes(n),
            Either::First(Err(_)) => return Event::Gone,
            Either::Second(()) => self.rx.line_coding().data_rate(),
        };
        if changed == LOADER_BAUD {
            Event::Loader
        } else {
            Event::Bytes(0)
        }
    }

    async fn write(&mut self, data: &[u8]) {
        // a computer that has stopped reading does not stop the device: what it did not take is dropped
        let _ = with_timeout(Duration::from_millis(500), async {
            for packet in data.chunks(64) {
                let _ = self.tx.write_packet(packet).await;
            }
            // a last packet that is full is followed by an empty one, or the computer waits for more
            if data.len() % 64 == 0 {
                let _ = self.tx.write_packet(&[]).await;
            }
        })
        .await;
    }
}

/// Runs the port, the lines that come from it and the program's own part.
pub(crate) async fn run<D: Driver<'static>, C: Chip, V: Device>(
    driver: D,
    (vid, pid): (u16, u16),
    product: &'static str,
    craft: &mut Craft<C, V>,
    app: impl Future,
) {
    static BUFFERS: Once<Buffers> = Once::new();
    // SAFETY: the program's one USB port is started once
    let Buffers { config, bos, control, serial, state } = unsafe {
        BUFFERS.set(Buffers { config: [0; 128], bos: [0; 16], control: [0; 64], serial: Str::new(), state: State::new() })
    };
    let _ = write!(serial, "{}", craft.serial());
    let mut about = embassy_usb::Config::new(vid, pid);
    about.manufacturer = Some("Hardcraft");
    about.product = Some(product);
    about.serial_number = Some(serial.as_str());
    about.max_power = 100;
    let mut builder = Builder::new(driver, about, config, bos, &mut [], control);
    let (tx, rx, control) = CdcAcmClass::new(&mut builder, state, 64).split_with_control();
    let mut port = Port { tx, rx, control };
    let mut usb = builder.build();
    join3(usb.run(), lines(&mut port, craft), app).await;
}
