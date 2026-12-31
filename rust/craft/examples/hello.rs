// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

const GREETING: &str = "Hello from the board!"; // ++hello says it: change it, press Run, and send ++hello

static BLINK_MS: AtomicU32 = AtomicU32::new(0);

struct Hello;

impl Device for Hello {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        let mut words = line.split_whitespace();
        let (command, arg) = (words.next().unwrap_or(""), words.next());
        let _ = match command {
            "hello" => writeln!(reply, "{GREETING} ({BOARD})"),
            "blink" => {
                BLINK_MS.store(arg.map_or(250, |a| a.parse().unwrap_or(0)), Relaxed);
                writeln!(reply, "{}", BLINK_MS.load(Relaxed))
            }
            "temp" => {
                let t = temperature(); // tenths of a degree
                writeln!(reply, "{}.{}", t / 10, t.abs() % 10)
            }
            "button" => writeln!(reply, "{}", button() as u8),
            "pin" => match arg.and_then(pin) {
                Some(mut p) => {
                    if let Some(level) = words.next() {
                        p.set_level((level == "1").into());
                        p.set_as_output();
                    }
                    let high = p.is_high();
                    core::mem::forget(p); // it stays as it is now
                    writeln!(reply, "{}", high as u8)
                }
                None => writeln!(reply, "error: ++pin {A_PIN} [0|1]"),
            },
            "adc" => match arg.and_then(millivolts) {
                Some(mv) => writeln!(reply, "{mv} mV"),
                None => writeln!(reply, "error: ++adc PIN: {ANALOG_PINS}"),
            },
            _ => return false,
        };
        true
    }

    async fn line(&mut self, data: &[u8], reply: &mut Reply<'_>) {
        let _ = writeln!(reply, "{GREETING} You said: {}", core::str::from_utf8(data).unwrap_or("?"));
    }

    fn help(&self) -> &str {
        "++hello  ++blink [ms]  ++temp  ++button  ++pin PIN [0|1]  ++adc PIN\n"
    }
}

/// Runs beside the commands: whatever the device does on its own
async fn app() {
    loop {
        match BLINK_MS.load(Relaxed) {
            0 => Timer::after_millis(50).await,
            ms => {
                led(!led_state());
                Timer::after_millis(ms as u64).await;
            }
        }
    }
}

craft::main!("hello", Hello, app());
