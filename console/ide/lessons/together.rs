// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

static PRESSES: AtomicU32 = AtomicU32::new(0); // both sides see it

async fn blink() {
    loop {
        led(!led_state());
        Timer::after_millis(250).await;
    }
}

async fn count() {
    let mut before = false;
    loop {
        let now = button();
        if now && !before {
            PRESSES.store(PRESSES.load(Relaxed) + 1, Relaxed);
        }
        before = now;
        Timer::after_millis(20).await;
    }
}

async fn app() {
    blink().await;
    count().await;
}

struct Lesson;

impl Device for Lesson {
    async fn command(&mut self, line: &str, reply: &mut Reply<'_>) -> bool {
        match line {
            "presses" => {
                let _ = writeln!(reply, "{}", PRESSES.load(Relaxed));
            }
            _ => return false,
        }
        true
    }

    fn help(&self) -> &str {
        "++presses\n"
    }
}

craft::main!("lesson", Lesson, app());
