// SPDX-License-Identifier: Apache-2.0
#![no_std]
#![no_main]
use craft::*;

async fn app() {
    loop {
        led(true);
        Timer::after_millis(1000).await;
        led(false);
        Timer::after_millis(1000).await;
    }
}

struct Lesson;
impl Device for Lesson {}

craft::main!("lesson", Lesson, app());
