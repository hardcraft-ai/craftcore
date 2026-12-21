// SPDX-License-Identifier: Apache-2.0
//! The bus to the Pico W's radio (CYW43439): a half-duplex SPI on one data line, made by a PIO state machine.
//!
//! A transfer sends a command (and for a write its data), lets go of the data line and reads back: the words asked
//! for, then a status word. Between transfers the radio pulls the data line high when it has something, which the
//! state machine waits for and turns into an interrupt.
//!
//! The reads are why this is here rather than the cyw43-pio crate's 0.10: there the DMA that empties the state
//! machine's RX FIFO is started only after the command has gone out. The FIFO holds four words; when the fifth
//! arrives before the DMA runs, the state machine stops on a full FIFO with the clock high, and that word's last bit
//! is read wrong. Over Bluetooth this changed the second byte of a written line ("++id" arrived as "+*id") in about
//! every second line on the board tried; the same board on the C SDK's driver had none. Here the DMA runs before
//! the command is sent.
use cyw43::SpiBusCyw43;
use embassy_rp::dma::Channel;
use embassy_rp::gpio::{Drive, Level, Output, Pull, SlewRate};
use embassy_rp::pio::program::pio_asm;
use embassy_rp::pio::{Common, Config, Direction, Instance, Irq, PioPin, ShiftDirection, StateMachine};
use embassy_rp::Peri;

pub struct RadioSpi<'d, PIO: Instance, const SM: usize> {
    cs: Output<'d>,
    sm: StateMachine<'d, PIO, SM>,
    irq: Irq<'d, PIO, 0>,
    dma: Channel<'d>,
    start: u8,
}

impl<'d, PIO: Instance, const SM: usize> RadioSpi<'d, PIO, SM> {
    /// `divider` divides the system clock for the state machine; the bus clock is half of that. 2 on an RP2040 at
    /// 125 MHz: a 31 MHz bus, under the radio's 50 MHz.
    #[allow(clippy::too_many_arguments)]
    pub fn new(
        common: &mut Common<'d, PIO>,
        mut sm: StateMachine<'d, PIO, SM>,
        divider: u8,
        irq: Irq<'d, PIO, 0>,
        cs: Output<'d>,
        dio: Peri<'d, impl PioPin>,
        clk: Peri<'d, impl PioPin>,
        dma: Channel<'d>,
    ) -> Self {
        // x + 1 bits out, the line turned round, y + 1 bits in, then wait for the radio's event. The radio takes a
        // bit on the rising clock and puts out the next on the falling one, so a bit in is sampled as the clock
        // rises.
        let program = pio_asm!(
            ".side_set 1"
            ".wrap_target"
            "send:"
            "    out pins, 1     side 0"
            "    jmp x-- send    side 1"
            "    set pindirs, 0  side 0"
            "    nop             side 0"
            "take:"
            "    in pins, 1      side 1"
            "    jmp y-- take    side 0"
            "    wait 1 pin 0    side 0"
            "    irq 0           side 0"
            ".wrap"
        );
        let loaded = common.load_program(&program.program);

        let mut data = common.make_pio_pin(dio);
        data.set_pull(Pull::None);
        data.set_schmitt(true);
        data.set_input_sync_bypass(true);
        data.set_drive_strength(Drive::_12mA);
        data.set_slew_rate(SlewRate::Fast);
        let mut clock = common.make_pio_pin(clk);
        clock.set_drive_strength(Drive::_12mA);
        clock.set_slew_rate(SlewRate::Fast);

        let mut cfg = Config::default();
        cfg.use_program(&loaded, &[&clock]);
        cfg.set_out_pins(&[&data]);
        cfg.set_in_pins(&[&data]);
        cfg.set_set_pins(&[&data]);
        // 32-bit words, most significant bit first, taken from and given to the FIFOs without asking
        cfg.shift_out.direction = ShiftDirection::Left;
        cfg.shift_out.auto_fill = true;
        cfg.shift_in.direction = ShiftDirection::Left;
        cfg.shift_in.auto_fill = true;
        cfg.clock_divider = divider.into();
        sm.set_config(&cfg);
        sm.set_pin_dirs(Direction::Out, &[&clock, &data]);
        sm.set_pins(Level::Low, &[&clock, &data]);

        Self { cs, sm, irq, dma, start: loaded.wrap.target }
    }

    /// The state machine from the start, to send `out` bits and take `take` back
    fn begin(&mut self, out: usize, take: usize) {
        self.sm.set_enable(false);
        // SAFETY: the state machine is stopped; x and y are its counters, the jump goes to the program's first
        // instruction, and the data line is its own
        unsafe {
            self.sm.set_x(out as u32 - 1);
            self.sm.set_y(take as u32 - 1);
            self.sm.set_pindir(0b1);
            self.sm.exec_jmp(self.start);
        }
        self.sm.set_enable(true);
    }
}

impl<PIO: Instance, const SM: usize> SpiBusCyw43 for RadioSpi<'_, PIO, SM> {
    async fn cmd_write(&mut self, write: &[u32]) -> u32 {
        self.cs.set_low();
        self.begin(write.len() * 32, 32);
        self.sm.tx().dma_push(&mut self.dma, write, false).await;
        let status = self.sm.rx().wait_pull().await;
        self.cs.set_high();
        status
    }

    async fn cmd_read(&mut self, write: u32, read: &mut [u32]) -> u32 {
        self.cs.set_low();
        self.begin(32, read.len() * 32 + 32);
        // The DMA first, then the command: the words come back as soon as it is out
        let (rx, tx) = self.sm.rx_tx();
        let transfer = rx.dma_pull(&mut self.dma, read, false);
        tx.push(write);
        transfer.await;
        let status = self.sm.rx().wait_pull().await;
        self.cs.set_high();
        status
    }

    async fn wait_for_event(&mut self) {
        self.irq.wait().await;
    }
}
