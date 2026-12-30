// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

use craft::embassy_rp::gpio::Flex;

/// Up for a moment, and down again
async fn pulse(mut pin: Flex<'static>) {
    pin.set_high();
    Timer::after_millis(5).await;
    pin.set_low();
}

struct Lesson;

impl Device for Lesson {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        match line {
            "pulse" => {
                let Some(mut wire) = pin("GP2") else { return false };
                wire.set_as_output();
                pulse(wire).await;
                pulse(wire).await;
                reply.text("two pulses\n");
            }
            _ => return false,
        }
        true
    }

    fn help(&self) -> &str {
        "++pulse\n"
    }
}

craft::main!("lesson", Lesson);
